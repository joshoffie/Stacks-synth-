#include "Life.h"
#include <cmath>

namespace stacks
{

// How far each knob may wander at level 5, as a fraction of its travel. Small on
// purpose: the movement belongs to the tables' own shapes. Nothing here may be
// heard as a sweep, so whatever sets how loud or how bright a sound is (the
// cutoff, the envelope, the mixes) moves least: the cutoff under half an octave.
const Life::Target Life::targets[Life::kTargets] = {
    { P::oscA_morph, 0.10f }, { P::oscB_morph, 0.08f }, { P::oscC_morph, 0.08f }, { P::oscA_warp_amt, 0.12f }, { P::fm_amount, 0.06f },
    { P::filter_cutoff, 0.04f }, { P::filter_res, 0.10f }, { P::filter_env, 0.06f },
    { P::unison_detune, 0.25f }, { P::unison_spread, 0.30f },
    { P::lfo1_rate, 0.25f }, { P::lfo2_rate, 0.20f },
    { P::chorus_mix, 0.15f }, { P::delay_mix, 0.10f }, { P::reverb_mix, 0.12f }, { P::dist_drive, 0.08f }, { P::char_sat, 0.10f },
    { P::aenv_attack, 0.04f }, { P::aenv_release, 0.10f },
};

bool Life::isTarget (int paramIndex) noexcept
{
    for (const auto& t : targets) if ((int) t.param == paramIndex) return true;
    return false;
}

float Life::shapeAmount (int level) noexcept
{
    static const float amounts[kLevels + 1] = { 0.0f, 0.15f, 0.3f, 0.5f, 0.75f, 1.0f };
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
    for (int t = 0; t < kTargets; ++t)
    {
        start (slow[t], 0.03f, 0.08f);     // a new place to head for every 12 to 30 seconds
        start (quick[t], 0.12f, 0.3f);     // and a smaller one every 3 to 8
    }
    for (auto& w : pace) start (w, 0.05f, 0.12f);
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
    stirFast = stirSlow = 0.0f;
}

void Life::noteOn() noexcept
{
    ++pendingKicks;
}

void Life::apply (SynthParams& p, int level, int numSamples, bool held) noexcept
{
    for (auto& w : walked) w = 0.0f;
    if (level <= 0 || numSamples <= 0)
    {
        for (auto& o : offsetNow) o = 0.0f;
        pendingKicks = 0;
        return;   // Off: the snapshot stays exactly the preset
    }
    const float amount = levelAmount (level);
    const float dt = (float) numSamples / (float) sampleRate;
    const float speed = 1.0f + 0.15f * (float) level;     // higher levels also wander a little faster
    const float decay = std::exp (-dt / 4.0f);             // a note's nudge fades over a few seconds

    // Every note that started this block stirs the tables up and pushes each knob somewhere new.
    while (pendingKicks > 0)
    {
        --pendingKicks;
        if (held)
            continue;
        for (int t = 0; t < kTargets; ++t)
            kick[t] = juce::jlimit (-1.0f, 1.0f, kick[t] + 0.5f * (rng.nextFloat() * 2.0f - 1.0f));
        stirFast = juce::jmin (3.0f, stirFast + 1.5f);
        stirSlow = juce::jmin (1.5f, stirSlow + 0.5f);
    }
    release = held ? 0.0f : juce::jmin (1.0f, release + dt / 0.5f);

    // The tables' drift: half speed at 1, full speed at 5, each oscillator at a pace of its own that
    // breathes, and faster for a moment after every note (a push, then a wake that settles).
    stirFast *= std::exp (-dt / 0.25f);
    stirSlow *= std::exp (-dt / 2.5f);
    for (int o = 0; o < kNumOscs; ++o)
    {
        const float breath = 1.0f + 0.35f * pace[o].next (dt, rng);
        walked[o] = held ? 0.0f : dt * (0.38f + 0.124f * (float) level) * breath * (1.0f + stirFast + stirSlow);
    }

    for (int t = 0; t < kTargets; ++t)
    {
        const float noise = 0.65f * slow[t].next (dt * speed, rng) + 0.35f * quick[t].next (dt * speed, rng);
        kick[t] *= decay;
        float offset = targets[t].excursion * amount * (0.7f * noise + 0.3f * kick[t]);
        offset = heldOffset[t] + (offset - heldOffset[t]) * release;   // held: where Freeze caught it
        if (release >= 1.0f) heldOffset[t] = offset;                   // free: a later hold with nothing to restore starts from here
        offsetNow[t] = offset;

        const int index = (int) targets[t].param;
        const auto& range = paramRange (index);
        const float normalised = range.convertTo0to1 (juce::jlimit (range.start, range.end, p.v[index]));
        p.v[index] = range.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, normalised + offset));
    }
}

} // namespace stacks
