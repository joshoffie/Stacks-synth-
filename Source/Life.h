#pragma once

#include <juce_core/juce_core.h>
#include "Parameters.h"

namespace stacks
{

// Life: the sound travels as it plays. Most of it happens inside the wavetables:
// every oscillator's table journeys from its own wave through one invented
// timbre after another (LifeShapes), and this class says how fast that journey
// runs: steadily, faster at higher levels, a little faster while it is played.
// The knobs go with it: each destination of the journey is a setting of theirs
// too, further from the preset the further the journey has gone; and where they
// are they wander a little, never in a cycle. All of it is an offset layer on
// the block's parameter snapshot. The saved values are never touched, so Off is
// the preset exactly, and every knob shows the movement through its live marker.
class Life
{
public:
    explicit Life (juce::int64 seed = 0);         // 0: different every time; anything else repeats (the tests)
    void prepare (double sampleRate);
    void reset();                                 // back to the preset's values on the next block
    void noteOn() noexcept;                       // audio thread: a note just started
    // audio thread, level 0 (off) .. 5. `held` (Freeze): nothing moves, every knob stays where holdOffsets put it.
    void apply (SynthParams&, int level, int numSamples, bool held = false) noexcept;

    static constexpr int kLevels = 5;
    static constexpr int kTargets = 19;
    static float levelAmount (int level) noexcept;   // how far level 1..5 reaches, 0..1 of each target's excursion
    static float journeyAmount (int level) noexcept; // how far level 1..5 lets the knobs travel with the tables, 0..1 of each target's journey
    static bool isTarget (int paramIndex) noexcept;  // one of the knobs Life moves

    // The wavetables themselves: how far each oscillator's table is blended toward
    // where its drift has taken it (0 Off .. 1 at level 5), and how many seconds of
    // that drift this block covers for each oscillator.
    static float shapeAmount (int level) noexcept;
    float walkSeconds (int osc) const noexcept     { return walked[juce::jlimit (0, kNumOscs - 1, osc)]; }

    // The journey. The tables travel from one invented timbre to the next (LifeShapes), and the knobs go
    // with them: each destination has a setting of its own for every knob Life moves (the filter a
    // little more open, more resonance, a different width, more of an effect...), reached while the
    // table crosses over and kept while it has arrived, and further from the preset the further the
    // journey has gone. Tell it where oscillator A's journey is before apply(): the moment it has
    // reached and how long it has travelled, in seconds of drift.
    void setJourney (bool travelling, double moment, double travelled) noexcept   { journeyOn = travelling; journeyMoment = moment; journeyTravelled = travelled; }

    // Freeze: where Life has every knob now (a fraction of its travel), and the
    // place to keep them while held. Let go, they ease back into the wander.
    float offset (int k) const noexcept            { return offsetNow[juce::jlimit (0, kTargets - 1, k)]; }
    void holdOffsets (const float* offsets) noexcept;

private:
    // Fractions of the knob's range at level 5: how far it wanders; the least and most a destination moves it.
    // A `speed` (an LFO's Rate) moves by a ratio instead, the same wherever its steep knob is set: the numbers are octaves.
    struct Target { P param; float excursion; float nearest, furthest; bool speed = false; };
    static const Target targets[kTargets];
    // Smooth noise that never repeats: random values a step apart, joined by a curve through them.
    struct Wander
    {
        float p[4] {}, x = 0.0f, rate = 0.05f;
        float next (float dt, juce::Random&) noexcept;
    };
    Wander slow[kTargets], quick[kTargets], pace[kNumOscs];
    float kick[kTargets] {};
    float offsetNow[kTargets] {}, heldOffset[kTargets] {};
    float release = 1.0f;                           // 0 while held, back to 1 over half a second after
    float stirFast = 0.0f, stirSlow = 0.0f;         // what the notes have stirred up: a push that fades in a quarter second, a wake that fades in a few
    float walked[kNumOscs] {};
    bool journeyOn = false;
    double journeyMoment = 0.0, journeyTravelled = 0.0;
    double sampleRate = 48000.0;
    juce::Random rng;
    int pendingKicks = 0;
};

} // namespace stacks
