#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include "Parameters.h"

namespace stacks
{

// Life: the sound travels as it plays. Most of it happens inside the wavetables:
// every oscillator's table journeys from its own wave through one invented
// timbre after another (LifeShapes), and this class says how fast that journey
// runs: at the pace Life Speed sets, and nothing else (a faster level a little
// faster). The knobs go with it: each destination of the journey is a setting
// of theirs too, further from the preset the further the journey has gone; and
// where they are they wander a little, never in a cycle. Which knobs is the
// player's to say (right-click a knob): Life has its usual ones, any of them
// can be taken from it and any other continuous knob given to it. All of it is
// an offset layer on the block's parameter snapshot. The saved values are never
// touched, so Off is the preset exactly, and every knob shows the movement
// through its live marker.
class Life
{
public:
    explicit Life (juce::int64 seed = 0);         // 0: different every time; anything else repeats (the tests)
    void prepare (double sampleRate);
    void reset();                                 // back to the preset's values on the next block
    void noteOn() noexcept;                       // audio thread: a note just started
    // Audio thread, level 0 (off) .. 5. `held` (Freeze): nothing moves, every knob stays where holdOffsets put it.
    // `speed` is Life Speed: how fast the tables travel, 1 the usual pace. `may` (kNumParams flags, or null for
    // Life's usual knobs) says which knobs it may move; one taken from it eases back to where it is set.
    void apply (SynthParams&, int level, int numSamples, bool held = false, float speed = 1.0f, const std::atomic<juce::uint8>* may = nullptr) noexcept;

    static constexpr int kLevels = 5;
    static constexpr int kTargets = kNumParams;      // offsets and holds are kept per parameter
    static constexpr float kMaxSpeed = 80.0f;        // at level 5, a new keyframe of a small table every two milliseconds
    static float levelAmount (int level) noexcept;   // how far level 1..5 reaches, 0..1 of each knob's excursion
    static float journeyAmount (int level) noexcept; // how far level 1..5 lets the knobs travel with the tables, 0..1 of each knob's journey
    static float pace (int level) noexcept;          // seconds of journey per second at Life Speed 1: half speed at level 1, full at 5
    static bool isTarget (int paramIndex) noexcept;  // one of the knobs Life moves unless told otherwise
    static bool canMove (int paramIndex) noexcept;   // a knob Life could be given: any continuous one, but for the master volume and its own speed

    // The wavetables themselves: how far each oscillator's table is blended toward
    // where its drift has taken it (0 Off .. 1 at level 5), and how many seconds of
    // that drift this block covers for each oscillator.
    static float shapeAmount (int level) noexcept;
    float walkSeconds (int osc) const noexcept     { return walked[juce::jlimit (0, kNumOscs - 1, osc)]; }

    // The journey. The tables travel from one invented timbre to the next (LifeShapes), and the knobs go
    // with them: each destination has a setting of its own for every knob Life moves (the filter a
    // little more open, more resonance, a different width...), reached while the table crosses over and
    // kept while it has arrived, and further from the preset the further the journey has gone. Tell it
    // where oscillator A's journey is before apply(): the moment it has reached and how long it has
    // travelled, in seconds of drift.
    void setJourney (bool travelling, double moment, double travelled) noexcept   { journeyOn = travelling; journeyMoment = moment; journeyTravelled = travelled; }

    // Freeze: where Life has a knob now (a fraction of its travel; octaves for a speed), and the
    // place to keep every knob while held (kNumParams of them). Let go, they ease back into the wander.
    float offset (int paramIndex) const noexcept   { return offsetNow[juce::jlimit (0, kNumParams - 1, paramIndex)]; }
    void holdOffsets (const float* offsets) noexcept;

private:
    // Per knob, as fractions of its range at level 5: how far it wanders where it is; the least and most a
    // destination of the journey moves it. A `speed` (an LFO's Rate) moves by a ratio instead, the same
    // wherever its steep knob is set: the numbers are octaves.
    struct Move { float excursion = 0.0f, nearest = 0.0f, furthest = 0.0f; bool speed = false, can = false, usual = false; };
    static const Move* moves() noexcept;            // kNumParams of them
    // Smooth noise that never repeats: random values a step apart, joined by a curve through them.
    struct Wander
    {
        float p[4] {}, x = 0.0f, rate = 0.05f;
        float next (float dt, juce::Random&) noexcept;
    };
    Wander slow[kNumParams], quick[kNumParams];
    float kick[kNumParams] {};
    float offsetNow[kNumParams] {}, heldOffset[kNumParams] {};
    float gate[kNumParams] {};                      // 0..1: how much of its offset a knob gets (eases in and out as it is given to Life or taken from it)
    bool fresh = true;                              // Life was off: the knobs it has are its at once
    float release = 1.0f;                           // 0 while held, back to 1 over half a second after
    float walked[kNumOscs] {};
    bool journeyOn = false;
    double journeyMoment = 0.0, journeyTravelled = 0.0;
    double sampleRate = 48000.0;
    juce::Random rng;
    int pendingKicks = 0;
};

} // namespace stacks
