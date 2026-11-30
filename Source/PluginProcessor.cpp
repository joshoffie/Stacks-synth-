#include "PluginProcessor.h"
#include "Product.h"
#include <map>
#include <functional>
#include <algorithm>
#include "Controls.h"
#include "PluginEditor.h"
#include "ai/PatchExplainer.h"
#include "QuickTweak.h"
#include "ai/SampleAnalyser.h"
#include "ai/SongAnalyser.h"
#include "ai/LlmPatchGenerator.h"

namespace stacks
{

namespace
{
    constexpr int kNumVoices = 16;

    // Keeps wild AI patches from clipping hard: linear below 0.8, then a
    // gentle tanh knee that never exceeds 1.0.
    inline float softClip (float x) noexcept
    {
        constexpr float t = 0.8f;
        const float a = std::abs (x);
        if (a <= t)
            return x;
        const float y = t + (1.0f - t) * std::tanh ((a - t) / (1.0f - t));
        return x < 0.0f ? -y : y;
    }

    // ~/Library/Application Support/Cuttlefish/Cuttlefish.settings — shared by every instance. (The folder
    // and the file a copy called Cuttlefish left are carried over by product::settingsFile.)
    struct Settings
    {
        Settings()
        {
            juce::PropertiesFile::Options o;
            o.applicationName = product::name;
            o.filenameSuffix = "settings";
            o.folderName = product::name;
            o.osxLibrarySubFolder = "Application Support";
            o.storageFormat = juce::PropertiesFile::storeAsXML;
            file = std::make_unique<juce::PropertiesFile> (product::settingsFile(), o);
        }
        std::unique_ptr<juce::PropertiesFile> file;
    };

    juce::PropertiesFile& settings()
    {
        static juce::SharedResourcePointer<Settings> shared;
        return *shared->file;
    }

    // Every open copy of the plug-in in this process, so a setting changed in one reaches the others at once.
    juce::CriticalSection& copiesLock()                      { static juce::CriticalSection l; return l; }
    juce::Array<StacksAudioProcessor*>& copies()             { static juce::Array<StacksAudioProcessor*> a; return a; }

    const juce::String kDot = juce::String (juce::CharPointer_UTF8 ("  \xc2\xb7  "));
}

static void installFactoryPresets();   // defined with the library code below

StacksAudioProcessor::StacksAudioProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createParameterLayout()),
      randomGenerator (std::make_shared<RandomPatchGenerator>()),
      generator (randomGenerator)
{
    loadThemeFile (libraryRoot().getChildFile ("theme.json"));   // optional recolouring, before any window exists
    tuning = ModelManager::appDataDirectory().getChildFile ("tuning.on").existsAsFile();   // the tuning rig's extra logging (every candidate seen), for whoever tunes the defaults
    refreshTaste();   // the player's ratings so far
    loadLifeKnobs (settings().getValue ("lifeKnobs"));   // the knobs the player has given to Life or taken from it
    {
        const juce::ScopedLock sl (copiesLock());
        copies().add (this);
    }
    voiceContext.mts = MTS_RegisterClient();                      // MTS-ESP: retunes to a running master, 12-TET otherwise
    const auto& specs = paramSpecs();
    for (int i = 0; i < kNumParams; ++i)
    {
        rawParams[(size_t) i] = apvts.getRawParameterValue (specs[(size_t) i].id);
        params.v[i] = rawParams[(size_t) i]->load();
    }

    voiceContext.bank = &*bank;
    voiceContext.user = &userWaves;
    paramRange (0);   // builds the range table now, not on the audio thread
    installFactoryPresets();
    {
        auto wired = Patch::capture (apvts);   // the default sound answers the macros from the first note
        ensureMacroRoutings (wired);
        wired.applyTo (apvts);
        loadedSnapshot = wired;
    }
    for (auto* param : getParameters())
        param->addListener (this);
    voiceContext.params = &params;
    voiceContext.lfoTables = &lfoTables;
    voiceContext.liveValues = liveValues.data();
    voiceContext.samples = &samples;

    for (int i = 0; i < kNumVoices; ++i)
        synth.addVoice (new SynthVoice (voiceContext));
    synth.addSound (new SynthSound());
    synth.setNoteStealingEnabled (true);

    for (int k = 0; k < kNumLfos; ++k)
        apvts.addParameterListener (paramId (lfoShapeParam (k)), this);
    attachStateListeners();
    rebuildLfoTables();
    reloadUserWaves();
    reloadCustomWaves();
    reloadLifeHold();
    keyboardState.addListener (this);

    refreshModels();
    loadEngineFromSettings();
    refreshOllamaModels();

    currentFolder = juce::File (product::adoptPath (settings().getValue ("libraryFolder", libraryRoot().getFullPathName())));
    if (! currentFolder.isDirectory() || ! currentFolder.isAChildOf (libraryRoot().getParentDirectory()))
        currentFolder = libraryRoot();
    libraryRoot().createDirectory();

    startTimer (30000);
}

StacksAudioProcessor::~StacksAudioProcessor()
{
    {
        const juce::ScopedLock sl (copiesLock());
        copies().removeFirstMatchingValue (this);
    }
    keyboardState.removeListener (this);
    if (voiceContext.mts != nullptr)
    {
        MTS_DeregisterClient (voiceContext.mts);
        voiceContext.mts = nullptr;
    }
    stopTimer();
    cancelPendingUpdate();
    for (auto* param : getParameters())
        param->removeListener (this);
    apvts.state.removeListener (this);
    for (int k = 0; k < kNumLfos; ++k)
        apvts.removeParameterListener (paramId (lfoShapeParam (k)), this);
    downloader.reset();
    cancelRequested = true;
    ++generationToken;   // every job in the pool reads one of these to know it has been dropped:
    ++tweakToken;        // without the bumps an explanation or a tweak still being written held the
    ++explainToken;      // host's window for up to the whole wait below
    pool.removeAllJobs (true, 30000);   // a model load can't be interrupted; give it time
}

//==============================================================================
void StacksAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    sampleRate = currentSampleRate;
    preparedBlockSize = juce::jmax (1, samplesPerBlock);
    synth.setCurrentPlaybackSampleRate (sampleRate);

    arp.prepare (sampleRate);
    life.prepare (sampleRate);
    lifeShapes.start();
    distortion.prepare (sampleRate, samplesPerBlock);
    eq.prepare (sampleRate, samplesPerBlock);
    compressor.prepare (sampleRate, samplesPerBlock);
    chorus.prepare (sampleRate, samplesPerBlock);
    delay.prepare (sampleRate, samplesPerBlock);
    reverb.prepare (sampleRate, samplesPerBlock);
    hyper.prepare (sampleRate, samplesPerBlock);
    tape.prepare (sampleRate, samplesPerBlock);
    fxBuffer.setSize (2, juce::jmax (1, samplesPerBlock));

    // The arpeggiator starts again above, forgetting the note it was sounding: so does the synth, and the
    // next block hands the keys still held back to whichever of the two should have them.
    synth.allNotesOff (0, false);
    arpWasOn = false;
    for (auto& ran : fxRan) ran = false;

    masterGain.reset (sampleRate, 0.02);
    masterGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (rawParams[(size_t) P::master_gain]->load()));
}

bool StacksAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void StacksAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    const int numSamples = buffer.getNumSamples();
    // The keys: the host's notes are already in `midi`; JUCE's picture of the keyboard follows them (the
    // on-screen keys use it to know what they are holding), the keys played on screen join them from our
    // own queue (JUCE's forgets a press older than half a second), and what is held is read off the result.
    hostMidiReader.store (juce::Thread::getCurrentThreadId(), std::memory_order_release);
    keyboardState.processNextMidiBuffer (midi, 0, numSamples, false);
    hostMidiReader.store ({}, std::memory_order_release);
    takeKeys (midi);
    std::copy (std::begin (keysHeld), std::end (keysHeld), std::begin (keysHeldBefore));
    followKeys (midi);

    // A new sound was picked: the old one stops dead (voices, preview, tails).
    bool cut = false;
    if (hardCutPending.exchange (false, std::memory_order_acq_rel))
    {
        cut = true;
        synth.allNotesOff (0, false);
        for (int& n : previewNotes) { if (n >= 0) arp.forget (n); n = -1; }   // (an audition note the arpeggiator was still keeping would play on under the next sound)
        previewRemaining = 0;
        chorus.reset();
        delay.reset();
        reverb.reset();
        hyper.reset();
        tape.reset();
    }

    // Audition preview: a queued phrase becomes real notes in this stream, cut
    // off after its length (or at once when the next preview arrives).
    if (previewPending.load (std::memory_order_acquire))
    {
        previewPending.store (false, std::memory_order_relaxed);
        for (int n : previewNotes)
            if (n >= 0) { midi.addEvent (juce::MidiMessage::noteOff (kPreviewChannel, n), 0); arp.forget (n); }
        for (int k = 0; k < 3; ++k)
        {
            previewNotes[k] = previewRequest.notes[k];
            if (previewNotes[k] >= 0) midi.addEvent (juce::MidiMessage::noteOn (kPreviewChannel, previewNotes[k], 0.8f), 0);
        }
        previewRemaining = juce::jmax (1, previewRequest.lengthSamples);
    }
    else if (previewRemaining > 0)
    {
        if (previewRemaining <= numSamples)
        {
            // The audition is over whatever the sound's arpeggiator does with a released key: with Hold
            // on it latched these notes like any others, and the audition never stopped.
            for (int& n : previewNotes)
                if (n >= 0) { midi.addEvent (juce::MidiMessage::noteOff (kPreviewChannel, n), previewRemaining - 1); arp.forget (n); n = -1; }
            previewRemaining = 0;
        }
        else
            previewRemaining -= numSamples;
    }

    for (int i = 0; i < kNumParams; ++i)
        params.v[i] = rawParams[(size_t) i]->load();
    // Life: slow wandering plus a nudge per note, on top of the preset's values; Off changes nothing.
    for (const auto meta : midi)
        if (meta.getMessage().isNoteOn()) life.noteOn();
    // Freeze: a hold from the message thread (the button, a loaded patch) arrives here.
    if (lifeHoldSerial.load (std::memory_order_acquire) != lifeHoldSeen)
    {
        const juce::SpinLock::ScopedTryLockType lock (lifeHoldLock);
        if (lock.isLocked())
        {
            lifeHold = lifeHoldPending;
            lifeHoldSeen = lifeHoldSerial.load (std::memory_order_relaxed);
            if (lifeHold.on) life.holdOffsets (lifeHold.offset);
        }
    }
    const int lifeLevel = params.geti (P::life);
    const bool lifeHeld = lifeHold.on && lifeLevel > 0;
    {
        // the knobs travel with oscillator A's table: each destination of its journey is a setting of theirs too
        double moment = 0.0, travelled = 0.0;
        const bool travelling = lifeShapes.journey (0, moment, travelled);
        life.setJourney (travelling, moment, travelled);
    }
    life.apply (params, lifeLevel, numSamples, lifeHeld, params.get (P::life_speed), lifeMay.data());
    // The tables' own shapes: how far toward where each oscillator's drift has taken its table, and
    // where on its ring of keyframes it is (also shown by the wave displays). The drift only runs
    // while something sounds, and its next keyframes arrive on the ring as it goes.
    voiceContext.lifeShapeAmt = Life::shapeAmount (lifeLevel);
    voiceContext.lifeHeld = lifeHeld;
    lifeShapeAmtShown.store (voiceContext.lifeShapeAmt, std::memory_order_relaxed);
    bool sounding = previewRemaining > 0;
    for (const auto meta : midi) sounding = sounding || meta.getMessage().isNoteOn();
    for (int v = 0; v < synth.getNumVoices() && ! sounding; ++v)
        sounding = synth.getVoice (v)->isVoiceActive();
    const float blockSeconds = (float) numSamples / (float) currentSampleRate;
    for (int o = 0; o < kNumOscs; ++o)
    {
        const TableRef* table = nullptr;
        // An oscillator nobody can hear gets no ring (B still counts while it drives the FM): no shapes made, no memory held.
        const bool heard = o == 0 ? true
                         : o == 1 ? params.get (P::oscB_level) > 0.0001f || params.get (P::fm_amount) > 0.0001f
                                  : params.get (P::oscC_level) > 0.0001f;
        if (lifeLevel > 0 && heard)
        {
            const int wave = juce::jlimit (0, (int) kCustomWave, params.geti (oscWaveParam (o)));
            if (wave < WavetableBank::kNumBuiltIn)
                table = &bank->ref (wave);
            else if (auto* user = userWaves.active (wave >= kCustomWave ? UserWavetables::customSlot (o) : wave - WavetableBank::kNumBuiltIn))
                table = &user->ref;
        }
        // as fast as Life Speed asks, up to what a table of its size can be made at (a keyframe every two milliseconds for a small one)
        const float keys = table != nullptr && sounding ? juce::jmin ((float) LifeShapes::maxKeysPerSecond (table->frames) * blockSeconds, life.walkSeconds (o) / (float) Tables::walkStep (table->frames)) : 0.0f;
        const LifeShapes::Hold hold { lifeHold.key[o], lifeHold.t[o], lifeHold.home[o] };
        float moved = 0.0f;
        const float pos = lifeShapes.tick (o, table, keys, blockSeconds, lifeHeld ? &hold : nullptr, voiceContext.lifeRing[o], sounding, &moved);
        voiceContext.lifeShapePos[o] = pos - moved;                                 // the voices read from where the block starts
        voiceContext.lifeShapeStep[o] = numSamples > 0 ? moved / (float) numSamples : 0.0f;   // on to where it ends
        lifeShapePosShown[(size_t) o].store (pos, std::memory_order_relaxed);
    }
    for (int k = 0; k < Life::kTargets; ++k)
        lifeOffsetShown[(size_t) k].store (life.offset (k), std::memory_order_relaxed);
    const auto nowMs = juce::Time::getMillisecondCounter();
    lifeShapes.heartbeat (nowMs);
    if (isNonRealtime() && lifeLevel > 0)
        for (int made = 0; made < 4 * LifeShapes::kRing && lifeShapes.serve(); ++made) {}   // an offline bounce runs ahead of the clock: the next keyframes are made here, in step with it
    lastBlockMs.store (nowMs, std::memory_order_relaxed);

    std::optional<double> ppq;
    bool hostPlaying = false;
    if (auto* playHead = getPlayHead())
        if (auto position = playHead->getPosition())
        {
            if (auto bpm = position->getBpm())
                currentBpm = *bpm;
            if (auto q = position->getPpqPosition()) ppq = *q;
            hostPlaying = position->getIsPlaying();
        }
    voiceContext.bpm = currentBpm;

    // The step sequencer lane: one value per step at the chosen rate, locked to
    // the host when it runs, free-running otherwise; slew glides between steps.
    {
        const double beatsPerStep = Arpeggiator::beatsPerStep (params.geti (P::seq_rate));
        const int count = juce::jlimit (2, kSeqMaxSteps, params.geti (P::seq_steps));
        double stepPos;
        if (hostPlaying && ppq)
            stepPos = *ppq / beatsPerStep;
        else
        {
            seqFreePhase += (currentBpm / 60.0) * numSamples / currentSampleRate / beatsPerStep;
            stepPos = seqFreePhase;
        }
        const int idx = ((int) std::floor (stepPos) % count + count) % count;
        seqStepIndex.store (idx, std::memory_order_relaxed);
        const float target = seqStepValue[idx].load (std::memory_order_relaxed);
        const float slew = params.get (P::seq_slew);
        const float blockSec = (float) numSamples / (float) currentSampleRate;
        const float alpha = slew < 0.002f ? 1.0f : 1.0f - std::exp (-blockSec / (slew * 0.25f));
        seqSmoothed += (target - seqSmoothed) * alpha;
        voiceContext.seqValue = seqSmoothed;
    }

    // The arpeggiator plays the held notes for you, in time with the host.
    {
        Arpeggiator::Params ap;
        ap.mode = params.geti (P::arp_mode);
        ap.rate = params.geti (P::arp_rate);
        ap.octaves = params.geti (P::arp_octaves);
        ap.gate = params.get (P::arp_gate);
        ap.swing = params.get (P::arp_swing);
        ap.hold = params.geti (P::arp_hold) == 1;
        ap.chord = params.geti (P::arp_chord);
        float lane[kSeqMaxSteps];
        if (params.geti (P::arp_pattern) == 1)
        {
            for (int i = 0; i < kSeqMaxSteps; ++i) lane[i] = seqStepValue[i].load (std::memory_order_relaxed);
            ap.pattern = lane;
            ap.patternSteps = juce::jlimit (2, kSeqMaxSteps, params.geti (P::seq_steps));
        }
        // Keys that are already down keep meaning what they show. Switched on under them, the arpeggiator
        // takes them over (their plain notes are let go first); switched off, or after a new sound cut
        // everything, they sound again as themselves.
        const bool arpOn = ap.mode != 0;
        if (arpOn && ! arpWasOn)
        {
            synth.allNotesOff (0, true);
            addHeldKeys (midi);
        }
        arp.process (midi, numSamples, ap, currentBpm, ppq, hostPlaying);
        if (! arpOn && (arpWasOn || cut))
            addHeldKeys (midi);
        arpWasOn = arpOn;
    }

    // Free-running LFOs: phase and value at the start of this block, shared by
    // every voice and by the effects.
    for (int k = 0; k < kNumLfos; ++k)
    {
        const float beats = lfoSyncBeats (params.geti (lfoSyncParam (k)));
        const float rate = beats > 0.0f ? (float) (currentBpm / 60.0) / beats : params.get (lfoRateParam (k));
        const int shape = params.geti (lfoShapeParam (k));

        voiceContext.lfoRateHz[k] = rate;
        voiceContext.lfoBlockPhase[k] = lfoPhase[k];
        voiceContext.lfoGlobalValue[k] = shape == ShapeRandom ? lfoHeld[k]
                                                              : lfoTables.get (k).at (lfoPhase[k] + params.get (lfoPhaseParam (k)));
        lfoPhaseForDisplay[k].store (lfoPhase[k]);
    }

    // Global modulation first so the markers fall back to it when no note is
    // sounding; the newest voice then overwrites the live values while it plays.
    applyGlobalModulation();

    // Advance the phases by the *modulated* rate (fxParams), so a connection to
    // an LFO's Rate knob actually speeds it up or slows it down.
    for (int k = 0; k < kNumLfos; ++k)
    {
        const float beats = lfoSyncBeats (params.geti (lfoSyncParam (k)));
        const float rate = beats > 0.0f ? (float) (currentBpm / 60.0) / beats : fxParams.get (lfoRateParam (k));
        voiceContext.lfoRateHz[k] = rate;
        lfoPhase[k] += rate * (float) numSamples / (float) currentSampleRate;
        if (lfoPhase[k] >= 1.0f)
        {
            lfoPhase[k] -= std::floor (lfoPhase[k]);
            lfoHeld[k] = lfoRng.nextFloat() * 2.0f - 1.0f;
        }
    }

    // Per-channel controller state: slide (CC74) and pressure, so a note that
    // starts after the controller moved begins at the right value, and channel
    // 1's wheel as the master bend in MPE mode.
    for (const auto metadata : midi)
    {
        const auto m = metadata.getMessage();
        const int ch = m.getChannel();
        if (ch < 1)
            continue;
        if (m.isController() && m.getControllerNumber() == 74)
        {
            const float v = (float) m.getControllerValue() / 127.0f;
            voiceContext.channelSlide[ch - 1] = v;
            voiceContext.slide.store (v);
        }
        else if (m.isChannelPressure())
        {
            const float v = (float) m.getChannelPressureValue() / 127.0f;
            voiceContext.channelPressure[ch - 1] = v;
            if (ch == 1)
                voiceContext.masterPressure = v;
        }
        else if (m.isController() && m.getControllerNumber() == 1)
            voiceContext.modWheel.store ((float) m.getControllerValue() / 127.0f);   // the wheel moved with no note sounding: the next note still starts from where it is
        else if (m.isPitchWheel() && ch == 1)
            voiceContext.masterBend = (float) (m.getPitchWheelValue() - 8192) / 8192.0f * (float) params.geti (P::bend_range);
    }

    synth.renderNextBlock (buffer, midi, 0, numSamples);
    // No note may go on sounding as if held once its key is up: whatever let one slip, it is let go here.
    for (int v = 0; v < synth.getNumVoices(); ++v)
        static_cast<SynthVoice*> (synth.getVoice (v))->releaseIfLeftHanging();

    // The dry synth for the tuner (reverb and chorus would smear the pitch).
    {
        const int n = buffer.getNumSamples();
        const float* l = buffer.getReadPointer (0);
        const float* r = buffer.getNumChannels() > 1 ? buffer.getReadPointer (1) : l;
        int w = dryWrite.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
        {
            dryRing[(size_t) w] = 0.5f * (l[i] + r[i]);
            w = (w + 1) % kScopeSize;
        }
        dryWrite.store (w, std::memory_order_release);
    }

    processEffects (buffer);

    // Feed the scope: a mono mix, written without locks (the display tolerates a torn float).
    {
        const int n = buffer.getNumSamples();
        const float* l = buffer.getReadPointer (0);
        const float* r = buffer.getNumChannels() > 1 ? buffer.getReadPointer (1) : l;
        int w = scopeWrite.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
        {
            scopeRing[(size_t) w] = 0.5f * (l[i] + r[i]);
            w = (w + 1) % kScopeSize;
        }
        scopeWrite.store (w, std::memory_order_release);
    }
}

void StacksAudioProcessor::copyRecentDry (float* dest, int count) const
{
    count = juce::jlimit (0, kScopeSize, count);
    int start = dryWrite.load (std::memory_order_acquire) - count;
    if (start < 0) start += kScopeSize;
    for (int i = 0; i < count; ++i)
        dest[i] = dryRing[(size_t) ((start + i) % kScopeSize)];
}

int StacksAudioProcessor::lastPlayedNote() const
{
    const float n = voiceContext.lastNote.load();
    return n < 0.0f ? -1 : juce::roundToInt (n);
}

juce::String StacksAudioProcessor::autoTune (float measuredCents)
{
    pushUndoSnapshot();
    auto p = currentPatch();
    const Patch before = p;

    // 1. The rules: octaves for the carriers, pitch modulation that can't drift.
    keepPatchInTune (p);
    const bool coarseChanged = p.get (P::oscA_coarse) != before.get (P::oscA_coarse) || p.get (P::oscB_coarse) != before.get (P::oscB_coarse);

    // 2. Fine tune shifts the fundamental: centre A, keep B's small relative detune.
    const float fineA = p.get (P::oscA_fine);
    p.set (P::oscA_fine, 0.0f);
    if (p.get (P::oscB_level) > 0.05f)
        p.set (P::oscB_fine, juce::jlimit (-10.0f, 10.0f, p.get (P::oscB_fine) - fineA));

    // 3. What the tuner still hears off after that (FM and designed tables pull the perceived pitch): compensate.
    const float remaining = measuredCents - fineA;
    if (! coarseChanged && std::abs (measuredCents) > 3.0f && std::abs (remaining) > 3.0f && std::abs (remaining) < 60.0f)
    {
        p.set (P::oscA_fine, juce::jlimit (-50.0f, 50.0f, -remaining));
        if (p.get (P::oscB_level) > 0.05f)
            p.set (P::oscB_fine, juce::jlimit (-50.0f, 50.0f, p.get (P::oscB_fine) - remaining));
    }

    // Report, then apply (as an edit to the playing sound, not a new patch).
    juce::StringArray changes;
    auto report = [&] (P param, const juce::String& label, const juce::String& unit)
    {
        if (std::abs (p.get (param) - before.get (param)) > 0.01f)
            changes.add (label + " " + juce::String (before.get (param), unit == "st" ? 0 : 0) + unit + " > " + juce::String (p.get (param), 0) + unit);
    };
    report (P::oscA_coarse, "A Coarse", "st");
    report (P::oscB_coarse, "B Coarse", "st");
    report (P::oscA_fine, "A Fine", juce::String::fromUTF8 ("\xc2\xa2"));
    report (P::oscB_fine, "B Fine", juce::String::fromUTF8 ("\xc2\xa2"));
    int modsChanged = 0;
    for (int i = 0; i < kNumModSlots; ++i)
        if (p.get (modSourceParam (i)) != before.get (modSourceParam (i)) || p.get (modDestParam (i)) != before.get (modDestParam (i))
            || std::abs (p.get (modAmountParam (i)) - before.get (modAmountParam (i))) > 0.001f)
            ++modsChanged;
    if (modsChanged > 0) changes.add (juce::String (modsChanged) + " pitch modulation" + (modsChanged > 1 ? "s" : "") + " tamed");
    if (std::abs (p.get (P::menv_sustain) - before.get (P::menv_sustain)) > 0.001f) changes.add ("ME Sustain > 0");

    if (changes.isEmpty())
        return "Auto-tune: already in tune" + (std::abs (measuredCents) > 3.0f ? juce::String (" by the rules; play a single note and press again to trim ") + juce::String ((int) std::round (measuredCents)) + juce::String::fromUTF8 ("\xc2\xa2") : juce::String());

    p.applyTo (apvts);
    labState.status = "Auto-tune: " + changes.joinIntoString (", ");
    labBroadcaster.sendChangeMessage();
    return labState.status;
}

void StacksAudioProcessor::copyRecentOutput (float* dest, int count) const
{
    count = juce::jlimit (0, kScopeSize, count);
    int start = scopeWrite.load (std::memory_order_acquire) - count;
    if (start < 0) start += kScopeSize;
    for (int i = 0; i < count; ++i)
        dest[i] = scopeRing[(size_t) ((start + i) % kScopeSize)];
}

// Connections whose target is a knob outside the voices (effects, master) are
// applied here, from the sources that exist globally.
void StacksAudioProcessor::applyGlobalModulation()
{
    fxParams = params;
    for (int i = 0; i < kNumModSlots; ++i)
    {
        const int src = params.geti (modSourceParam (i));
        const int target = params.geti (modDestParam (i));
        const float amount = params.get (modAmountParam (i));
        const int paramIndex = modTargetParamIndex (target);
        if (src == SrcOff || paramIndex < 0 || std::abs (amount) < 1.0e-4f)
            continue;

        float s = 0.0f;
        switch (src)
        {
            case SrcLfo1: case SrcLfo2: case SrcLfo3: case SrcLfo4: s = voiceContext.lfoGlobalValue[src - SrcLfo1]; break;
            case SrcModWheel:   s = voiceContext.modWheel.load(); break;
            case SrcAftertouch: s = voiceContext.aftertouch.load(); break;
            case SrcSlide:      s = voiceContext.slide.load(); break;
            case SrcSeq:        s = voiceContext.seqValue; break;
            case SrcMacro1: case SrcMacro2: case SrcMacro3: case SrcMacro4: case SrcMacro5: case SrcMacro6:
                                s = params.get (macroParam (src - SrcMacro1)); break;
            default: continue; // per-note sources have no meaning for a global knob
        }
        nudgeParam (fxParams, paramIndex, amount * s);
    }
    for (int i = 0; i < kNumParams; ++i)
        liveValues[(size_t) i].store (fxParams.v[i], std::memory_order_relaxed);
}

void StacksAudioProcessor::processEffects (juce::AudioBuffer<float>& buffer)
{
    const int n = buffer.getNumSamples();
    if (buffer.getNumChannels() == 0 || n == 0)
        return;

    // The effects are stereo; a mono host gets a mono fold-down of the result.
    const bool mono = buffer.getNumChannels() < 2;
    juce::AudioBuffer<float>* target = &buffer;
    if (mono)
    {
        fxBuffer.setSize (2, n, false, false, true);
        fxBuffer.copyFrom (0, 0, buffer, 0, 0, n);
        fxBuffer.copyFrom (1, 0, buffer, 0, 0, n);
        target = &fxBuffer;
    }

    // Every effect reads its settings; the Chain setting decides the order.
    DistortionFx::Params dist;
    dist.mode = fxParams.geti (P::dist_mode);
    dist.driveDb = fxParams.get (P::dist_drive);
    dist.toneHz = fxParams.get (P::dist_tone);
    dist.mix = fxParams.get (P::dist_mix);

    EqFx::Params eqp;
    eqp.lowGainDb = fxParams.get (P::eq_low_gain);   eqp.lowHz = fxParams.get (P::eq_low_freq);
    eqp.midGainDb = fxParams.get (P::eq_mid_gain);   eqp.midHz = fxParams.get (P::eq_mid_freq);  eqp.midQ = fxParams.get (P::eq_mid_q);
    eqp.highGainDb = fxParams.get (P::eq_high_gain); eqp.highHz = fxParams.get (P::eq_high_freq);

    ChorusFx::Params cp;
    cp.mode = fxParams.geti (P::chorus_mode);
    cp.rate = fxParams.get (P::chorus_rate);
    cp.depth = fxParams.get (P::chorus_depth);
    cp.mix = fxParams.get (P::chorus_mix);
    cp.voices = fxParams.geti (P::chorus_voices);
    cp.feedback = fxParams.get (P::chorus_feedback);
    cp.spread = fxParams.get (P::chorus_spread);
    cp.toneHz = fxParams.get (P::chorus_tone);

    HyperFx::Params hp;
    hp.amount = fxParams.get (P::hyper_amount);
    hp.detune = fxParams.get (P::hyper_detune);
    hp.rateHz = fxParams.get (P::hyper_rate);
    hp.voices = fxParams.geti (P::hyper_voices);

    TapeFx::Params tp;
    tp.amount = fxParams.get (P::tape_amount);
    tp.wow = fxParams.get (P::tape_wow);
    tp.flutter = fxParams.get (P::tape_flutter);
    tp.sat = fxParams.get (P::tape_sat);
    tp.hiss = fxParams.get (P::tape_hiss);
    tp.toneHz = fxParams.get (P::tape_tone);

    DelayFx::Params dp;
    dp.mode = fxParams.geti (P::delay_mode);
    dp.sync = fxParams.geti (P::delay_sync);
    dp.timeSec = fxParams.get (P::delay_time);
    dp.feedback = fxParams.get (P::delay_feedback);
    dp.mix = fxParams.get (P::delay_mix);
    dp.toneHz = fxParams.get (P::delay_tone);
    dp.hpfHz = fxParams.get (P::delay_hpf);
    dp.wow = fxParams.get (P::delay_wow);
    dp.width = fxParams.get (P::delay_width);

    ReverbFx::Params rp;
    rp.type = fxParams.geti (P::reverb_type);
    rp.size = fxParams.get (P::reverb_size);
    rp.damp = fxParams.get (P::reverb_damp);
    rp.mix = fxParams.get (P::reverb_mix);
    rp.predelayMs = fxParams.get (P::reverb_predelay);
    rp.lowCutHz = fxParams.get (P::reverb_lowcut);
    rp.highCutHz = fxParams.get (P::reverb_highcut);
    rp.mod = fxParams.get (P::reverb_mod);
    rp.shimmer = fxParams.get (P::reverb_shimmer);
    rp.width = fxParams.get (P::reverb_width);

    CompressorFx::Params comp;
    comp.thresholdDb = fxParams.get (P::comp_threshold);
    comp.ratio = fxParams.get (P::comp_ratio);
    comp.attackMs = fxParams.get (P::comp_attack);
    comp.releaseMs = fxParams.get (P::comp_release);
    comp.makeupDb = fxParams.get (P::comp_makeup);
    comp.mix = fxParams.get (P::comp_mix);

    // The order comes from each effect's position (dragged on the EFFECTS page);
    // an effect switched off is skipped. Ties and bad values fall back to the
    // effect's own index, so the chain is always a full, valid order.
    int order[kNumFx];
    for (int e = 0; e < kNumFx; ++e) order[e] = e;
    std::stable_sort (order, order + kNumFx, [&] (int a, int b) { return fxParams.geti (fxPosParam (a)) < fxParams.geti (fxPosParam (b)); });
    // Which effects run this block. One that comes back after being skipped (switched out of the chain,
    // or a chorus or reverb whose mix sat at nothing) starts empty: what was in it when it last ran, the
    // repeats of a minute ago or a frozen tail, would otherwise play out now.
    bool runs[kNumFx];
    for (int e = 0; e < kNumFx; ++e)
    {
        runs[e] = fxParams.geti (fxOnParam (e)) != 0 && (e != 2 || cp.mix > 0.0005f) && (e != 6 || rp.mix > 0.0005f);
        if (runs[e] && ! fxRan[e])
            switch (e)
            {
                case 0: distortion.reset(); break;
                case 1: eq.reset(); break;
                case 2: chorus.reset(); break;
                case 3: hyper.reset(); break;
                case 4: tape.reset(); break;
                case 5: delay.reset(); break;
                case 6: reverb.reset(); break;
                default: compressor.reset(); break;
            }
        fxRan[e] = runs[e];
    }
    // A host may hand over more samples than it announced in prepareToPlay; the
    // effects are sized for that number, so bigger blocks go through in pieces.
    for (int offset = 0; offset < n; offset += preparedBlockSize)
    {
        const int len = juce::jmin (preparedBlockSize, n - offset);
        juce::AudioBuffer<float> part (target->getArrayOfWritePointers(), 2, offset, len);
        for (int e : order)
        {
            if (! runs[e])
                continue;
            switch (e)
            {
                case 0: distortion.process (part, dist); break;
                case 1: eq.process (part, eqp); break;
                case 2: chorus.process (part, cp); break;
                case 3: hyper.process (part, hp); break;
                case 4: tape.process (part, tp); break;
                case 5: delay.process (part, dp, currentBpm); break;   // always runs so repeats ring out when the mix is pulled down
                case 6: reverb.process (part, rp); break;
                default: compressor.process (part, comp); break;
            }
        }
    }

    // A bad value anywhere would otherwise circle in the delay and reverb lines (and the EQ's filters)
    // for good: drop the block and start the effects clean. The whole block is looked at, not its two
    // ends: x - x is zero for every number and not for a value that is none.
    float bad = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = target->getReadPointer (ch);
        for (int i = 0; i < n; ++i) bad += x[i] - x[i];
    }
    if (! (bad == 0.0f))
    {
        target->clear();
        chorus.reset(); delay.reset(); reverb.reset(); hyper.reset(); tape.reset(); distortion.reset(); compressor.reset(); eq.reset();
    }

    if (mono)
    {
        buffer.copyFrom (0, 0, fxBuffer.getReadPointer (0), n, 0.5f);
        buffer.addFrom (0, 0, fxBuffer, 1, 0, n, 0.5f);
    }

    // Master gain + safety clip
    masterGain.setTargetValue (juce::Decibels::decibelsToGain (fxParams.get (P::master_gain)));
    for (int i = 0; i < n; ++i)
    {
        const float g = masterGain.getNextValue();
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            auto* x = buffer.getWritePointer (ch);
            x[i] = softClip (x[i] * g);
        }
    }
}

//==============================================================================
juce::AudioProcessorEditor* StacksAudioProcessor::createEditor()
{
    return new StacksAudioProcessorEditor (*this);
}

void StacksAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::ValueTree root ("StacksState");
    root.setProperty ("targets", 1, nullptr);   // which numbering the connections' targets are in: see mendTargetNumbers
    root.appendChild (apvts.copyState(), nullptr);

    juce::ValueTree lab ("Lab");
    lab.setProperty ("json", labToJson(), nullptr);
    root.appendChild (lab, nullptr);

    if (auto xml = root.createXml())
        copyXmlToBinary (*xml, destData);
}

// A connection's target is saved as its number in the list of targets. For a few builds Life Speed was in
// that list, which moved every target after it up by one; a state written by one of those builds carries
// a Life Speed value and no "targets" mark. Its connections are put back to the numbers every other
// build uses (and one that pointed at Life Speed itself is switched off).
static void mendTargetNumbers (const juce::ValueTree& root, juce::ValueTree parameters)
{
    if (root.hasProperty ("targets") || ! parameters.getChildWithProperty ("id", "life_speed").isValid())
        return;
    int wasLifeSpeed = -1;   // the number Life Speed had: the one the next target after it has now
    for (int i = (int) P::life_speed + 1; i < kNumParams && wasLifeSpeed < 0; ++i)
        if (modTargetForParam (i) > 0) wasLifeSpeed = modTargetForParam (i);
    if (wasLifeSpeed < 0)
        return;
    for (int slot = 0; slot < kNumModSlots; ++slot)
    {
        auto dest = parameters.getChildWithProperty ("id", paramId (modDestParam (slot)));
        if (! dest.isValid())
            continue;
        const int target = juce::roundToInt ((double) dest.getProperty ("value"));
        if (target == wasLifeSpeed)      dest.setProperty ("value", 0.0, nullptr);
        else if (target > wasLifeSpeed)  dest.setProperty ("value", (double) (target - 1), nullptr);
    }
}

// replaceState leaves a parameter the state does not name where it happens to be (one added since the
// state was saved, like Life Speed): it goes to its default, as it would on a freshly opened copy.
static void resetParametersMissingFrom (const juce::ValueTree& parameters, juce::AudioProcessorValueTreeState& apvts)
{
    for (const auto& sp : paramSpecs())
        if (! parameters.getChildWithProperty ("id", sp.id).isValid())
            if (auto* param = apvts.getParameter (sp.id))
                param->setValueNotifyingHost (param->getDefaultValue());
}

void StacksAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr)
        return;

    auto root = juce::ValueTree::fromXml (*xml);
    if (! root.isValid())
        return;

    ++generationToken;   // a batch still running belongs to the state being replaced
    dropPendingTweak();
    if (labState.generating)   // its callbacks are stale now, so nothing else would ever end it
    {
        labState.generating = false;
        labState.status = {};
        labState.progress = -1.0f;
        labState.progressDetail = {};
    }
    if (root.hasType ("StacksState"))
    {
        auto state = root.getChildWithName (apvts.state.getType());
        if (state.isValid())
        {
            mendTargetNumbers (root, state);
            apvts.replaceState (state);
            resetParametersMissingFrom (state, apvts);
            attachStateListeners();
            rebuildLfoTables();
            reloadUserWaves();
            reloadCustomWaves();
            reloadSample();      // replaceState fires no change for values that happen to match, so load these directly
            reloadSequence();
            reloadLifeHold();
        }

        auto lab = root.getChildWithName ("Lab");
        if (lab.isValid())
            labFromJson (lab["json"].toString());
        loadedSnapshot = currentPatch();   // what was restored counts as unedited
        {
            auto wired = loadedSnapshot;
            ensureMacroRoutings (wired);
            if (! wired.sameValuesAs (loadedSnapshot)) { wired.applyTo (apvts); loadedSnapshot = wired; }
        }
    }
    else if (root.hasType (apvts.state.getType()))
    {
        apvts.replaceState (root);
        resetParametersMissingFrom (root, apvts);
        attachStateListeners();
        rebuildLfoTables();
        reloadUserWaves();
        reloadCustomWaves();
        reloadSample();
        reloadSequence();
        reloadLifeHold();
    }

    labBroadcaster.sendChangeMessage();
}

//==============================================================================
void StacksAudioProcessor::attachStateListeners()
{
    apvts.state.removeListener (this);
    apvts.state.getOrCreateChildWithName (Patch::lfoShapesTreeType(), nullptr);
    apvts.state.getOrCreateChildWithName (Patch::userWavesTreeType(), nullptr);
    apvts.state.getOrCreateChildWithName (Patch::customWavesTreeType(), nullptr);
    apvts.state.getOrCreateChildWithName (Patch::sampleTreeType(), nullptr);
    apvts.state.getOrCreateChildWithName (Patch::sequenceTreeType(), nullptr);
    apvts.state.getOrCreateChildWithName (Patch::lifeHoldTreeType(), nullptr);
    apvts.state.addListener (this);
}

void StacksAudioProcessor::parameterChanged (const juce::String&, float)     { triggerAsyncUpdate(); }
void StacksAudioProcessor::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier&)
{
    if (tree.hasType (Patch::lfoShapesTreeType()) || tree.hasType (Patch::userWavesTreeType()) || tree.hasType (Patch::customWavesTreeType()) || tree.hasType (Patch::sampleTreeType()) || tree.hasType (Patch::sequenceTreeType()) || tree.hasType (Patch::lifeHoldTreeType()))
        triggerAsyncUpdate();
}
void StacksAudioProcessor::valueTreeChildAdded (juce::ValueTree&, juce::ValueTree& child)
{
    if (child.hasType (Patch::lfoShapesTreeType()) || child.hasType (Patch::userWavesTreeType()) || child.hasType (Patch::customWavesTreeType()) || child.hasType (Patch::sampleTreeType()) || child.hasType (Patch::sequenceTreeType()) || child.hasType (Patch::lifeHoldTreeType()))
        triggerAsyncUpdate();
}
void StacksAudioProcessor::handleAsyncUpdate()
{
    rebuildLfoTables();
    reloadUserWaves();
    reloadCustomWaves();
    reloadSample();
    reloadSequence();
    reloadLifeHold();
}

void StacksAudioProcessor::rebuildLfoTables()
{
    for (int k = 0; k < kNumLfos; ++k)
        lfoTables.set (k, (int) rawParams[(size_t) lfoShapeParam (k)]->load(), lfoPoints (k));
    labBroadcaster.sendChangeMessage();
}

LfoPoints StacksAudioProcessor::lfoPoints (int k) const
{
    auto shapes = apvts.state.getChildWithName (Patch::lfoShapesTreeType());
    if (! shapes.isValid())
        return {};
    return LfoPoints::fromJson (shapes.getProperty (Patch::lfoShapeProperty (k)).toString());
}

void StacksAudioProcessor::setLfoPoints (int k, const LfoPoints& points)
{
    auto shapes = apvts.state.getOrCreateChildWithName (Patch::lfoShapesTreeType(), nullptr);
    if (points.points.empty())
        shapes.removeProperty (Patch::lfoShapeProperty (k), nullptr);
    else
        shapes.setProperty (Patch::lfoShapeProperty (k), points.toJson(), nullptr);

    // Drawing implies the Custom shape.
    if (auto* shape = apvts.getParameter (paramId (lfoShapeParam (k))))
        if ((int) rawParams[(size_t) lfoShapeParam (k)]->load() != ShapeCustom && ! points.points.empty())
            shape->setValueNotifyingHost (shape->convertTo0to1 ((float) ShapeCustom));
    rebuildLfoTables();
}

//==============================================================================
int StacksAudioProcessor::findModulation (int source, int target) const
{
    for (int i = 0; i < kNumModSlots; ++i)
        if ((int) rawParams[(size_t) modSourceParam (i)]->load() == source
            && (int) rawParams[(size_t) modDestParam (i)]->load() == target)
            return i;
    return -1;
}

int StacksAudioProcessor::addModulation (int source, int target, float amount)
{
    if (source == SrcOff || target == TargetOff)
        return -1;

    int slot = findModulation (source, target);
    if (slot < 0)
        for (int i = 0; i < kNumModSlots && slot < 0; ++i)
            if ((int) rawParams[(size_t) modSourceParam (i)]->load() == SrcOff
                || (int) rawParams[(size_t) modDestParam (i)]->load() == TargetOff)
                slot = i;
    if (slot < 0)
        return -1;
    pushUndoSnapshot();   // a connection is one undo step

    auto set = [this] (P param, float value)
    {
        if (auto* p = apvts.getParameter (paramId (param)))
            p->setValueNotifyingHost (p->convertTo0to1 (value));
    };
    set (modSourceParam (slot), (float) source);
    set (modDestParam (slot), (float) target);
    set (modAmountParam (slot), amount);
    return slot;
}

void StacksAudioProcessor::clearModulation (int slot)
{
    if (slot < 0 || slot >= kNumModSlots)
        return;
    pushUndoSnapshot();
    auto set = [this] (P param, float value)
    {
        if (auto* p = apvts.getParameter (paramId (param)))
            p->setValueNotifyingHost (p->convertTo0to1 (value));
    };
    set (modSourceParam (slot), (float) SrcOff);
    set (modDestParam (slot), (float) TargetOff);
    set (modAmountParam (slot), 0.0f);
}

std::vector<int> StacksAudioProcessor::modulationsFor (int source) const
{
    std::vector<int> slots;
    for (int i = 0; i < kNumModSlots; ++i)
        if ((int) rawParams[(size_t) modSourceParam (i)]->load() == source
            && (int) rawParams[(size_t) modDestParam (i)]->load() != TargetOff)
            slots.push_back (i);
    return slots;
}

std::vector<StacksAudioProcessor::Modulation> StacksAudioProcessor::modulationsOnParam (int paramIndex) const
{
    std::vector<Modulation> out;
    const int target = modTargetForParam (paramIndex);
    if (target <= 0)
        return out;
    for (int i = 0; i < kNumModSlots; ++i)
    {
        const int src = (int) rawParams[(size_t) modSourceParam (i)]->load();
        if (src != SrcOff && (int) rawParams[(size_t) modDestParam (i)]->load() == target)
            out.push_back ({ i, src, rawParams[(size_t) modAmountParam (i)]->load() });
    }
    return out;
}

void StacksAudioProcessor::setModulationAmount (int slot, float amount)
{
    if (slot < 0 || slot >= kNumModSlots)
        return;
    if (auto* p = apvts.getParameter (paramId (modAmountParam (slot))))
        p->setValueNotifyingHost (p->convertTo0to1 (juce::jlimit (-1.0f, 1.0f, amount)));
}

// Nothing a generation produced is ever lost: Library/Generations/Gen N - HH.MM
void StacksAudioProcessor::autoSaveGeneration()
{
    if (labState.candidates.empty())
        return;
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M");
    auto folder = historyRoot().getChildFile ("Gen " + juce::String (labState.generation) + " - " + stamp);
    folder.createDirectory();
    for (const auto& c : labState.candidates)
    {
        auto file = folder.getNonexistentChildFile (fileNameFor (c.name), ".json", false);
        file.replaceWithText (c.toJson());
    }
}

//==============================================================================
Patch StacksAudioProcessor::currentPatch() const
{
    auto p = Patch::capture (apvts);
    p.name = patchName;
    p.category = patchCategory;
    p.origin = patchOrigin;
    p.filePath = patchFile;
    p.favourite = patchFavourite;
    p.tags = patchTags;
    p.recipe = loadedSnapshot.recipe;   // the recipe it was written to, for the tuning rig
    p.description = describePatch (p);
    return p;
}

void StacksAudioProcessor::applyPatch (const Patch& patchIn)
{
    if (! applyingUndo)
        pushUndoSnapshot();
    dropPendingTweak();        // a tweak the model is still writing was worked out for the sound before this one
    Patch p = patchIn;
    ensureMacroRoutings (p);   // every sound answers the big knobs
    p.applyTo (apvts);
    // What travels beside the knobs (the designed tables, the sample, drawn LFO shapes, the lane, a
    // Freeze) takes hold with them, not a message later: the audition that follows used to start on
    // the table or the sample of the sound before and change to its own a moment into the note.
    cancelPendingUpdate();
    handleAsyncUpdate();
    patchName = p.name;
    patchCategory = p.category;
    patchOrigin = p.origin;
    patchFile = p.filePath;
    patchFavourite = p.favourite;
    patchTags = p.tags;
    loadedSnapshot = p;
    loadedKey = ratingKey (patchIn);   // as generated, before the macro routings and the knobs' rounding
}

// The knobs, and what a player changes beside them: a drawn LFO shape, the lane, the sample, a Freeze.
// (Compared on the knobs alone, a sound that had only been frozen read as unchanged, and "Keep this
// sound" lit its row and wrote nothing.) All four are stored as text that only the player's own edits
// and a loaded sound ever write, so they compare exactly.
bool StacksAudioProcessor::currentIsEdited() const
{
    const auto now = Patch::capture (apvts);
    return ! now.sameValuesAs (loadedSnapshot) || now.lfoShapes != loadedSnapshot.lfoShapes || now.seqSteps != loadedSnapshot.seqSteps
        || now.sampleFile != loadedSnapshot.sampleFile || now.lifeHold != loadedSnapshot.lifeHold;
}

// Two snapshots are one undo step only when nothing the player can change differs: the knobs, and
// what lives beside them (a drawn LFO shape, the lane, the sample, the tables, a Freeze). Comparing the
// knobs alone dropped every step that changed only one of those.
static bool sameSound (const Patch& a, const Patch& b)
{
    return a.sameValuesAs (b) && a.name == b.name && a.lfoShapes == b.lfoShapes && a.seqSteps == b.seqSteps
        && a.sampleFile == b.sampleFile && a.lifeHold == b.lifeHold && a.userWaves == b.userWaves && a.waves == b.waves;
}

void StacksAudioProcessor::pushUndoSnapshot()
{
    auto snap = currentPatch();
    if (! undoStack.empty() && sameSound (undoStack.back(), snap))
        return;
    undoStack.push_back (std::move (snap));
    if (undoStack.size() > 60)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
}

void StacksAudioProcessor::parameterGestureChanged (int, bool gestureIsStarting)
{
    // A knob about to move: remember the sound as it was (UI thread only; hosts automate elsewhere).
    if (gestureIsStarting && ! applyingUndo && juce::MessageManager::getInstance()->isThisTheMessageThread())
        pushUndoSnapshot();
}

// After an undo or redo the block marked as playing is the one whose sound is loaded again, or none:
// left as it was, Grow, Evolve and Save went on treating the block from before the undo as the parent.
void StacksAudioProcessor::matchAuditionedToLoaded()
{
    const auto now = currentPatch();
    labState.auditioned = -1;
    for (size_t i = 0; i < labState.candidates.size(); ++i)
    {
        auto candidate = labState.candidates[i];
        ensureMacroRoutings (candidate);   // as applyPatch loads it
        if (candidate.name == now.name && candidate.sameValuesAs (now))
        {
            labState.auditioned = (int) i;
            break;
        }
    }
}

void StacksAudioProcessor::undo()
{
    if (undoStack.empty()) return;
    redoStack.push_back (currentPatch());
    auto p = undoStack.back();
    undoStack.pop_back();
    applyingUndo = true;
    applyPatch (p);
    applyingUndo = false;
    matchAuditionedToLoaded();
    labState.status = "Undo";
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::redo()
{
    if (redoStack.empty()) return;
    undoStack.push_back (currentPatch());
    auto p = redoStack.back();
    redoStack.pop_back();
    applyingUndo = true;
    applyPatch (p);
    applyingUndo = false;
    matchAuditionedToLoaded();
    labState.status = "Redo";
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::setCurrentPatchName (const juce::String& name)
{
    patchName = name.trim().isEmpty() ? juce::String ("Untitled") : name.trim();
}

//==============================================================================
float StacksAudioProcessor::uiScale() const { return (float) settings().getDoubleValue ("uiScale", 0.0); }
void StacksAudioProcessor::setUiScale (float k)
{
    settings().setValue ("uiScale", (double) k);
    settings().saveIfNeeded();
    labBroadcaster.sendChangeMessage();
}

int StacksAudioProcessor::synthRowsMask() const { return settings().getIntValue ("synthRows", 0); }
void StacksAudioProcessor::setSynthRowsMask (int mask)
{
    settings().setValue ("synthRows", mask);
    settings().saveIfNeeded();
}
bool StacksAudioProcessor::helpTips() const { return settings().getBoolValue ("helpTips", false); }
void StacksAudioProcessor::setHelpTips (bool on)
{
    settings().setValue ("helpTips", on);
    settings().saveIfNeeded();
}

bool StacksAudioProcessor::tourSeen (const juce::String& screen) const { return settings().getBoolValue ("tour_" + screen, false); }
void StacksAudioProcessor::markTourSeen (const juce::String& screen)
{
    settings().setValue ("tour_" + screen, true);
    settings().saveIfNeeded();
}
void StacksAudioProcessor::resetTours()
{
    for (auto* screen : { "simple", "synth", "home", "results" })   // the two screens' tours, and the keys the earlier ones used
        settings().removeValue (juce::String ("tour_") + screen);
    settings().saveIfNeeded();
}

void StacksAudioProcessor::loadEngineFromSettings()
{
    auto& s = settings();
    designWaves = s.getBoolValue ("designWaves", true);
    calm = s.getBoolValue ("calm", false);
    mpe = s.getBoolValue ("mpe", false);
    previewClicks = s.getBoolValue ("auditionPreview", false);   // off unless the Play button in the library is on
    voiceContext.mpe.store (mpe);
    EngineChoice choice;
    const auto kind = s.getValue ("engine", "builtin");   // Qwen3 4B out of the box; it downloads itself on first use
    choice.kind  = kind == "ollama" ? EngineKind::Ollama : kind == "builtin" ? EngineKind::Builtin : EngineKind::Random;
    choice.model = s.getValue ("model", "qwen3-4b");
    if (choice.model.startsWith ("file:"))   // the player's own model file, written down while the data folder had its former name
        choice.model = "file:" + product::adoptPath (choice.model.fromFirstOccurrenceOf ("file:", false, false));
    if (choice.kind != EngineKind::Random && choice.model.isEmpty())
        choice.kind = EngineKind::Random;
    engineChoice = choice;
    rebuildGenerator();
}

void StacksAudioProcessor::setEngine (const EngineChoice& choice)
{
    engineChoice = choice;
    rebuildGenerator();

    auto& s = settings();
    s.setValue ("engine", choice.kind == EngineKind::Ollama ? "ollama" : choice.kind == EngineKind::Builtin ? "builtin" : "random");
    s.setValue ("model", choice.model);
    s.saveIfNeeded();

    labState.status = "Engine: " + engineName();
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::rebuildGenerator()
{
    generator = randomGenerator;
    activeBackend.reset();

    if (engineChoice.kind == EngineKind::Ollama)
    {
        activeBackend = std::make_shared<OllamaBackend> (engineChoice.model);
        generator = std::make_shared<LlmPatchGenerator> (activeBackend, randomGenerator);
    }
    else if (engineChoice.kind == EngineKind::Builtin)
    {
        for (const auto& m : knownModels)
        {
            if (m.id != engineChoice.model || ! m.installed)
                continue;
            if (builtInBackend == nullptr || builtInBackend->file() != m.file)
                builtInBackend = std::make_shared<LlamaBackend> (m.file, m.label);
            activeBackend = builtInBackend;
            generator = std::make_shared<LlmPatchGenerator> (builtInBackend, randomGenerator);
            break;
        }
    }
}

void StacksAudioProcessor::timerCallback()
{
    if (builtInBackend != nullptr && ! labState.generating)
        builtInBackend->unloadIfIdle (600.0); // ten minutes idle -> give the RAM back
    userWaves.retireOld (5.0);                // replaced tables no voice can still be reading
    samples.retireOld (5.0);                  // same for replaced samples
}

//==============================================================================
juce::File StacksAudioProcessor::wavetablesDirectory()
{
    return ModelManager::appDataDirectory().getChildFile ("wavetables");
}

int StacksAudioProcessor::firstFreeUserSlot() const
{
    for (int i = 0; i < UserWavetables::kUserSlots; ++i)
        if (userWaves.active (i) == nullptr)
            return i;
    return 0;
}

// A file brought into one of the shared folders keeps its name when it can. A different file already
// there under that name is left as it is, because sounds saved earlier name it: the new one goes in
// beside it under the next free name. (It used to replace the old one when the sizes differed, which
// changed every sound that used it, and to be skipped when the sizes matched, which loaded the old
// audio under the new file's name.) The same file again is not copied twice.
static juce::File adoptIntoFolder (const juce::File& source, const juce::File& dir, bool& copied)
{
    copied = true;
    auto target = dir.getChildFile (source.getFileName());
    if (source.isAChildOf (dir))
        return target;
    if (target.existsAsFile())
    {
        if (target.hasIdenticalContentTo (source))
            return target;
        for (const auto& numbered : dir.findChildFiles (juce::File::findFiles, false, source.getFileNameWithoutExtension() + "(*)" + source.getFileExtension()))
            if (numbered.hasIdenticalContentTo (source))
                return numbered;   // this very file, brought in before under the next free name
        target = dir.getNonexistentChildFile (source.getFileNameWithoutExtension(), source.getFileExtension(), true);
    }
    copied = source.copyFileTo (target);
    return target;
}

bool StacksAudioProcessor::importWavetable (const juce::File& source, int slot, juce::String& error)
{
    if (! source.existsAsFile())
    {
        error = "file not found";
        return false;
    }
    const auto dir = wavetablesDirectory();
    dir.createDirectory();
    bool copied = true;
    const auto target = adoptIntoFolder (source, dir, copied);
    if (! copied)
    {
        error = "could not copy the file into the Cuttlefish wavetables folder";
        return false;
    }

    auto table = loadUserTable (target, error);
    if (table == nullptr)
        return false;

    slot = juce::jlimit (0, UserWavetables::kUserSlots - 1, slot);
    pushUndoSnapshot();   // the table that was in this slot, to take the import back
    userWaves.set (slot, std::move (table));
    auto waves = apvts.state.getOrCreateChildWithName (Patch::userWavesTreeType(), nullptr);
    waves.setProperty (Patch::userWaveProperty (slot), target.getFileName(), nullptr);
    labBroadcaster.sendChangeMessage();
    return true;
}

void StacksAudioProcessor::reloadUserWaves()
{
    auto waves = apvts.state.getChildWithName (Patch::userWavesTreeType());
    if (! waves.isValid())
        return;
    for (int slot = 0; slot < UserWavetables::kUserSlots; ++slot)
    {
        const auto name = waves.getProperty (Patch::userWaveProperty (slot)).toString();
        if (name.isEmpty() || name == userWaves.name (slot))
            continue;
        juce::String error;
        if (auto table = loadUserTable (wavetablesDirectory().getChildFile (name), error))
            userWaves.set (slot, std::move (table));
    }
}

// The "Custom" wave of each oscillator is the designed table stored with the
// patch (as JSON in the state tree). Rebuilt only when the spectrum changes.
void StacksAudioProcessor::reloadCustomWaves()
{
    auto tree = apvts.state.getChildWithName (Patch::customWavesTreeType());
    for (int osc = 0; osc < kNumOscs; ++osc)
    {
        WaveSpec spec;
        if (tree.isValid())
            if (auto parsed = WaveSpec::fromJson (tree.getProperty (Patch::customWaveProperty (osc)).toString()))
                spec = *parsed;
        const int slot = UserWavetables::customSlot (osc);
        if (spec == customSpecs[osc] && (spec.isEmpty() == (userWaves.active (slot) == nullptr)))
            continue;
        customSpecs[osc] = spec;
        userWaves.set (slot, spec.isEmpty() ? nullptr : buildSpectralTable (spec));
    }
}

std::vector<float> StacksAudioProcessor::sequence() const
{
    std::vector<float> v ((size_t) kSeqMaxSteps, 0.0f);
    for (int i = 0; i < kSeqMaxSteps; ++i) v[(size_t) i] = seqStepValue[i].load (std::memory_order_relaxed);
    return v;
}

void StacksAudioProcessor::setSequence (const std::vector<float>& steps)
{
    juce::Array<juce::var> arr;
    for (int i = 0; i < kSeqMaxSteps; ++i)
        arr.add ((double) juce::jlimit (-1.0f, 1.0f, i < (int) steps.size() ? steps[(size_t) i] : 0.0f));
    apvts.state.getOrCreateChildWithName (Patch::sequenceTreeType(), nullptr).setProperty (Patch::sequenceStepsProperty(), juce::JSON::toString (juce::var (arr), true), nullptr);
    reloadSequence();
}

void StacksAudioProcessor::reloadSequence()
{
    auto tree = apvts.state.getChildWithName (Patch::sequenceTreeType());
    const auto parsed = tree.isValid() ? juce::JSON::parse (tree.getProperty (Patch::sequenceStepsProperty()).toString()) : juce::var();
    for (int i = 0; i < kSeqMaxSteps; ++i)
    {
        float v = 0.0f;
        if (parsed.isArray() && i < parsed.size()) v = juce::jlimit (-1.0f, 1.0f, (float) (double) parsed[i]);
        seqStepValue[i].store (v, std::memory_order_relaxed);
    }
}

// The keys. A key pressed on screen or on the computer keyboard reaches JUCE's keyboard state on the
// message thread; from there it goes into our queue and joins the audio thread's stream at the next
// block. The host's notes reach the same state on the audio thread and are in the stream already.
void StacksAudioProcessor::handleNoteOn (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity)
{
    if (hostMidiReader.load (std::memory_order_acquire) == juce::Thread::getCurrentThreadId())
        return;
    pushKey ({ (juce::uint8) juce::jlimit (0, 127, midiNoteNumber), (juce::uint8) juce::jlimit (1, 16, midiChannel),
               (juce::uint8) juce::jlimit (1, 127, juce::roundToInt (velocity * 127.0f)), true, juce::Time::getMillisecondCounter() });
}

void StacksAudioProcessor::handleNoteOff (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float)
{
    if (hostMidiReader.load (std::memory_order_acquire) == juce::Thread::getCurrentThreadId())
        return;
    pushKey ({ (juce::uint8) juce::jlimit (0, 127, midiNoteNumber), (juce::uint8) juce::jlimit (1, 16, midiChannel), 0, false, juce::Time::getMillisecondCounter() });
}

bool StacksAudioProcessor::voiceSounding (int note, bool withKeyDown) const
{
    for (int v = 0; v < synth.getNumVoices(); ++v)
        if (auto* voice = synth.getVoice (v))
            if (voice->isVoiceActive() && voice->getCurrentlyPlayingNote() == note && (! withKeyDown || voice->isKeyDown()))
                return true;
    return false;
}

void StacksAudioProcessor::pushKey (const KeyEvent& e)
{
    int start1, size1, start2, size2;
    keyQueue.prepareToWrite (1, start1, size1, start2, size2);
    if (size1 > 0)      keyEvents[start1] = e;
    else if (size2 > 0) keyEvents[start2] = e;
    else                keyQueueOverflowed.store (true, std::memory_order_release);   // hundreds of presses with no audio running: everything is let go when it runs again
    keyQueue.finishedWrite (size1 + size2);
}

void StacksAudioProcessor::takeKeys (juce::MidiBuffer& midi)
{
    int start1, size1, start2, size2;
    keyQueue.prepareToRead (keyQueue.getNumReady(), start1, size1, start2, size2);
    const int count = size1 + size2;
    auto at = [&] (int i) -> const KeyEvent& { return keyEvents[i < size1 ? start1 + i : start2 + (i - size1)]; };
    if (keyQueueOverflowed.exchange (false, std::memory_order_acq_rel))
    {
        for (int ch = 1; ch <= 16; ++ch) midi.addEvent (juce::MidiMessage::allNotesOff (ch), 0);
    }
    else if (count > 0 && juce::Time::getMillisecondCounter() - at (0).at > 400)
    {
        // Audio was not running while these were played. Replaying them now would be a burst of notes
        // nobody is playing any more: only what they leave held, or let go, is passed on.
        juce::uint16 after[128];
        std::copy (std::begin (keysHeld), std::end (keysHeld), std::begin (after));
        juce::uint8 velocity[128] {};
        for (int i = 0; i < count; ++i)
        {
            const auto& e = at (i);
            const auto bit = (juce::uint16) (1u << (e.channel - 1));
            if (e.on) { after[e.note] = (juce::uint16) (after[e.note] | bit); velocity[e.note] = e.velocity; }
            else      after[e.note] = (juce::uint16) (after[e.note] & ~bit);
        }
        for (int n = 0; n < 128; ++n)
            for (int ch = 1; ch <= 16; ++ch)
            {
                const auto bit = (juce::uint16) (1u << (ch - 1));
                if ((after[n] & bit) != 0 && (keysHeld[n] & bit) == 0)      midi.addEvent (juce::MidiMessage::noteOn (ch, n, (juce::uint8) juce::jmax (1, (int) velocity[n])), 0);
                else if ((after[n] & bit) == 0 && (keysHeld[n] & bit) != 0) midi.addEvent (juce::MidiMessage::noteOff (ch, n), 0);
            }
    }
    else
    {
        for (int i = 0; i < count; ++i)
        {
            const auto& e = at (i);
            midi.addEvent (e.on ? juce::MidiMessage::noteOn ((int) e.channel, (int) e.note, e.velocity) : juce::MidiMessage::noteOff ((int) e.channel, (int) e.note), 0);
        }
    }
    keyQueue.finishedRead (count);
}

void StacksAudioProcessor::followKeys (const juce::MidiBuffer& midi)
{
    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        const int ch = m.getChannel();
        if (ch < 1 || ch > 16)
            continue;
        const auto bit = (juce::uint16) (1u << (ch - 1));
        if (m.isNoteOn())
        {
            keysHeld[m.getNoteNumber()] = (juce::uint16) (keysHeld[m.getNoteNumber()] | bit);
            keyVelocity[m.getNoteNumber()] = m.getVelocity();
        }
        else if (m.isNoteOff())
            keysHeld[m.getNoteNumber()] = (juce::uint16) (keysHeld[m.getNoteNumber()] & ~bit);
        else if (m.isAllNotesOff() || m.isAllSoundOff())
            for (auto& k : keysHeld) k = (juce::uint16) (k & ~bit);
    }
    for (int n = 0; n < 128; ++n)
        keysShown[(size_t) n].store (keysHeld[n], std::memory_order_relaxed);
}

void StacksAudioProcessor::addHeldKeys (juce::MidiBuffer& midi) const
{
    for (int n = 0; n < 128; ++n)
        for (int ch = 1; ch <= 16; ++ch)
            if ((keysHeldBefore[n] & keysHeld[n] & (1u << (ch - 1))) != 0)   // held before this block and still held: a key let go in this very block is not pressed again
                midi.addEvent (juce::MidiMessage::noteOn (ch, n, (juce::uint8) juce::jmax (1, (int) keyVelocity[n])), 0);
}

// Freeze. The hold is written on the message thread from what the audio thread
// last showed (the keyframe each oscillator's table has reached on its journey,
// how far past it and where it set out; where Life has every knob it moves), kept in the state tree like
// the sequence, and handed to the audio thread from there: so the button, a
// loaded project and a loaded patch all arrive the same way.
void StacksAudioProcessor::seedLife (juce::int64 seed)
{
    lifeShapes.seed (seed);
    life = Life (seed);
    life.prepare (currentSampleRate);
}

bool StacksAudioProcessor::lifeFrozen() const
{
    return apvts.state.getChildWithName (Patch::lifeHoldTreeType()).getProperty (Patch::lifeHoldProperty()).toString().isNotEmpty();
}

void StacksAudioProcessor::setLifeFrozen (bool frozen)
{
    pushUndoSnapshot();   // Freeze is part of the sound: one step of its own to take back
    auto tree = apvts.state.getOrCreateChildWithName (Patch::lifeHoldTreeType(), nullptr);
    if (! frozen)
        tree.removeProperty (Patch::lifeHoldProperty(), nullptr);
    else
    {
        juce::Array<juce::var> shapes;
        for (int o = 0; o < kNumOscs; ++o)
        {
            float pos = lifeShapePosShown[(size_t) o].load (std::memory_order_relaxed);
            pos -= (float) LifeShapes::kRing * std::floor (pos / (float) LifeShapes::kRing);
            const int slot = juce::jmin (LifeShapes::kRing - 1, (int) pos);
            uint32_t key = lifeShapes.ideaShown (o, slot);
            const uint32_t home = lifeShapes.homeKey (o);
            float t = pos - (float) slot;
            if (key == LifeShapes::kNone) { key = home; t = 0.0f; }   // an oscillator with nothing travelling yet: where it would set out
            juce::Array<juce::var> one;
            one.add ((juce::int64) key);
            one.add ((juce::int64) key + 1);
            one.add ((double) t);
            one.add ((juce::int64) home);
            shapes.add (juce::var (one));
        }
        auto* held = new juce::DynamicObject();   // every knob Life had moved, by name
        for (int k = 0; k < kNumParams; ++k)
        {
            const float offset = lifeOffsetShown[(size_t) k].load (std::memory_order_relaxed);
            if (std::abs (offset) > 1.0e-7f) held->setProperty (paramSpecs()[(size_t) k].id, (double) offset);
        }
        auto* obj = new juce::DynamicObject();
        obj->setProperty ("shapes", juce::var (shapes));
        obj->setProperty ("knobs", juce::var (held));
        tree.setProperty (Patch::lifeHoldProperty(), juce::JSON::toString (juce::var (obj), true), nullptr);
    }
    reloadLifeHold();
}

StacksAudioProcessor::LifeHold StacksAudioProcessor::parseLifeHold (const juce::String& json)
{
    LifeHold h;
    const auto parsed = json.isNotEmpty() ? juce::JSON::parse (json) : juce::var();
    const auto shapes = parsed["shapes"];
    if (! shapes.isArray())
        return h;
    h.on = true;
    for (int o = 0; o < kNumOscs; ++o)
    {
        h.key[o] = LifeShapes::kFirstKey; h.t[o] = 0.0f;
        juce::int64 home = -1;
        if (o < shapes.size() && shapes[o].isArray() && shapes[o].size() >= 3)
        {
            h.key[o] = (uint32_t) (juce::int64) shapes[o][0];
            h.t[o] = juce::jlimit (0.0f, 1.0f, (float) (double) shapes[o][2]);
            if (shapes[o].size() >= 4) home = (juce::int64) shapes[o][3];
        }
        h.key[o] = juce::jlimit (LifeShapes::kFirstKey, 0xfff00000u, h.key[o]);   // room for the keyframes after it
        h.home[o] = home < 0 ? h.key[o] : (uint32_t) juce::jlimit ((juce::int64) LifeShapes::kFirstKey, (juce::int64) h.key[o], home);   // an older hold says nothing of where it set out: it is at home
    }
    // Where every knob was, by name. Older holds are a plain list in the order Life's knobs then had:
    // seventeen of them, or nineteen while it still moved the delay and reverb mixes (those two are left
    // out, and the sound comes back with its own delay and reverb).
    const auto knobs = parsed["knobs"];
    if (auto* named = knobs.getDynamicObject())
    {
        for (const auto& entry : named->getProperties())
        {
            const int index = paramIndexForId (entry.name.toString());
            if (index >= 0) h.offset[index] = juce::jlimit (-1.0f, 1.0f, (float) (double) entry.value);
        }
    }
    else if (knobs.isArray())
    {
        static const P order[] = { P::oscA_morph, P::oscB_morph, P::oscC_morph, P::oscA_warp_amt, P::fm_amount, P::filter_cutoff, P::filter_res, P::filter_env,
                                   P::unison_detune, P::unison_spread, P::lfo1_rate, P::lfo2_rate, P::chorus_mix, P::dist_drive, P::char_sat, P::aenv_attack, P::aenv_release };
        const bool nineteen = knobs.size() == 19;
        for (int k = 0; k < (int) std::size (order); ++k)
        {
            const int from = nineteen && k >= 13 ? k + 2 : k;
            if (from < knobs.size())
                h.offset[(int) order[k]] = juce::jlimit (-1.0f, 1.0f, (float) (double) knobs[from]);
        }
    }
    return h;
}

void StacksAudioProcessor::reloadLifeHold()
{
    const auto json = apvts.state.getChildWithName (Patch::lifeHoldTreeType()).getProperty (Patch::lifeHoldProperty()).toString();
    if (json == lifeHoldJson)
        return;
    lifeHoldJson = json;
    const auto hold = parseLifeHold (json);
    const juce::SpinLock::ScopedLockType lock (lifeHoldLock);
    lifeHoldPending = hold;
    lifeHoldSerial.fetch_add (1, std::memory_order_release);
    lifeShapes.wake();   // a loaded hold wants its shapes sounding at once
}

juce::File StacksAudioProcessor::samplesDirectory()
{
    return libraryRoot().getChildFile ("Samples");
}

// The sample lives with the patch as a file name inside the Samples folder (or
// a full path for a file left where it was); loading it is a message-thread
// job triggered by the state tree, like the designed tables.
void StacksAudioProcessor::reloadSample()
{
    auto tree = apvts.state.getChildWithName (Patch::sampleTreeType());
    const auto wanted = tree.isValid() ? tree.getProperty (Patch::sampleFileProperty()).toString() : juce::String();
    if (wanted == loadedSampleFile && (wanted.isEmpty() || samples.current() != nullptr))
        return;
    loadedSampleFile = wanted;
    if (wanted.isEmpty())
    {
        samples.clear();
        labBroadcaster.sendChangeMessage();
        return;
    }
    const auto file = juce::File::isAbsolutePath (wanted) ? juce::File (wanted) : samplesDirectory().getChildFile (wanted);
    juce::String error;
    if (auto data = samples.read (file, error))
        samples.setActive (std::move (data));
    else
        samples.clear();
    labBroadcaster.sendChangeMessage();
}

bool StacksAudioProcessor::importSample (const juce::File& source, juce::String& error)
{
    if (! source.existsAsFile())
    {
        error = "file not found";
        return false;
    }
    const auto dir = samplesDirectory();
    dir.createDirectory();
    bool copied = true;
    const auto target = adoptIntoFolder (source, dir, copied);
    if (! copied)
    {
        error = "could not copy the file into the Cuttlefish Samples folder";
        return false;
    }
    auto data = samples.read (target, error);
    if (data == nullptr)
        return false;
    pushUndoSnapshot();
    samples.setActive (std::move (data));
    loadedSampleFile = target.getFileName();
    apvts.state.getOrCreateChildWithName (Patch::sampleTreeType(), nullptr).setProperty (Patch::sampleFileProperty(), target.getFileName(), nullptr);
    if (params.geti (P::smp_mode) == 0)   // make it audible straight away
        if (auto* mode = apvts.getParameter (paramId (P::smp_mode)))
            mode->setValueNotifyingHost (mode->convertTo0to1 (1.0f));
    labBroadcaster.sendChangeMessage();
    return true;
}

bool StacksAudioProcessor::recreateFromAudio (const juce::File& file, juce::String& brief, juce::String& error)
{
    auto data = samples.read (file, error);
    if (data == nullptr)
        return false;
    const auto analysis = analyseSample (*data);
    if (analysis.duration < 0.02f)
    {
        error = "that file is silent";
        return false;
    }
    auto seed = patchFromAnalysis (analysis, file.getFileNameWithoutExtension().substring (0, 24));
    applyPatch (seed);                       // hear the imitation straight away
    labState.auditioned = -1;
    playPreview (seed);
    brief = analysis.brief;
    labState.status = "Heard: " + analysis.heard;
    labBroadcaster.sendChangeMessage();
    return true;
}

bool StacksAudioProcessor::looksLikeASong (const juce::File& file)
{
    static juce::AudioFormatManager formats;
    static std::once_flag once;
    std::call_once (once, [] { formats.registerBasicFormats(); });
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    return reader != nullptr && reader->sampleRate > 0.0 && (double) reader->lengthInSamples / reader->sampleRate > 20.0;
}

bool StacksAudioProcessor::designForSong (const juce::File& file, juce::String& brief, juce::String& error)
{
    std::vector<float> mono;
    double sr = 22050.0;
    float width = 0.0f;
    if (! readSongMono (file, mono, sr, width, error))
        return false;
    const auto song = analyseSong (mono, sr, width);
    if (song.duration < 5.0f)
    {
        error = "could not analyze that file";
        return false;
    }
    // Auditions in the song's key: the nearest octave of its root to middle C.
    previewRootNote = song.keyRoot >= 0 ? (song.keyRoot <= 6 ? 60 + song.keyRoot : 48 + song.keyRoot) : 60;
    brief = song.brief;
    labState.status = "Track: " + juce::String ((int) std::round (song.bpm)) + " BPM, " + song.keyName() + ", room in the " + SongAnalysis::bandName (song.openBand);
    labBroadcaster.sendChangeMessage();
    return true;
}

// The decode and the analysis of a long file take seconds; they run on the
// pool, and only the result touches the engine, on the message thread.
void StacksAudioProcessor::analyseAudioAsync (const juce::File& file, float variation)
{
    if (labState.generating)
        return;
    labState.status = "Listening to \"" + file.getFileNameWithoutExtension() + "\"...";
    labBroadcaster.sendChangeMessage();
    juce::WeakReference<StacksAudioProcessor> weak (this);
    const bool song = looksLikeASong (file);
    pool.addJob ([weak, file, variation, song]
    {
        juce::String error;
        if (song)
        {
            std::vector<float> mono; double sr = 22050.0; float width = 0.0f;
            SongAnalysis result;
            const bool ok = readSongMono (file, mono, sr, width, error) && (result = analyseSong (mono, sr, width)).duration >= 5.0f;
            if (! ok && error.isEmpty()) error = "could not analyze that file";
            juce::MessageManager::callAsync ([weak, ok, error, result, variation]
            {
                auto* self = weak.get();
                if (self == nullptr) return;
                if (! ok) { self->labState.status = "Couldn't analyze that track: " + error; self->labBroadcaster.sendChangeMessage(); return; }
                self->previewRootNote = result.keyRoot >= 0 ? (result.keyRoot <= 6 ? 60 + result.keyRoot : 48 + result.keyRoot) : 60;
                self->labState.status = "Track: " + juce::String ((int) std::round (result.bpm)) + " BPM, " + result.keyName() + ", room in the " + SongAnalysis::bandName (result.openBand);
                self->requestNewBatch (result.brief, variation, "that track");
            });
            return;
        }
        SampleBank bank;
        auto data = bank.read (file, error);
        std::shared_ptr<Patch> seed;
        juce::String brief, heard;
        if (data != nullptr)
        {
            const auto analysis = analyseSample (*data);
            if (analysis.duration < 0.02f) error = "that file is silent";
            else
            {
                seed = std::make_shared<Patch> (patchFromAnalysis (analysis, file.getFileNameWithoutExtension().substring (0, 24)));
                brief = analysis.brief;
                heard = analysis.heard;
            }
        }
        juce::MessageManager::callAsync ([weak, seed, brief, heard, error, variation]
        {
            auto* self = weak.get();
            if (self == nullptr) return;
            if (seed == nullptr) { self->labState.status = "Couldn't recreate that file: " + error; self->labBroadcaster.sendChangeMessage(); return; }
            self->applyPatch (*seed);            // hear the imitation straight away
            self->labState.auditioned = -1;
            self->playPreview (*seed);
            self->labState.status = "Heard: " + heard;
            self->requestEvolve (brief, variation);
        });
    });
}

void StacksAudioProcessor::clearSample()
{
    pushUndoSnapshot();
    samples.clear();
    loadedSampleFile.clear();
    apvts.state.getOrCreateChildWithName (Patch::sampleTreeType(), nullptr).removeProperty (Patch::sampleFileProperty(), nullptr);
    labBroadcaster.sendChangeMessage();
}

//==============================================================================
// Which knobs Life may move. Kept in the shared settings as what the player changed from Life's usual
// knobs ("filter_cutoff=0;oscA_fine=1"), and told to every open copy at once.
void StacksAudioProcessor::loadLifeKnobs (const juce::String& choices)
{
    std::array<juce::uint8, (size_t) kNumParams> may {};
    for (int i = 0; i < kNumParams; ++i) may[(size_t) i] = Life::isTarget (i) ? 1 : 0;
    for (const auto& item : juce::StringArray::fromTokens (choices, ";", ""))
    {
        const int index = paramIndexForId (item.upToFirstOccurrenceOf ("=", false, false).trim());
        if (index >= 0 && Life::canMove (index))
            may[(size_t) index] = item.fromFirstOccurrenceOf ("=", false, false).getIntValue() != 0 ? 1 : 0;
    }
    for (int i = 0; i < kNumParams; ++i) lifeMay[(size_t) i].store (may[(size_t) i], std::memory_order_relaxed);
}

void StacksAudioProcessor::seedLifeKnobs (const juce::String& choices)
{
    lifeKnobsFixed = true;
    loadLifeKnobs (choices);
}

bool StacksAudioProcessor::lifeKnobsAreUsual() const
{
    for (int i = 0; i < kNumParams; ++i)
        if (lifeMoves (i) != Life::isTarget (i)) return false;
    return true;
}

void StacksAudioProcessor::setLifeMoves (int paramIndex, bool on)
{
    if (! Life::canMove (paramIndex) || lifeMoves (paramIndex) == on)
        return;
    lifeMay[(size_t) paramIndex].store (on ? 1 : 0, std::memory_order_relaxed);
    if (lifeKnobsFixed)
        return;
    juce::StringArray changed;
    for (int i = 0; i < kNumParams; ++i)
        if (lifeMoves (i) != Life::isTarget (i))
            changed.add (juce::String (paramSpecs()[(size_t) i].id) + "=" + (lifeMoves (i) ? "1" : "0"));
    const auto choices = changed.joinIntoString (";");
    auto& st = settings();
    st.setValue ("lifeKnobs", choices);
    st.saveIfNeeded();
    const juce::ScopedLock sl (copiesLock());
    for (auto* other : copies())
        if (other != this && ! other->lifeKnobsFixed) other->loadLifeKnobs (choices);
}

void StacksAudioProcessor::resetLifeKnobs()
{
    loadLifeKnobs ({});
    if (lifeKnobsFixed)
        return;
    auto& st = settings();
    st.setValue ("lifeKnobs", juce::String());
    st.saveIfNeeded();
    const juce::ScopedLock sl (copiesLock());
    for (auto* other : copies())
        if (other != this && ! other->lifeKnobsFixed) other->loadLifeKnobs ({});
}

void StacksAudioProcessor::setCalmMode (bool shouldBeCalm)
{
    calm = shouldBeCalm;
    auto& s = settings();
    s.setValue ("calm", shouldBeCalm);
    s.saveIfNeeded();
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::setMpeMode (bool shouldUseMpe)
{
    mpe = shouldUseMpe;
    voiceContext.mpe.store (shouldUseMpe);
    auto& s = settings();
    s.setValue ("mpe", shouldUseMpe);
    s.saveIfNeeded();
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::setPreviewOnClick (bool shouldPlay)
{
    previewClicks = shouldPlay;
    auto& s = settings();
    s.setValue ("auditionPreview", shouldPlay);
    s.saveIfNeeded();
}

// One note that suits the sound: low for a bass, held a little longer for a
// pad, middle C for everything else.
void StacksAudioProcessor::playPreview (const Patch& p)
{
    if (! previewClicks)
        return;
    const double sr = currentSampleRate > 0.0 ? currentSampleRate : 48000.0;
    const auto cat = p.category.toLowerCase();
    PreviewPhrase ph;
    if (cat == "bass")                                           { ph.notes[0] = 40; ph.lengthSamples = (int) (0.9 * sr); }
    else if (cat == "pad" || cat == "texture" || cat == "drone")  { ph.notes[0] = 60; ph.lengthSamples = (int) (1.4 * sr); }
    else                                                          { ph.notes[0] = 60; ph.lengthSamples = (int) (0.8 * sr); }
    ph.notes[0] += previewRootNote - 60;   // in the song's key when one was analysed
    previewRequest = ph;
    previewPending.store (true, std::memory_order_release);
}

void StacksAudioProcessor::setDesignWavetables (bool shouldDesign)
{
    designWaves = shouldDesign;
    auto& s = settings();
    s.setValue ("designWaves", shouldDesign);
    s.saveIfNeeded();
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::refreshModels()
{
    knownModels = ModelManager::catalogue();
}

bool StacksAudioProcessor::startModelDownload (const juce::String& modelId)
{
    auto found = ModelManager::find (modelId);
    if (! found || found->installed)
        return false;
    return startModelDownload (*found);
}

bool StacksAudioProcessor::startModelDownload (const ModelInfo& chosen)
{
    if (isDownloading())
        return false;

    std::optional<ModelInfo> info = chosen;
    const juce::String modelId = chosen.id;

    downloader = std::make_unique<ModelDownloader>();
    lastDownloadPercent = -1;

    downloader->onProgress = [this] (juce::int64 done, juce::int64 total)
    {
        const int percent = total > 0 ? (int) (done * 100 / total) : 0;
        if (percent == lastDownloadPercent)
            return;
        lastDownloadPercent = percent;
        labState.status = "Downloading the sound engine... " + juce::String (percent) + "%  ("
                        + juce::String (done / 1000000) + " of " + juce::String (total / 1000000) + " MB)";
        labBroadcaster.sendChangeMessage();
    };
    downloader->onFinished = [this, modelId] (bool ok, const juce::String& error)
    {
        if (ok && modelId.startsWith ("file:"))
            ModelManager::addCustomModel (juce::File (modelId.fromFirstOccurrenceOf ("file:", false, false)));
        refreshModels();
        if (ok)
        {
            setEngine ({ EngineKind::Builtin, modelId });
            labState.status = "Sound engine installed";
            if (pendingRequest)
            {
                auto request = *pendingRequest;
                pendingRequest.reset();
                labBroadcaster.sendChangeMessage();
                startGeneration (std::move (request));
                return;
            }
        }
        else
        {
            pendingRequest.reset();   // the click that waited on it is not run later by surprise
            labState.status = "Download failed: " + error;
        }
        labBroadcaster.sendChangeMessage();
    };

    juce::String error;
    if (! downloader->start (*info, error))
    {
        labState.status = "Could not download the sound engine: " + error;
        downloader.reset();
        labBroadcaster.sendChangeMessage();
        return false;
    }

    labState.status = "Downloading the sound engine...";
    labBroadcaster.sendChangeMessage();
    return true;
}

void StacksAudioProcessor::cancelDownload()
{
    if (! isDownloading())
        return;
    downloader.reset();
    pendingRequest.reset();   // the click that waited on this download is not run by a later one
    labState.status = "Download canceled";
    labBroadcaster.sendChangeMessage();
}

juce::String StacksAudioProcessor::engineName() const
{
    return generator->name();
}

void StacksAudioProcessor::refreshOllamaModels()
{
    refreshModels();
    juce::WeakReference<StacksAudioProcessor> weak (this);
    pool.addJob ([weak]
    {
        auto models = OllamaBackend::listModels();
        juce::MessageManager::callAsync ([weak, models]
        {
            if (auto* self = weak.get())
            {
                self->knownOllamaModels = models;
                self->labBroadcaster.sendChangeMessage();
            }
        });
    });
}

//==============================================================================
void StacksAudioProcessor::requestNewBatch (const juce::String& hint, float variation, const juce::String& displayName)
{
    if (labState.generating)
        return;   // one batch at a time, and the tree it is filling is left as it is
    GenerationRequest req;
    req.hint = hint;
    req.displayName = displayName;
    req.variation = variation;
    req.count = kAiPatchesPerBatch;   // five, all grown; no random filler
    req.freshTree = true;             // a batch from nothing in the tree is a new sound: its tree starts when the batch does
    req.generation = 1;
    startGeneration (std::move (req));
}

// A kind of sound from the home screen becomes a brief the player never sees.
void StacksAudioProcessor::requestFromKind (const juce::String& kind)
{
    static const std::map<juce::String, std::vector<const char*>> briefs = {
        { "Pad",     { "warm analog pad with slow movement", "glassy evolving pad, cinematic and wide", "soft string machine pad", "ambient shimmer pad with a long tail", "choir-like vocal pad", "dark cold pad with a slow formant sweep", "80s synthwave pad, lush chorus" } },
        { "Keys",    { "warm electric piano", "bell-like FM keys", "organ with rotary chorus", "wooden marimba-like keys", "clavinet funk keys, percussive", "music box, delicate", "soft felt piano" } },
        { "Bass",    { "warm 80s synth bass", "reese bass, wide and growling", "squelchy acid bass with resonance", "deep clean sub bass", "funky synth bass with filter envelope", "rubbery FM bass", "distorted mid bass" } },
        { "Lead",    { "bright supersaw lead", "mono lead with portamento, 80s solo", "chiptune square lead", "soft flute-like lead", "vocal formant lead that talks", "whistling sine lead with vibrato", "screaming distorted lead" } },
        { "Pluck",   { "punchy pluck for house music", "glassy FM pluck with delay", "trance pluck, bright and bouncy", "lo-fi dusty pluck with tape wobble", "harp-like pluck with long release", "stab chord for house, short and punchy" } },
        { "Bell",    { "crystal bell, pure and bright", "church bell with a long decay", "metallic gamelan bell", "tiny glass chime", "tubular bell", "music-box bell with shimmer" } },
        { "Texture", { "noisy granular-sounding texture", "underwater texture with slow filter movement", "sci-fi spaceship drone", "wind-like noise texture", "tape-worn melancholic drone", "rhythmic gated texture synced to tempo" } },
    };
    const auto it = briefs.find (kind);
    const auto& list = it != briefs.end() ? it->second : briefs.at ("Pad");
    juce::Random rng;
    const juce::String brief = juce::String (list[(size_t) rng.nextInt ((int) list.size())]) + ", five different takes on it";
    requestNewBatch (brief, 0.6f, kind + " ideas");
}

void StacksAudioProcessor::requestEvolve (const juce::String& hint, float variation)
{
    GenerationRequest req;
    req.hint = hint;
    req.variation = variation;
    req.count = kAiPatchesPerBatch;   // five, all grown; no random filler
    req.generation = labState.generation + 1;
    req.parents = { currentPatch() }; // Evolve grows from the sound you're hearing
    if (labState.auditioned >= 0 && labState.auditioned < (int) labState.candidates.size())
        req.parentRefs = { { (int) labState.history.size(), labState.auditioned } };
    startGeneration (std::move (req));
}

const Patch* StacksAudioProcessor::patchAt (int generation, int candidate) const
{
    const bool current = generation == (int) labState.history.size();
    if (generation < 0 || generation > (int) labState.history.size()) return nullptr;
    const auto& cands = current ? labState.candidates : labState.history[(size_t) generation].candidates;
    if (candidate < 0)
    {
        const bool seedIsPatch = current ? labState.seedIsPatch : labState.history[(size_t) generation].seedIsPatch;
        return seedIsPatch ? (current ? &labState.seed : &labState.history[(size_t) generation].seed) : nullptr;
    }
    return candidate < (int) cands.size() ? &cands[(size_t) candidate] : nullptr;
}

// Grow from one or several nodes of the tree. A single node that is the sound
// being heard grows from the knobs as they are now (edits included).
void StacksAudioProcessor::requestGrowFrom (const std::vector<std::pair<int, int>>& treeNodes, float variation)
{
    if (labState.generating) return;
    GenerationRequest req;
    req.variation = variation;
    req.count = kAiPatchesPerBatch;
    req.generation = labState.generation + 1;
    for (const auto& ref : treeNodes)
        if (auto* p = patchAt (ref.first, ref.second))
        {
            const bool hearing = ref.first == (int) labState.history.size() && ref.second == labState.auditioned && ref.second >= 0;
            req.parents.push_back (hearing ? currentPatch() : *p);
            req.parentRefs.push_back (ref);
        }
    if (req.parents.empty()) return;
    if (req.parents.size() == 1) applyPatch (req.parents.front());   // the one parent becomes the sound you hear
    startGeneration (std::move (req));
}

void StacksAudioProcessor::requestEvolveFrom (const Patch& parent, const juce::String& hint, float variation)
{
    GenerationRequest req;
    req.hint = hint;
    req.variation = variation;
    req.count = kAiPatchesPerBatch;   // five, all grown; no random filler
    req.generation = labState.generation + 1;
    req.parents = { parent };
    if (labState.generating)
        return;
    applyPatch (parent); // the planted leaf becomes the seed you hear
    startGeneration (std::move (req));
}

void StacksAudioProcessor::cancelGeneration()
{
    if (labState.generating)
        cancelRequested = true;
}

void StacksAudioProcessor::startGeneration (GenerationRequest req)
{
    req.taste = tasteForNextBatch();   // every sound this copy writes answers to its player's ratings, including ones made in another open copy
    if (labState.generating)
        return;

    // The chosen built-in model isn't on this Mac yet: fetch it, then run this request.
    if (engineChoice.kind == EngineKind::Builtin && generator == randomGenerator)
    {
        auto info = ModelManager::find (engineChoice.model);
        if (! info)   // a forgotten custom file in the settings: back to the one that ships
        {
            engineChoice.model = "qwen3-4b";
            settings().setValue ("model", engineChoice.model);
            rebuildGenerator();
            info = ModelManager::find (engineChoice.model);
        }
        if (generator != randomGenerator)
        {
            // fine: the default engine is here after all
        }
        else if (info && ! info->installed && info->url.isNotEmpty())
        {
            pendingRequest = req;
            if (isDownloading())
                labState.status = "Still downloading the sound engine - your request runs when it lands";
            else if (startModelDownload (engineChoice.model))
                labState.status = "Downloading the sound engine first (" + juce::String (info->bytes / 1000000) + " MB) - your request runs when it lands";
            else
                pendingRequest.reset();   // the download never started: nothing will run this later
            labBroadcaster.sendChangeMessage();
            return;
        }
    }

    const int token = ++generationToken;
    cancelRequested = false;
    if (req.freshTree)
        startFreshTree();   // only now that the batch is certain to start: a parked or refused request leaves the tree alone

    // The new batch replaces the old list right away so streamed results have
    // somewhere to land. The sound that is loaded stays exactly as it is.
    if (! labState.candidates.empty())
    {
        labState.history.push_back ({ std::move (labState.candidates), labState.seed, labState.seedIsPatch, labState.generation, labState.currentParents });
        if (labState.history.size() > 60)
        {
            ++labState.treeSerial;   // every place in the tree has moved by one
            labState.history.erase (labState.history.begin());
            for (auto& gen : labState.history) for (auto& p : gen.parents) --p.first;   // the tree lost its first column
            for (auto& p : req.parentRefs) --p.first;
        }
    }
    labState.currentParents = req.parentRefs;
    labState.candidates.clear();
    labState.auditioned = -1;
    labState.generation = req.generation;
    req.designWaves = designWaves;

    // The Garden's seed is what this batch grows from. Loading other sounds
    // later (from the library, say) leaves the garden exactly as it is.
    if (! req.parents.empty())
    {
        labState.seed = req.parents.front();
        labState.seedIsPatch = true;
    }
    else
    {
        labState.seed = Patch();
        labState.seed.name = req.displayName.isNotEmpty() ? req.displayName : req.hint.trim().isNotEmpty() ? "\"" + req.hint.trim() + "\"" : juce::String ("Fresh ideas");
        labState.seedIsPatch = false;
    }
    labState.generating = true;
    labState.lastVariation = req.variation;
    labState.liveWrites.clear();
    labState.writtenValues.clear();
    for (auto& w : labState.writtenWaves) w = WaveSpec();
    labState.status = "Growing...";

    const bool usingAi = generator != randomGenerator;
    labState.progress = -1.0f;
    labState.progressDetail = usingAi ? juce::String ("Warming up...") : juce::String();
    juce::WeakReference<StacksAudioProcessor> weak (this);

    auto makeProgress = [weak, token, this]
    {
        GenerationProgress progress;
        progress.onPatch = [weak, token] (const Patch& p)
        {
            juce::MessageManager::callAsync ([weak, token, p]
            {
                if (auto* self = weak.get())
                    self->addCandidate (token, p);
            });
        };
        progress.onStatus = [weak, token] (const juce::String& s)
        {
            juce::MessageManager::callAsync ([weak, token, s]
            {
                if (auto* self = weak.get())
                    self->setStatus (token, s);
            });
        };
        progress.onWrites = [weak, token] (const juce::StringArray& writes)
        {
            juce::MessageManager::callAsync ([weak, token, writes]
            {
                if (auto* self = weak.get())
                    self->addLiveWrites (token, writes);
            });
        };
        progress.onProgress = [weak, token] (float fraction, const juce::String& detail)
        {
            juce::MessageManager::callAsync ([weak, token, fraction, detail]
            {
                if (auto* self = weak.get())
                    self->setProgress (token, fraction, detail);
            });
        };
        progress.shouldCancel = [weak, token] { auto* self = weak.get(); return self == nullptr || self->cancelRequested.load() || self->generationToken != token; };
        return progress;
    };

    if (usingAi)
    {
        // (The breeder's instant variations used to fill the other half of the
        // batch; the home screen shows only the five grown sounds now.)

        GenerationRequest aiReq = req;
        aiReq.count = kAiPatchesPerBatch;
        auto gen = generator;
        auto progress = makeProgress();
        pool.addJob ([gen, aiReq, progress, weak, token]
        {
            gen->generate (aiReq, progress);
            juce::MessageManager::callAsync ([weak, token]
            {
                if (auto* self = weak.get())
                    self->finishGeneration (token);
            });
        });
    }
    else
    {
        auto gen = generator;
        auto progress = makeProgress();
        pool.addJob ([gen, req, progress, weak, token]
        {
            gen->generate (req, progress);
            juce::MessageManager::callAsync ([weak, token]
            {
                if (auto* self = weak.get())
                    self->finishGeneration (token);
            });
        });
    }

    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::addCandidate (int token, Patch p)
{
    if (token != generationToken)
        return;

    // Appended, never auditioned automatically: the panel groups AI ideas and
    // random variations, and the player decides what to hear next.
    p.filePath.clear();    // a new sound: not its parent's file in the library (Save used to offer to overwrite the parent with it)
    p.favourite = false;   // and not hearted because its parent was
    labState.candidates.push_back (std::move (p));
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::setStatus (int token, const juce::String& s)
{
    if (token != generationToken)
        return;
    labState.status = s;
    labBroadcaster.sendChangeMessage();
}

// A setting the engine just wrote, as the player would read it on a knob.
static juce::String describeWrite (const juce::String& id, const juce::String& raw)
{
    const int index = paramIndexForId (id);
    if (index < 0)
        return {};
    const auto& spec = paramSpecs()[(size_t) index];
    juce::String value;
    if (spec.kind == ParamKind::Choice && spec.choices != nullptr)
    {
        const auto& names = spec.choices();
        if (raw.isNotEmpty() && ! juce::CharacterFunctions::isDigit (raw[0]) && raw[0] != '-')
            value = raw;   // the engine writes choices by name
        else
        {
            const int i = raw.getIntValue();
            value = i >= 0 && i < names.size() ? names[i] : raw;
        }
    }
    else
    {
        const float f = raw.getFloatValue();
        const juce::String unit (spec.unit);
        if (unit == "Hz" && f >= 1000.0f)      value = juce::String (f / 1000.0f, 1) + " kHz";
        else if (unit == "Hz")                 value = juce::String (juce::roundToInt (f)) + " Hz";
        else if (unit == "ms" && f >= 1000.0f) value = juce::String (f / 1000.0f, 2) + " s";
        else if (unit.isNotEmpty())            value = juce::String (std::abs (f) < 10.0f ? juce::String (f, 1) : juce::String (juce::roundToInt (f))) + " " + unit;
        else if (spec.min >= 0.0f && spec.max <= 1.0f) value = juce::String (juce::roundToInt (f * 100.0f)) + "%";
        else                                   value = std::abs (f) < 10.0f ? juce::String (f, 2) : juce::String (juce::roundToInt (f));
    }
    return juce::String (spec.name) + "  " + value;
}

float StacksAudioProcessor::writtenOr (int paramIndex, float fallback) const
{
    if (! labState.generating)
        return fallback;
    const auto it = labState.writtenValues.find (paramIndex);
    return it != labState.writtenValues.end() ? it->second : fallback;
}

const WaveSpec* StacksAudioProcessor::writtenWave (int osc) const
{
    if (! labState.generating || osc < 0 || osc >= kNumOscs || labState.writtenWaves[(size_t) osc].isEmpty())
        return nullptr;
    return &labState.writtenWaves[(size_t) osc];
}

void StacksAudioProcessor::addLiveWrites (int token, const juce::StringArray& writes)
{
    if (token != generationToken || ! labState.generating)
        return;
    labState.tweakedParams.clear();
    for (const auto& w : writes)
    {
        const auto id = w.upToFirstOccurrenceOf ("\t", false, false);
        const auto raw = w.fromFirstOccurrenceOf ("\t", false, false);
        juce::String line;
        if (id == "wave") line = "Wavetable  " + raw;
        else if (id.startsWith ("wave") && id.length() == 5)
        {
            // "waveA<TAB>name<TAB>{json}": the table itself travels with its name.
            const auto name = raw.upToFirstOccurrenceOf ("\t", false, false);
            const auto json = raw.fromFirstOccurrenceOf ("\t", false, false);
            line = "Wavetable  " + name;
            const int osc = (int) (id[4] - 'A');
            if (osc >= 0 && osc < kNumOscs && json.isNotEmpty())
                if (auto spec = WaveSpec::fromVar (juce::JSON::parse (json)))
                {
                    spec->name = name;
                    labState.writtenWaves[(size_t) osc] = *spec;
                    labState.writtenValues[(int) oscWaveParam (osc)] = (float) kCustomWave;
                    labState.tweakedParams.push_back ((int) oscWaveParam (osc));
                }
        }
        else
        {
            line = describeWrite (id, raw);
            const int index = paramIndexForId (id);
            if (index >= 0)
            {
                labState.tweakedParams.push_back (index);
                // the written value as a real number, so a knob can travel to it
                const auto& spec = paramSpecs()[(size_t) index];
                float real = raw.getFloatValue();
                if (spec.kind == ParamKind::Choice && spec.choices != nullptr && raw.isNotEmpty() && ! juce::CharacterFunctions::isDigit (raw[0]) && raw[0] != '-')
                {
                    const int i = spec.choices().indexOf (raw, true);
                    real = i >= 0 ? (float) i : spec.def;
                }
                labState.writtenValues[index] = real;
            }
        }
        if (line.isEmpty()) continue;
        labState.liveWrites.add (line);
    }
    while (labState.liveWrites.size() > 8)
        labState.liveWrites.remove (0);
    if (! labState.tweakedParams.empty())
        ++labState.tweakSerial;   // the Synth page flashes the knobs being written
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::setProgress (int token, float fraction, const juce::String& detail)
{
    if (token != generationToken)
        return;
    labState.progress = fraction;
    labState.progressDetail = detail;
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::finishGeneration (int token)
{
    if (token != generationToken)
        return;

    labState.generating = false;
    labState.progress = -1.0f;
    labState.progressDetail.clear();
    const bool wasCancelled = cancelRequested.exchange (false);

    if (labState.candidates.empty())
        labState.status = wasCancelled ? "Stopped" : "Generation failed";
    else
    {
        labState.status = "Generation " + juce::String (labState.generation) + kDot + engineName()
                        + (wasCancelled ? " (stopped early)" : "");
        autoSaveGeneration();
        if (tuning)   // every sound the rater was shown, rated or not: the base rate the report needs
            for (const auto& c : labState.candidates)
                appendRatingLine (ratingLine (c, 0));
    }

    labBroadcaster.sendChangeMessage();
}

//==============================================================================
// Ratings live with the player's library, so a backup carries them. The rig's
// first logs sat in app support; they are moved over once.
juce::File StacksAudioProcessor::ratingsFolder()
{
    const auto folder = libraryRoot().getChildFile ("Taste");
    const auto old = ModelManager::appDataDirectory().getChildFile ("ratings");
    if (old.isDirectory())
    {
        folder.createDirectory();
        for (const auto& f : old.findChildFiles (juce::File::findFiles, false, "*.jsonl"))
            if (! folder.getChildFile (f.getFileName()).exists())
                f.moveFileTo (folder.getChildFile (f.getFileName()));
        if (old.findChildFiles (juce::File::findFiles, false, "*.jsonl").isEmpty())
            old.getChildFile ("report.md").moveFileTo (folder.getChildFile ("report.md"));
    }
    return folder;
}

void StacksAudioProcessor::refreshTaste()
{
    taste = TasteProfile::fromFolder (ratingsFolder());
    tasteSignature = ratingsSignature();
}

// The ratings folder in one number: every log's size and date. Another open
// copy of Cuttlefish (a second track, the standalone beside the host) writes to
// the same folder; when the number moves, this copy reads the folder again.
juce::int64 StacksAudioProcessor::ratingsSignature()
{
    juce::int64 sig = 0;
    for (const auto& f : ratingsFolder().findChildFiles (juce::File::findFiles, false, "*.jsonl"))
        sig = sig * 31 + f.getSize() + f.getLastModificationTime().toMilliseconds() + f.getFileName().hashCode64();
    return sig;
}

const TasteProfile& StacksAudioProcessor::tasteForNextBatch()
{
    if (ratingsSignature() != tasteSignature)
        refreshTaste();
    return taste;
}

void StacksAudioProcessor::forgetRatings()
{
    auto folder = ratingsFolder();
    const auto away = folder.getChildFile ("Forgotten " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M"));
    for (const auto& f : folder.findChildFiles (juce::File::findFiles, false, "*.jsonl"))
    {
        away.createDirectory();
        f.moveFileTo (away.getChildFile (f.getFileName()));
    }
    taste = TasteProfile();
    tasteSignature = ratingsSignature();
    lastRatingMade = {};
    ratedThisSession = 0;
    labState.status = "Ratings forgotten: Cuttlefish generates as it did on the first day";
    labBroadcaster.sendChangeMessage();
}

// One line of the rig's log: the verdict, where the sound came from, and the
// whole patch. `key` is a hash of the settings alone, so the same sound rated
// twice (or renamed) is counted once; a rating passes the key the sound was
// logged under when it arrived, since a few values drift through the knobs.
juce::String StacksAudioProcessor::ratingKey (const Patch& p)
{
    return juce::String::toHexString (juce::JSON::toString (p.paramsToVar()).hashCode64());
}

juce::var StacksAudioProcessor::ratingLine (const Patch& p, int verdict, const juce::String& key) const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("time", juce::Time::getCurrentTime().toISO8601 (true));
    o->setProperty ("verdict", verdict);
    o->setProperty ("scale", 5);   // 1 trash .. 5 whoa; lines without this field came from the first rig's 1 / 2 / 3
    o->setProperty ("host", juce::SystemStats::getComputerName());
   #ifdef JucePlugin_VersionString
    o->setProperty ("build", JucePlugin_VersionString);
   #else
    o->setProperty ("build", "tool");   // the UI kit tool builds this file without the plug-in defines
   #endif
    o->setProperty ("engine", engineName());
    o->setProperty ("generation", labState.generation);
    o->setProperty ("slot", labState.auditioned);
    o->setProperty ("seed", labState.seed.name);
    o->setProperty ("seedIsPatch", labState.seedIsPatch);
    o->setProperty ("variation", labState.lastVariation);
    o->setProperty ("key", key.isNotEmpty() ? key : ratingKey (p));
    o->setProperty ("patch", p.toVar());
    return juce::var (o);
}

void StacksAudioProcessor::appendRatingLine (const juce::var& line) const
{
    auto folder = ratingsFolder();
    folder.createDirectory();
    const auto file = folder.getChildFile (juce::File::createLegalFileName (juce::SystemStats::getComputerName()) + "-"
                                           + juce::Time::getCurrentTime().formatted ("%Y-%m-%d") + ".jsonl");
    file.appendText (juce::JSON::toString (line, true) + "\n");
}

void StacksAudioProcessor::rateCurrent (int verdict)
{
    if (verdict < 1 || verdict > 5)
        return;
    auto line = ratingLine (currentPatch(), verdict, loadedKey);
    line.getDynamicObject()->setProperty ("edited", currentIsEdited());   // rated as it arrived, or after knobs moved
    appendRatingLine (line);
    lastRatingMade = { verdict, juce::Time::getMillisecondCounterHiRes() };
    ++ratedThisSession;
    refreshTaste();   // the next batch already knows
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::goBackGeneration()
{
    if (labState.history.empty() || labState.generating)
        return;

    auto& previous = labState.history.back();
    labState.candidates = std::move (previous.candidates);
    labState.seed = std::move (previous.seed);
    labState.seedIsPatch = previous.seedIsPatch;
    labState.currentParents = previous.parents;
    labState.generation = juce::jmax (1, previous.generation > 0 ? previous.generation : labState.generation - 1);
    labState.history.pop_back();
    labState.status = "Generation " + juce::String (labState.generation) + "  (restored)";
    labState.auditioned = -1;
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::audition (int index)
{
    if (index < 0 || index >= (int) labState.candidates.size())
        return;

    applyPatch (labState.candidates[(size_t) index]);
    labState.auditioned = index;
    hardCut();
    playPreview (labState.candidates[(size_t) index]);
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::auditionFromTree (int generation, int candidate)
{
    const bool current = generation >= (int) labState.history.size();
    if (generation < 0) return;
    const auto& candidates = current ? labState.candidates : labState.history[(size_t) generation].candidates;
    const auto& seed = current ? labState.seed : labState.history[(size_t) generation].seed;
    const bool seedIsPatch = current ? labState.seedIsPatch : labState.history[(size_t) generation].seedIsPatch;
    if (candidate < 0)
    {
        if (! seedIsPatch) return;
        applyPatch (seed);
        labState.auditioned = -1;
        hardCut();
        playPreview (seed);
    }
    else
    {
        if (candidate >= (int) candidates.size()) return;
        applyPatch (candidates[(size_t) candidate]);
        labState.auditioned = current ? candidate : -1;
        hardCut();
        playPreview (candidates[(size_t) candidate]);
    }
    labBroadcaster.sendChangeMessage();
}

juce::String StacksAudioProcessor::currentExplanationKey() const
{
    const auto p = currentPatch();
    return p.name + "|" + describePatch (p);
}

void StacksAudioProcessor::applyTweak (const std::vector<TweakChange>& changes, const juce::String& summary)
{
    pushUndoSnapshot();
    labState.tweakedParams.clear();
    for (const auto& c : changes)
        if (c.paramIndex >= 0 && c.paramIndex < kNumParams)
            if (auto* p = apvts.getParameter (paramId ((P) c.paramIndex)))
            {
                p->setValueNotifyingHost (p->convertTo0to1 (c.value));
                labState.tweakedParams.push_back (c.paramIndex);
            }
    labState.status = summary;
    ++labState.tweakSerial;
    labBroadcaster.sendChangeMessage();
}

// Pluck or pad: the amplitude envelope decides which a sound is, and the filter's envelope goes with it
// (a pluck's brightness falls away with the note; a pad's does not snap). Everything else is left alone.
void StacksAudioProcessor::makeItA (const juce::String& shape)
{
    const auto patch = currentPatch();
    const bool pluck = shape.equalsIgnoreCase ("pluck");
    if (! pluck && ! shape.equalsIgnoreCase ("pad"))
        return;
    const bool lowPass = (int) patch.get (P::filter_type) <= 1;   // LP12 and LP24: an envelope opening them is a pluck's snap
    std::vector<TweakChange> changes;
    auto set = [&changes] (P param, float value) { changes.push_back ({ (int) param, value }); };
    if (pluck)
    {
        set (P::aenv_attack, 0.003f); set (P::aenv_decay, 0.32f); set (P::aenv_sustain, 0.0f); set (P::aenv_release, 0.28f);
        set (P::fenv_attack, 0.001f); set (P::fenv_decay, 0.26f); set (P::fenv_sustain, 0.1f); set (P::fenv_release, 0.26f);
        if (lowPass) set (P::filter_env, juce::jmax (patch.get (P::filter_env), 1.5f));
    }
    else
    {
        set (P::aenv_attack, 0.6f); set (P::aenv_decay, 1.0f); set (P::aenv_sustain, 0.85f); set (P::aenv_release, 1.6f);
        set (P::fenv_attack, 0.8f); set (P::fenv_decay, 1.5f); set (P::fenv_sustain, 0.7f); set (P::fenv_release, 1.5f);
        set (P::filter_env, juce::jlimit (-0.5f, 0.5f, patch.get (P::filter_env)));
    }
    applyTweak (changes, pluck ? "Pluck: a quick start and a short ring" : "Pad: a slow start, held, with a long tail");
}

// A reply the model is still writing was worked out for the sound that was loaded when it was asked.
void StacksAudioProcessor::dropPendingTweak()
{
    ++tweakToken;
    if (labState.tweaking)
    {
        labState.tweaking = false;
        labState.status = {};
    }
}

void StacksAudioProcessor::clearLab()
{
    cancelGeneration();
    ++generationToken;   // what a batch still running writes from here on belongs to the tree that was cleared
    cancelRequested = false;
    pendingRequest.reset();
    ++tweakToken;
    const int nextTree = labState.treeSerial + 1;
    labState = LabState();
    labState.treeSerial = nextTree;
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::quickTweak (const juce::String& request)
{
    if (request.trim().isEmpty())
        return;
    const auto patch = currentPatch();
    std::vector<TweakChange> changes;
    juce::String summary;

    // Words we know act at once, no model needed.
    if (ruleTweak (request, patch, changes, summary))
    {
        applyTweak (changes, summary);
        return;
    }

    auto backend = activeBackend;
    if (backend == nullptr || labState.generating)
    {
        labState.status = backend == nullptr ? "Try words like brighter, darker, wider, shorter, punchier, more reverb"
                                             : "Wait for the batch to finish, then tweak";
        labState.tweakedParams.clear();
        ++labState.tweakSerial;
        labBroadcaster.sendChangeMessage();
        return;
    }

    const int token = ++tweakToken;
    labState.tweaking = true;
    labState.status = "Tweaking...";
    labBroadcaster.sendChangeMessage();

    juce::WeakReference<StacksAudioProcessor> weak (this);
    pool.addJob ([weak, token, backend, patch, request]
    {
        juce::String text, error;
        const bool ok = backend->chat (tweakSystemPrompt(), tweakUserPrompt (patch, request), tweakGrammar(),
                                       [&] (const juce::String& t) { text += t; }, [] (const juce::String&) {},
                                       [weak, token] { auto* self = weak.get(); return self == nullptr || self->tweakToken.load() != token; }, error);
        ModelManager::appDataDirectory().getChildFile ("last-tweak.txt").replaceWithText (tweakUserPrompt (patch, request) + "\n\n----- REPLY -----\n" + text
                                                                                            + (error.isNotEmpty() ? "\n----- ERROR -----\n" + error : juce::String()));
        std::vector<TweakChange> modelChanges;
        juce::String modelSummary;
        const bool parsed = ok && parseTweakReply (text, patch, modelChanges, modelSummary);
        juce::MessageManager::callAsync ([weak, token, parsed, modelChanges, modelSummary, error, request]
        {
            auto* self = weak.get();
            if (self == nullptr || self->tweakToken.load() != token)
                return;
            self->labState.tweaking = false;
            if (parsed)
                self->applyTweak (modelChanges, "\"" + request.trim() + "\": " + modelSummary);
            else
            {
                self->labState.status = error.isNotEmpty() ? "Tweak failed: " + error : "No change for that - try other words";
                self->labState.tweakedParams.clear();
                ++self->labState.tweakSerial;
                self->labBroadcaster.sendChangeMessage();
            }
        });
    });
}

void StacksAudioProcessor::explainCurrentPatch()
{
    const auto patch = currentPatch();
    const auto key = currentExplanationKey();
    const int token = ++explainToken;
    labState.explanationKey = key;
    labState.explanation = patchTips (patch);
    labState.modelExplanation.clear();
    auto backend = activeBackend;
    labState.explaining = backend != nullptr;
    labBroadcaster.sendChangeMessage();
    if (backend == nullptr)
        return;

    juce::WeakReference<StacksAudioProcessor> weak (this);
    pool.addJob ([weak, token, backend, patch]
    {
        juce::String text, error;
        double lastPush = 0.0;
        auto push = [&] (bool force)
        {
            const double now = juce::Time::getMillisecondCounterHiRes();
            if (! force && now - lastPush < 150.0) return;
            lastPush = now;
            juce::MessageManager::callAsync ([weak, token, text]
            {
                if (auto* self = weak.get())
                    if (self->explainToken.load() == token)
                    {
                        // Small models squeeze knob names together ("ReverbMix"): space them out on the TRY lines.
                        juce::StringArray lines;
                        lines.addLines (text.trim());
                        for (auto& line : lines)
                        {
                            if (! line.startsWith ("- ") || ! line.contains (":")) continue;
                            auto knob = line.fromFirstOccurrenceOf ("- ", false, false).upToFirstOccurrenceOf (":", false, false);
                            juce::String spaced;
                            juce::juce_wchar previous = 0;
                            for (auto c : knob)
                            {
                                if (previous != 0 && juce::CharacterFunctions::isUpperCase (c) && juce::CharacterFunctions::isLowerCase (previous)) spaced << ' ';
                                spaced << juce::String::charToString (c);
                                previous = c;
                            }
                            line = "- " + spaced + line.fromFirstOccurrenceOf (":", true, false);
                        }
                        self->labState.modelExplanation = lines.joinIntoString ("\n");
                        self->labBroadcaster.sendChangeMessage();
                    }
            });
        };
        PatchExplainer::explain (*backend, patch, [&] (const juce::String& t) { text += t; push (false); },
                                 [weak, token] { auto* self = weak.get(); return self == nullptr || self->explainToken.load() != token; }, error);
        push (true);
        // For tuning the prompt: the last explanation, next to the last prompt and reply.
        ModelManager::appDataDirectory().getChildFile ("last-explanation.txt").replaceWithText (PatchExplainer::userPrompt (patch) + "\n\n----- REPLY -----\n" + text + (error.isNotEmpty() ? "\n----- ERROR -----\n" + error : juce::String()));
        juce::MessageManager::callAsync ([weak, token]
        {
            if (auto* self = weak.get())
                if (self->explainToken.load() == token)
                {
                    self->labState.explaining = false;
                    self->labBroadcaster.sendChangeMessage();
                }
        });
    });
}

void StacksAudioProcessor::setCurrentTags (const juce::StringArray& tags)
{
    patchTags = tags;
    if (patchFile.isNotEmpty() && juce::File (patchFile).existsAsFile())
        setFileTags (juce::File (patchFile), tags);
    labBroadcaster.sendChangeMessage();
}

// Edits a preset file through its Patch and writes it back, keeping the tree saved inside it.
static bool rewritePresetFile (const juce::File& file, const std::function<void (Patch&)>& edit)
{
    const auto parsed = juce::JSON::parse (file.loadFileAsString());
    if (StacksAudioProcessor::holdsNoSounds (file) || ! Patch::looksLikePatch (parsed))
        return false;   // the theme or a skin's manifest: read as a patch it would be written back as an Init sound
    auto p = Patch::fromVar (parsed);
    if (! p)
        return false;
    edit (*p);
    auto v = p->toVar();
    if (auto* from = parsed.getDynamicObject(); from != nullptr && from->hasProperty ("tree"))
        if (auto* to = v.getDynamicObject()) to->setProperty ("tree", from->getProperty ("tree"));
    return file.replaceWithText (juce::JSON::toString (v));
}

void StacksAudioProcessor::setFileTags (const juce::File& file, const juce::StringArray& tags)
{
    if (rewritePresetFile (file, [&tags] (Patch& p) { p.tags = tags; }))
    {
        if (patchFile == file.getFullPathName()) patchTags = tags;
        for (auto& c : labState.candidates)
            if (c.filePath == file.getFullPathName()) c.tags = tags;
    }
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::morphCandidate (int index, float t)
{
    if (index < 0 || index >= (int) labState.candidates.size())
        return;
    if (! morphInProgress)
    {
        pushUndoSnapshot();                    // one step back is the sound before the drag began
        morphInProgress = true;
    }
    const Patch& from = labState.seedIsPatch ? labState.seed : Patch();
    auto blend = morphPatch (from, labState.candidates[(size_t) index], t);
    blend.applyTo (apvts);                     // the knobs follow the drag
    patchName = labState.candidates[(size_t) index].name;
    labState.auditioned = index;
    labState.status = "Morphing \"" + patchName + "\"  " + juce::String (juce::roundToInt (t * 100.0f)) + "%";
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::commitMorph (int index, float t)
{
    if (index < 0 || index >= (int) labState.candidates.size())
        return;
    const Patch from = labState.seedIsPatch ? labState.seed : Patch();
    auto& candidate = labState.candidates[(size_t) index];
    auto blend = morphPatch (from, candidate, t);
    blend.name = candidate.name;
    blend.category = candidate.category;
    blend.origin = candidate.origin;
    blend.tags = candidate.tags;
    blend.parentName = candidate.parentName;
    blend.prompt = candidate.prompt;
    blend.filePath.clear();                    // it is a new sound now
    blend.favourite = false;
    blend.description = describePatch (blend);
    candidate = blend;
    {
        const bool was = applyingUndo;
        applyingUndo = applyingUndo || morphInProgress;   // the drag already took its snapshot
        applyPatch (candidate);
        applyingUndo = was;
    }
    morphInProgress = false;
    labState.auditioned = index;
    labState.status = "\"" + candidate.name + "\" now sits at " + juce::String (juce::roundToInt (t * 100.0f)) + "% of the way from the seed";
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::auditionSeed()
{
    if (! labState.seedIsPatch)
        return;
    applyPatch (labState.seed);
    labState.auditioned = -1;
    hardCut();
    playPreview (labState.seed);
    labBroadcaster.sendChangeMessage();
}

//==============================================================================
juce::File StacksAudioProcessor::libraryRoot()
{
    return product::libraryDirectory();
}

// A sound's (or a folder's) name as a file name: what the system forbids is dropped, and so is a
// leading "~" or "." (JUCE reads "~name" as a path of its own, outside the folder it was meant for,
// so the save failed; a leading dot hides the file).
juce::String StacksAudioProcessor::fileNameFor (const juce::String& name)
{
    const auto legal = juce::File::createLegalFileName (name).trimCharactersAtStart ("~. ");
    return legal.isEmpty() ? juce::String ("Patch") : legal;
}

bool StacksAudioProcessor::holdsNoSounds (const juce::File& folderOrFile)
{
    const auto root = libraryRoot();
    for (const char* name : { "Samples", "Taste", "skin" })
        if (folderOrFile == root.getChildFile (name) || folderOrFile.isAChildOf (root.getChildFile (name)))
            return true;
    return folderOrFile.getFileName() == "theme.json" || folderOrFile.getFileName() == "skin.json";
}

juce::File StacksAudioProcessor::historyRoot()
{
    return ModelManager::appDataDirectory().getChildFile ("history");
}

// The factory presets ship inside the bundle (Contents/Resources/Factory) and
// are copied into the library the first time, so they behave like any folder.
static void installFactoryPresets()
{
    // Copies whatever the bundle ships that the library doesn't have yet. A
    // preset the player edited or deleted is left alone (only missing files are
    // written), so a newer build adds presets without undoing anything.
    const auto target = StacksAudioProcessor::libraryRoot().getChildFile ("Factory");
    const auto bundle = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory().getParentDirectory();
    const auto source = bundle.getChildFile ("Resources").getChildFile ("Factory");
    if (! source.isDirectory())
        return;
    const auto marker = target.getChildFile (".installed");
    const auto stamp = juce::String (source.findChildFiles (juce::File::findFiles, true, "*.json").size());   // this build's preset count
    if (marker.existsAsFile() && marker.loadFileAsString().trim() == stamp)
        return;   // this build's set was installed already
    for (const auto& file : source.findChildFiles (juce::File::findFiles, true, "*.json"))
    {
        const auto dest = target.getChildFile (file.getRelativePathFrom (source));
        if (! dest.existsAsFile())
        {
            dest.getParentDirectory().createDirectory();
            file.copyFileTo (dest);
        }
    }
    target.createDirectory();
    marker.replaceWithText (stamp);
}

void StacksAudioProcessor::setLibraryFolder (const juce::File& folder)
{
    if (! folder.isDirectory())
        return;
    currentFolder = folder;
    settings().setValue ("libraryFolder", folder.getFullPathName());
    settings().saveIfNeeded();
    labBroadcaster.sendChangeMessage();
}

juce::File StacksAudioProcessor::savePatchToLibrary (Patch& p, const juce::File& folder, const juce::var& tree)
{
    folder.createDirectory();
    juce::File file (p.filePath);
    if (! file.existsAsFile() || ! file.isAChildOf (libraryRoot()))
        file = folder.getNonexistentChildFile (fileNameFor (p.name), ".json", false);
    auto v = p.toVar();
    if (tree.isObject())
        if (auto* obj = v.getDynamicObject()) obj->setProperty ("tree", tree);
    if (! file.replaceWithText (juce::JSON::toString (v)))
        return {};   // the caller says so; p.filePath is left alone
    p.filePath = file.getFullPathName();
    return file;
}

void StacksAudioProcessor::writeFavouriteFlag (const juce::File& file, bool favourite)
{
    rewritePresetFile (file, [favourite] (Patch& p) { p.favourite = favourite; });
}

juce::File StacksAudioProcessor::savePreset (const juce::String& name, const juce::File& folder, bool asNewFile)
{
    auto p = currentPatch();
    p.name = name.trim().isEmpty() ? patchName : name.trim();
    if (p.tags.isEmpty()) p.tags = autoTags (p);   // every saved preset is searchable
    patchTags = p.tags;
    // Overwrite only the loaded file itself (same folder, same name) unless a new file was asked for.
    juce::File existing (p.filePath);
    // (Both names go through the same rule: a file renamed in Finder to something with a "#" or a ","
    // in it never matched its own name, and a second file was written while the status said "saved".)
    if (asNewFile || ! (existing.existsAsFile() && existing.getParentDirectory() == folder
                        && fileNameFor (existing.getFileNameWithoutExtension()) == fileNameFor (p.name)))
        p.filePath.clear();
    const auto file = savePatchToLibrary (p, folder, treeToVar());   // the runs that led here travel with the preset
    if (file == juce::File())
    {
        labState.status = "Couldn't save to " + folder.getFullPathName() + " - check that the folder can be written";
        labBroadcaster.sendChangeMessage();
        return {};
    }
    patchName = p.name;
    patchFile = p.filePath;
    loadedSnapshot = p;
    if (labState.auditioned >= 0 && labState.auditioned < (int) labState.candidates.size())
        labState.candidates[(size_t) labState.auditioned].filePath = p.filePath;
    labState.status = "Saved \"" + p.name + "\" to " + (folder == libraryRoot() ? juce::String ("the library") : folder.getFileName());
    labBroadcaster.sendChangeMessage();
    return file;
}

std::vector<juce::File> StacksAudioProcessor::libraryFolders() const
{
    std::vector<juce::File> folders { libraryRoot() };
    auto subs = libraryRoot().findChildFiles (juce::File::findDirectories, true);
    subs.sort();
    for (const auto& f : subs)
        if (! holdsNoSounds (f))   // Samples, Taste and a skin are not places to save a sound
            folders.push_back (f);
    return folders;
}

void StacksAudioProcessor::toggleFavourite (int index)
{
    if (index < 0 || index >= (int) labState.candidates.size())
        return;

    auto& candidate = labState.candidates[(size_t) index];
    candidate.favourite = ! candidate.favourite;
    if (candidate.filePath.isNotEmpty() && juce::File (candidate.filePath).existsAsFile())
        writeFavouriteFlag (juce::File (candidate.filePath), candidate.favourite);
    if (labState.auditioned == index)
        patchFavourite = candidate.favourite;
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::favouriteCurrent()
{
    patchFavourite = ! patchFavourite;
    if (patchFile.isNotEmpty() && juce::File (patchFile).existsAsFile())
        writeFavouriteFlag (juce::File (patchFile), patchFavourite);
    if (labState.auditioned >= 0 && labState.auditioned < (int) labState.candidates.size())
        labState.candidates[(size_t) labState.auditioned].favourite = patchFavourite;
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::toggleFavouriteFile (const juce::File& file)
{
    bool favourite = false;
    if (rewritePresetFile (file, [&favourite] (Patch& p) { favourite = p.favourite = ! p.favourite; }))
    {
        if (patchFile == file.getFullPathName())
            patchFavourite = favourite;
        for (auto& c : labState.candidates)
            if (c.filePath == file.getFullPathName())
                c.favourite = favourite;
    }
    labBroadcaster.sendChangeMessage();
}

bool StacksAudioProcessor::loadLibraryPatch (const juce::File& file)
{
    const auto text = file.loadFileAsString();
    const auto parsed = juce::JSON::parse (text);
    if (holdsNoSounds (file) || ! Patch::looksLikePatch (parsed))
        return false;   // JSON, but not a sound (the theme, a skin's manifest)
    auto p = Patch::fromVar (parsed);
    if (! p)
        return false;
    p->filePath = file.getFullPathName();
    if (p->name.isEmpty()) p->name = file.getFileNameWithoutExtension();
    applyPatch (*p);
    // The tree belongs to the preset: the runs that made it come back with it, and a
    // preset saved without one (a factory sound) starts a fresh tree.
    if (! labState.generating)
    {
        auto* obj = parsed.getDynamicObject();
        if (obj != nullptr && obj->getProperty ("tree").isObject()) treeFromVar (obj->getProperty ("tree"));
        else startFreshTree();
        for (auto& c : labState.candidates)
            if (c.filePath == p->filePath || (c.filePath.isEmpty() && c.name == p->name)) c.filePath = p->filePath;
    }
    else
        labState.auditioned = -1;
    hardCut();
    playPreview (*p);
    labBroadcaster.sendChangeMessage();
    return true;
}

//==============================================================================
juce::var StacksAudioProcessor::treeToVar() const
{
    auto toArray = [] (const std::vector<Patch>& patches)
    {
        juce::Array<juce::var> arr;
        for (const auto& p : patches)
        {
            auto v = p.toVar();
            if (p.filePath.isNotEmpty())
                if (auto* obj = v.getDynamicObject())
                    obj->setProperty ("file", p.filePath);
            arr.add (v);
        }
        return juce::var (arr);
    };

    auto* obj = new juce::DynamicObject();
    obj->setProperty ("generation", labState.generation);
    obj->setProperty ("auditioned", labState.auditioned);
    obj->setProperty ("candidates", toArray (labState.candidates));
    obj->setProperty ("seed", labState.seed.toVar());
    obj->setProperty ("seedIsPatch", labState.seedIsPatch);
    // The most recent 40 generations are written. A link names its parent by generation number, so
    // every link moves down by the number of generations left out (as startGeneration does when the
    // tree loses its first column): written unshifted, a long tree came back with every link pointing
    // past its parent.
    const size_t firstKept = labState.history.size() > 40 ? labState.history.size() - 40 : 0;
    auto refsToVar = [firstKept] (const std::vector<std::pair<int, int>>& refs)
    {
        juce::Array<juce::var> arr;
        for (const auto& r : refs) { juce::Array<juce::var> pair; pair.add (r.first - (int) firstKept); pair.add (r.second); arr.add (juce::var (pair)); }
        return juce::var (arr);
    };
    obj->setProperty ("parents", refsToVar (labState.currentParents));
    juce::Array<juce::var> hist;   // the family tree, most recent 40 generations
    for (size_t i = firstKept; i < labState.history.size(); ++i)
    {
        const auto& gen = labState.history[i];
        auto* h = new juce::DynamicObject();
        h->setProperty ("candidates", toArray (gen.candidates));
        h->setProperty ("seed", gen.seed.toVar());
        h->setProperty ("seedIsPatch", gen.seedIsPatch);
        h->setProperty ("generation", gen.generation);
        h->setProperty ("parents", refsToVar (gen.parents));
        hist.add (juce::var (h));
    }
    obj->setProperty ("history", juce::var (hist));
    return juce::var (obj);
}

juce::String StacksAudioProcessor::labToJson() const
{
    auto tree = treeToVar();
    auto* obj = tree.getDynamicObject();
    obj->setProperty ("patchName", patchName);
    obj->setProperty ("patchCategory", patchCategory);
    obj->setProperty ("patchOrigin", patchOrigin);
    juce::Array<juce::var> tagArr;
    for (const auto& t : patchTags) tagArr.add (t);
    obj->setProperty ("patchTags", juce::var (tagArr));
    obj->setProperty ("patchFile", patchFile);
    obj->setProperty ("patchFavourite", patchFavourite);
    return juce::JSON::toString (tree, true);
}

void StacksAudioProcessor::startFreshTree()
{
    ++labState.treeSerial;
    labState.history.clear();
    labState.candidates.clear();
    labState.currentParents.clear();
    labState.generation = 0;
    labState.auditioned = -1;
    labState.seed = Patch();
    labState.seed.name.clear();
    labState.seedIsPatch = false;
}

void StacksAudioProcessor::loadLabJsonForTools (const juce::String& json)
{
    labFromJson (json);
    labBroadcaster.sendChangeMessage();
}

void StacksAudioProcessor::labFromJson (const juce::String& json)
{
    auto parsed = juce::JSON::parse (json);
    auto* obj = parsed.getDynamicObject();
    if (obj == nullptr)
        return;
    treeFromVar (parsed);
    patchTags.clear();
    if (auto* t = obj->getProperty ("patchTags").getArray()) for (const auto& v : *t) patchTags.add (v.toString());
    patchFile = product::adoptPath (obj->getProperty ("patchFile").toString());
    patchFavourite = (bool) obj->getProperty ("patchFavourite");
    const auto savedName = obj->getProperty ("patchName").toString();
    if (savedName.isNotEmpty())
        patchName = savedName;
    patchCategory = obj->getProperty ("patchCategory").toString();
    patchOrigin = obj->getProperty ("patchOrigin").toString();
}

void StacksAudioProcessor::treeFromVar (const juce::var& parsed)
{
    auto* obj = parsed.getDynamicObject();
    if (obj == nullptr)
        return;
    ++labState.treeSerial;

    auto readArray = [] (const juce::var& v)
    {
        std::vector<Patch> out;
        if (auto* arr = v.getArray())
            for (const auto& item : *arr)
                if (auto p = Patch::fromVar (item))
                {
                    if (auto* obj = item.getDynamicObject())
                        p->filePath = product::adoptPath (obj->getProperty ("file").toString());   // a project saved while the library had its former name
                    out.push_back (*p);
                }
        return out;
    };

    labState.generation = (int) obj->getProperty ("generation");
    labState.auditioned = (int) obj->getProperty ("auditioned");
    labState.candidates = readArray (obj->getProperty ("candidates"));
    // Sessions saved before the seed existed show the loaded sound as the seed.
    labState.seed = Patch();
    labState.seed.name.clear();
    if (auto seed = Patch::fromVar (obj->getProperty ("seed"))) labState.seed = *seed;
    labState.seedIsPatch = (bool) obj->getProperty ("seedIsPatch");
    auto refsFromVar = [] (const juce::var& v)
    {
        std::vector<std::pair<int, int>> refs;
        if (auto* arr = v.getArray())
            for (const auto& pv : *arr)
                if (auto* pair = pv.getArray(); pair != nullptr && pair->size() == 2) refs.emplace_back ((int) (*pair)[0], (int) (*pair)[1]);
        return refs;
    };
    labState.currentParents = refsFromVar (obj->getProperty ("parents"));
    labState.history.clear();
    if (auto* hist = obj->getProperty ("history").getArray())
        for (const auto& hv : *hist)
            if (auto* h = hv.getDynamicObject())
            {
                LabState::Generation gen;
                gen.candidates = readArray (h->getProperty ("candidates"));
                if (auto seed = Patch::fromVar (h->getProperty ("seed"))) gen.seed = *seed;
                gen.seedIsPatch = (bool) h->getProperty ("seedIsPatch");
                gen.generation = (int) h->getProperty ("generation");
                gen.parents = refsFromVar (h->getProperty ("parents"));
                labState.history.push_back (std::move (gen));
            }
    labState.generating = false;
    labState.status = labState.generation > 0 ? "Generation " + juce::String (labState.generation) : juce::String();
    if (labState.auditioned >= (int) labState.candidates.size())
        labState.auditioned = -1;
    pruneTreeToLastRoot();
}

// The tree shows one sound's line of work. A generation that grew from nothing in the
// tree (a kind of sound, a loaded preset, fresh ideas) is a root, and anything before
// the last root belongs to an earlier sound.
void StacksAudioProcessor::pruneTreeToLastRoot()
{
    const int stored = (int) labState.history.size();
    const int gens = stored + (labState.candidates.empty() ? 0 : 1);
    auto isRoot = [this, stored] (int g)
    {
        const auto& parents = g < stored ? labState.history[(size_t) g].parents : labState.currentParents;
        for (const auto& ref : parents)
            if (ref.first >= 0 && ref.first < g) return false;
        const bool seedIsPatch = g < stored ? labState.history[(size_t) g].seedIsPatch : labState.seedIsPatch;
        const auto& seed = g < stored ? labState.history[(size_t) g].seed : labState.seed;
        if (seedIsPatch)   // the tree hangs it under an earlier block of the same name
            for (int e = 0; e < g; ++e)
                for (const auto& c : labState.history[(size_t) e].candidates)
                    if (c.name == seed.name) return false;
        return true;
    };
    int root = 0;
    for (int g = gens - 1; g >= 0; --g)
        if (isRoot (g)) { root = g; break; }
    if (root <= 0)
        return;
    labState.history.erase (labState.history.begin(), labState.history.begin() + root);
    for (auto& gen : labState.history) for (auto& p : gen.parents) p.first -= root;
    for (auto& p : labState.currentParents) p.first -= root;
}

} // namespace stacks

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new stacks::StacksAudioProcessor();
}
