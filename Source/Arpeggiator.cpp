#include "Arpeggiator.h"

namespace stacks
{

double Arpeggiator::beatsPerStep (int rate) noexcept
{
    switch (rate)
    {
        case 0:  return 1.0;
        case 1:  return 0.5;
        case 2:  return 1.0 / 3.0;
        case 3:  return 0.25;
        case 4:  return 1.0 / 6.0;
        default: return 0.125;
    }
}

void Arpeggiator::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    held.reserve (kMaxHeld);
    orderScratch.reserve (kMaxHeld);
    patternScratch.reserve (kMaxHeld * 4 * 4);   // every held key, four octaves, four chord notes
    scratch.ensureSize (8192);
    reset();
}

void Arpeggiator::reset()
{
    held.clear();
    untilStep = -1.0;   // not known until a block says how long a step is
    stepIndex = 0;
    gridStep = 0;
    locked = false;
    expectedPos = 0.0;
    playingNote = -1;
    noteOffIn = -1.0;
}

void Arpeggiator::allNotesOff (juce::MidiBuffer& out, int sample)
{
    if (playingNote >= 0)
    {
        out.addEvent (juce::MidiMessage::noteOff (playingChannel, playingNote), sample);
        playingNote = -1;
        noteOffIn = -1.0;
    }
}

int Arpeggiator::nextNote (const Params& p, int& stepUsed)
{
    if (held.empty())
        return -1;

    auto& order = orderScratch;
    order.assign (held.begin(), held.end());
    if (p.mode != 5)
        std::sort (order.begin(), order.end(), [] (const Held& a, const Held& b) { return a.note < b.note; });
    else
        std::sort (order.begin(), order.end(), [] (const Held& a, const Held& b) { return a.order < b.order; });

    // Chord mode: every held key becomes a chord. (Plain arrays: nothing here may allocate, this runs on the audio thread.)
    static constexpr int chordNotes[8][4] = { { 0, 0, 0, 0 }, { 0, 3, 7, 0 }, { 0, 4, 7, 0 }, { 0, 3, 7, 10 }, { 0, 4, 7, 11 }, { 0, 5, 7, 0 }, { 0, 7, 0, 0 }, { 0, 12, 0, 0 } };
    static constexpr int chordSizes[8] = { 1, 3, 3, 4, 4, 3, 2, 2 };
    const int chord = juce::jlimit (0, 7, p.chord);

    // The pattern over all octaves
    auto& pattern = patternScratch;
    pattern.clear();
    const int octaves = juce::jlimit (1, 4, p.octaves);
    for (int o = 0; o < octaves; ++o)
        for (const auto& h : order)
            for (int c = 0; c < chordSizes[chord]; ++c)
                pattern.push_back (h.note + 12 * o + chordNotes[chord][c]);
    if (p.mode != 5 && p.chord > 0)
        std::sort (pattern.begin(), pattern.end());
    const int n = (int) pattern.size();
    stepUsed = stepIndex;

    int pick = 0;
    switch (p.mode)
    {
        case 2:  pick = n - 1 - (stepIndex % n); break;                     // Down
        case 3:                                                             // Up-Down, ends not repeated
        {
            const int cycle = n > 1 ? 2 * n - 2 : 1;
            const int k = stepIndex % cycle;
            pick = k < n ? k : cycle - k;
            break;
        }
        case 4:  pick = rng.nextInt (n); break;                             // Random
        default: pick = stepIndex % n; break;                               // Up, As Played
    }
    ++stepIndex;
    return juce::jlimit (0, 127, pattern[(size_t) pick]);
}

void Arpeggiator::forget (int note) noexcept
{
    held.erase (std::remove_if (held.begin(), held.end(), [note] (const Held& h) { return h.note == note; }), held.end());
}

void Arpeggiator::process (juce::MidiBuffer& midi, int numSamples, const Params& p, double bpm, std::optional<double> ppq, bool hostPlaying)
{
    const bool off = p.mode == 0;
    if (off)
    {
        if (! wasOff)                 // just switched off: let any arp note go and forget the held list
        {
            scratch.clear();
            allNotesOff (scratch, 0);
            scratch.addEvents (midi, 0, numSamples, 0);
            midi.swapWith (scratch);
            held.clear();
            wasOff = true;
        }
        return;
    }
    wasOff = false;
    if (! p.hold)   // Hold was switched off: the keys it was keeping for the player are let go with it
        held.erase (std::remove_if (held.begin(), held.end(), [] (const Held& h) { return h.released; }), held.end());

    // Take the note messages, keep the rest.
    auto& out = scratch;
    out.clear();
    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        if (m.isNoteOn())
        {
            if (p.hold)
            {
                bool allReleased = ! held.empty();
                for (const auto& h : held) allReleased = allReleased && h.released;
                if (allReleased) held.clear();          // a fresh chord replaces the held one
            }
            bool known = false;
            for (auto& h : held) if (h.note == m.getNoteNumber()) { known = true; h.velocity = m.getVelocity(); h.released = false; }
            if (! known && (int) held.size() < kMaxHeld) held.push_back ({ m.getNoteNumber(), (int) m.getVelocity(), orderCounter++, false });
            playingChannel = juce::jlimit (1, 16, m.getChannel());
        }
        else if (m.isNoteOff())
        {
            const auto before = held.size();
            if (p.hold)
            {
                bool ours = false;
                for (auto& h : held) if (h.note == m.getNoteNumber()) { h.released = true; ours = true; }
                if (! ours) out.addEvent (m, meta.samplePosition);
                continue;
            }
            held.erase (std::remove_if (held.begin(), held.end(), [&] (const Held& h) { return h.note == m.getNoteNumber(); }), held.end());
            // Not one of ours: the note went straight to the synth while the arp was
            // off (a preview, a held key) and the arp came on since. Let the release
            // through, or that note never stops.
            if (held.size() == before)
                out.addEvent (m, meta.samplePosition);
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            held.clear();
            out.addEvent (m, meta.samplePosition);
        }
        else
            out.addEvent (m, meta.samplePosition);
    }

    const double beats = beatsPerStep (p.rate);
    const double stepSamples = juce::jmax (1.0, beats * 60.0 / juce::jmax (20.0, bpm) * sr);
    const double late = p.swing > 0.001f ? 0.5 * (double) p.swing * stepSamples : 0.0;   // swing: every other step starts this much late
    auto lateFor = [late] (juce::int64 step) { return (step & 1) != 0 ? late : 0.0; };

    // Lock the step clock to the host's grid when it runs; free-run otherwise. The grid is followed by
    // step NUMBER, not by re-reading where the block starts inside a step: so a step that falls exactly on
    // the first sample of a block is played like any other (the first one when playback starts, and every
    // one after a loop), and a step that swing holds back is still owed in the next block.
    const bool lock = hostPlaying && ppq.has_value();
    if (lock)
    {
        const double pos = *ppq / beats;   // steps from the song's start, at this block's first sample
        if (! locked || std::abs (pos - expectedPos) * stepSamples > 4.0)   // just started, looped or moved
            gridStep = (juce::int64) std::ceil (pos - 0.5 / stepSamples);   // the first step at or after here
        untilStep = ((double) gridStep - pos) * stepSamples + lateFor (gridStep);
        expectedPos = pos + (double) numSamples / stepSamples;
    }
    else if (untilStep < 0.0)
        untilStep = stepSamples;   // free-running from now: the first step is one step away
    locked = lock;

    if (held.empty())
    {
        if (playingNote >= 0 && noteOffIn >= 0.0 && noteOffIn <= (double) numSamples)
            allNotesOff (out, juce::jlimit (0, juce::jmax (0, numSamples - 1), (int) noteOffIn));
        else if (playingNote >= 0 && noteOffIn >= 0.0)
            noteOffIn -= numSamples;
        else
            allNotesOff (out, 0);
        // the clock runs on with nothing to play
        untilStep -= numSamples;
        while (untilStep < 0.5)
        {
            if (lock) { const double was = lateFor (gridStep); ++gridStep; untilStep += stepSamples + lateFor (gridStep) - was; }
            else      untilStep += stepSamples;
        }
        stepIndex = 0;
        midi.swapWith (out);
        return;
    }

    for (int i = 0; i < numSamples; ++i)
    {
        // The sounding note ends when its gate is up, on the nearest sample. (It used to wait for the count
        // to be exactly zero: 7200.0003 samples never passes through zero, and Gate did nothing.)
        if (playingNote >= 0 && noteOffIn >= 0.0)
        {
            if (noteOffIn < 1.5) allNotesOff (out, i);
            else                 noteOffIn -= 1.0;
        }

        if (untilStep < 0.5)   // this is the sample nearest to where the next step starts
        {
            const double was = lock ? lateFor (gridStep) : lateFor ((juce::int64) stepIndex);
            allNotesOff (out, i);
            int stepUsed = 0;
            const int note = nextNote (p, stepUsed);
            if (note >= 0)
            {
                int velocity = 100;
                for (const auto& h : held) if (h.note == note % 128 || (note - h.note) % 12 == 0) velocity = h.velocity;
                // The SEQ lane as a pattern: height is the accent, the floor is a rest.
                bool rest = false;
                if (p.pattern != nullptr && p.patternSteps > 0)
                {
                    const float v = p.pattern[stepUsed % p.patternSteps];
                    if (v <= -0.95f) rest = true;
                    else velocity = juce::jlimit (1, 127, (int) std::lround ((float) velocity * (0.35f + 0.65f * (v + 1.0f) * 0.5f)));
                }
                if (! rest)
                {
                    out.addEvent (juce::MidiMessage::noteOn (playingChannel, note, (juce::uint8) juce::jlimit (1, 127, velocity)), i);
                    playingNote = note;
                    noteOffIn = juce::jmax (1.0, stepSamples * juce::jlimit (0.1f, 1.0f, p.gate));
                }
            }
            // on to the step after: a step apart, later or earlier by the swing of the two
            if (lock) { ++gridStep; untilStep += stepSamples + lateFor (gridStep) - was; }
            else      untilStep += stepSamples + lateFor ((juce::int64) stepIndex) - was;
        }
        untilStep -= 1.0;
    }
    midi.swapWith (out);
}

} // namespace stacks
