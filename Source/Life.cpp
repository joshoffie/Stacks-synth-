#include "Life.h"
#include "Wavetable.h"
#include <array>
#include <cmath>

namespace stacks
{

// Per knob, as fractions of its travel at level 5: how far it wanders where it is, and the range a
// destination of the journey may move it by. The wander is small on purpose and nothing in it may be
// heard as a sweep (the cutoff under half an octave). The journey goes further, but only where a sound
// survives it: the cutoff opens by up to an octave and a half and hardly closes, an
// attack never grows long, and nothing that sets how loud a sound is goes down far. Warmth and drive
// stay near the preset's: a saturator squashes a wave with taller peaks, and the travelling tables have them.
// The delay and the reverb are not Life's to touch unless the player gives them to it: their mixes stay
// exactly where the sound has them. (A held note is a steady tone, and a reverb adds to it differently in
// each ear at each pitch: moving its mix moved the sound from ear to ear.)
// The LFOs' speed is no part of the journey at all: it only wobbles, by a tenth at most (0.1375 of an octave),
// so an LFO is alive and never changes tempo.
// Any other continuous knob can be given to Life (right-click it): it then wanders a twentieth of its
// travel and a destination moves it an eighth either way.
const Life::Move* Life::moves() noexcept
{
    static const auto table = []
    {
        struct Usual { P param; float excursion, nearest, furthest; bool speed; };
        static const Usual usual[] = {
            { P::oscA_morph, 0.05f, -0.30f, 0.30f, false }, { P::oscB_morph, 0.04f, -0.30f, 0.30f, false }, { P::oscC_morph, 0.04f, -0.30f, 0.30f, false },
            { P::oscA_warp_amt, 0.08f, -0.20f, 0.40f, false }, { P::fm_amount, 0.04f, 0.0f, 0.20f, false },
            { P::filter_cutoff, 0.04f, -0.01f, 0.15f, false }, { P::filter_res, 0.08f, -0.15f, 0.30f, false }, { P::filter_env, 0.06f, -0.15f, 0.25f, false },
            { P::unison_detune, 0.20f, -0.20f, 0.35f, false }, { P::unison_spread, 0.25f, -0.30f, 0.30f, false },
            { P::lfo1_rate, 0.1375f, 0.0f, 0.0f, true }, { P::lfo2_rate, 0.1375f, 0.0f, 0.0f, true },
            { P::chorus_mix, 0.10f, -0.10f, 0.15f, false },
            { P::dist_drive, 0.04f, 0.0f, 0.05f, false }, { P::char_sat, 0.05f, -0.03f, 0.05f, false },
            { P::aenv_attack, 0.04f, -0.05f, 0.03f, false }, { P::aenv_release, 0.08f, -0.10f, 0.20f, false },
        };
        std::array<Move, (size_t) kNumParams> t {};
        const auto& specs = paramSpecs();
        for (int i = 0; i < kNumParams; ++i)
        {
            const auto& sp = specs[(size_t) i];
            const juce::String id (sp.id), group (sp.group);
            auto& m = t[(size_t) i];
            m.can = sp.kind == ParamKind::Float && id != "master_gain" && id != "life_speed" && group != "MOD MATRIX";
            m.excursion = 0.05f; m.nearest = -0.125f; m.furthest = 0.125f;
            if (id.startsWith ("lfo") && id.endsWith ("_rate")) { m.speed = true; m.excursion = 0.1375f; m.nearest = m.furthest = 0.0f; }   // any LFO given to it wobbles the same way
        }
        for (const auto& u : usual)
        {
            auto& m = t[(size_t) u.param];
            m.excursion = u.excursion; m.nearest = u.nearest; m.furthest = u.furthest; m.speed = u.speed; m.usual = true; m.can = true;
        }
        return t;
    }();
    return table.data();
}

namespace
{
    float journeyHash (uint32_t destination, uint32_t knob, uint32_t salt) noexcept   // 0..1, fixed per destination and knob
    {
        uint32_t x = destination * 0x9e3779b1u + knob * 0x85ebca6bu + salt * 0xc2b2ae35u + 0x27d4eb2fu;
        x ^= x >> 15; x *= 0x2c1b3c6dU; x ^= x >> 12; x *= 0x297a2d39U; x ^= x >> 15;
        return (float) (x & 0xffffffU) / 16777216.0f;
    }
}

bool Life::isTarget (int paramIndex) noexcept
{
    return paramIndex >= 0 && paramIndex < kNumParams && moves()[paramIndex].usual;
}

bool Life::canMove (int paramIndex) noexcept
{
    return paramIndex >= 0 && paramIndex < kNumParams && moves()[paramIndex].can;
}

// A hold made when an LFO's speed still travelled may carry more than it can move by now: it comes back within today's reach.
void Life::holdOffsets (const float* offsets) noexcept
{
    const auto* m = moves();
    for (int k = 0; k < kNumParams; ++k)
        heldOffset[k] = m[k].speed ? juce::jlimit (-m[k].excursion, m[k].excursion, offsets[k]) : offsets[k];
}

float Life::pace (int level) noexcept
{
    return level <= 0 ? 0.0f : 0.38f + 0.124f * (float) juce::jmin (kLevels, level);
}

float Life::shapeAmount (int level) noexcept
{
    static const float amounts[kLevels + 1] = { 0.0f, 0.15f, 0.3f, 0.5f, 0.75f, 1.0f };
    return amounts[juce::jlimit (0, kLevels, level)];
}

float Life::journeyAmount (int level) noexcept
{
    static const float amounts[kLevels + 1] = { 0.0f, 0.1f, 0.22f, 0.4f, 0.7f, 1.0f };
    return amounts[juce::jlimit (0, kLevels, level)];
}

float Life::levelAmount (int level) noexcept
{
    static const float amounts[kLevels + 1] = { 0.0f, 0.07f, 0.17f, 0.33f, 0.6f, 1.0f };
    return amounts[juce::jlimit (0, kLevels, level)];
}

float Life::Wander::next (float dt, juce::Random& r) noexcept
{
    x += rate * dt;
    while (x >= 1.0f)
    {
        x -= 1.0f;
        p[0] = p[1]; p[1] = p[2]; p[2] = p[3];
        p[3] = r.nextFloat() * 2.0f - 1.0f;
    }
    const float v = p[1] + 0.5f * x * (p[2] - p[0] + x * (2.0f * p[0] - 5.0f * p[1] + 4.0f * p[2] - p[3] + x * (3.0f * (p[1] - p[2]) + p[3] - p[0])));
    return juce::jlimit (-1.0f, 1.0f, v);
}

Life::Life (juce::int64 seed) : rng (seed != 0 ? seed : (juce::int64) juce::Time::getHighResolutionTicks())
{
    auto start = [this] (Wander& w, float slowest, float fastest)
    {
        for (auto& v : w.p) v = rng.nextFloat() * 2.0f - 1.0f;
        w.x = rng.nextFloat();
        w.rate = slowest + (fastest - slowest) * rng.nextFloat();
    };
    for (int t = 0; t < kNumParams; ++t)
    {
        start (slow[t], 0.03f, 0.08f);     // a new place to head for every 12 to 30 seconds
        start (quick[t], 0.12f, 0.3f);     // and a smaller one every 3 to 8
    }
}

void Life::prepare (double sr)
{
    sampleRate = sr > 0.0 ? sr : 48000.0;
    reset();
}

void Life::reset()
{
    for (auto& k : kick) k = 0.0f;
    pendingKicks = 0;
    fresh = true;
}

void Life::noteOn() noexcept
{
    ++pendingKicks;
}

void Life::apply (SynthParams& p, int level, int numSamples, bool held, float speed, const std::atomic<juce::uint8>* may) noexcept
{
    for (auto& w : walked) w = 0.0f;
    if (level <= 0 || numSamples <= 0)
    {
        for (auto& o : offsetNow) o = 0.0f;
        pendingKicks = 0;
        fresh = true;
        return;   // Off: the snapshot stays exactly the preset
    }
    const float amount = levelAmount (level);
    const float dt = (float) numSamples / (float) sampleRate;
    const float wanderSpeed = 1.0f + 0.15f * (float) level;     // higher levels also wander a little faster
    const float decay = std::exp (-dt / 4.0f);                   // a note's nudge fades over a few seconds
    const int kicks = held ? 0 : juce::jmin (8, pendingKicks);   // every note that started this block pushes each knob somewhere new
    pendingKicks = 0;
    release = held ? 0.0f : juce::jmin (1.0f, release + dt / 0.5f);

    // The tables' journey runs at the pace Life Speed sets and no other: steady, whatever is played.
    for (auto& w : walked)
        w = held ? 0.0f : dt * pace (level) * juce::jlimit (0.0f, kMaxSpeed, speed);

    // Where the journey is: between which two destinations, how far across, and how far from home.
    const auto destination = (uint32_t) (journeyMoment / Tables::kJourneySegment);
    const float along = (float) (journeyMoment / Tables::kJourneySegment - (double) destination);
    const float reach = journeyOn ? Tables::journeyAway (journeyTravelled) * journeyAmount (level) : 0.0f;

    const auto* table = moves();
    const float gateStep = fresh ? 1.0f : dt / 0.3f;   // a knob given to Life, or taken from it, while it plays eases over
    for (int t = 0; t < kNumParams; ++t)
    {
        const auto& m = table[t];
        if (! m.can)
            continue;
        const bool allowed = may != nullptr ? may[t].load (std::memory_order_relaxed) != 0 : m.usual;
        gate[t] = allowed ? juce::jmin (1.0f, gate[t] + gateStep) : juce::jmax (0.0f, gate[t] - gateStep);
        if (gate[t] <= 0.0f)
        {
            offsetNow[t] = 0.0f;
            continue;
        }
        for (int k = 0; k < kicks; ++k)
            kick[t] = juce::jlimit (-1.0f, 1.0f, kick[t] + 0.5f * (rng.nextFloat() * 2.0f - 1.0f));
        const float noise = 0.65f * slow[t].next (dt * wanderSpeed, rng) + 0.35f * quick[t].next (dt * wanderSpeed, rng);
        kick[t] *= decay;
        float offset = m.excursion * amount * (0.7f * noise + 0.3f * kick[t]);
        if (reach > 0.0f && m.furthest != m.nearest)
        {
            // each knob crosses to the next destination's setting when it likes, in the first 60% of the way
            const auto tu = (uint32_t) t;
            const float span = m.furthest - m.nearest;
            const float from = m.nearest + span * journeyHash (destination, tu, 0), to = m.nearest + span * journeyHash (destination + 1u, tu, 0);
            const float x = juce::jlimit (0.0f, 1.0f, (along - 0.3f * journeyHash (destination, tu, 1)) / 0.3f);
            offset += reach * (from + (to - from) * x * x * (3.0f - 2.0f * x));
        }
        offset = heldOffset[t] + (offset - heldOffset[t]) * release;   // held: where Freeze caught it
        if (release >= 1.0f) heldOffset[t] = offset;                   // free: a later hold with nothing to restore starts from here
        offset *= gate[t];
        offsetNow[t] = offset;

        const auto& range = paramRange (t);
        if (m.speed)
        {
            p.v[t] = juce::jlimit (range.start, range.end, p.v[t] * std::exp2 (offset));   // a ratio: the same tenth at 0.1 Hz and at 10
            continue;
        }
        const float normalised = range.convertTo0to1 (juce::jlimit (range.start, range.end, p.v[t]));
        p.v[t] = range.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, normalised + offset));
    }
    fresh = false;
}

} // namespace stacks
