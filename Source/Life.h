#pragma once

#include <juce_core/juce_core.h>
#include "Parameters.h"

namespace stacks
{

// Life: the sound slowly wanders as it plays. An offset layer on a handful of
// knobs, driven by slow noise plus a nudge on every note, added to the block's
// parameter snapshot after the preset's values are read and before anything
// else sees them. The saved values are never touched, so Off is the preset
// exactly, and every knob shows the movement through its live marker.
class Life
{
public:
    Life();
    void prepare (double sampleRate);
    void reset();                                 // back to the preset's values on the next block
    void noteOn() noexcept;                       // audio thread: a note just started
    void apply (SynthParams&, int level, int numSamples, bool tablesHeld = false) noexcept;   // audio thread, level 0 (off) .. 5

    static constexpr int kLevels = 5;
    static float levelAmount (int level) noexcept;   // how far level 1..5 reaches, 0..1 of each target's excursion
    static bool isTarget (int paramIndex) noexcept;  // one of the knobs Life moves

    // The wavetables themselves: how far each oscillator's table is blended toward
    // its Life variants (0 Off .. 1 at level 5), and where on the ring of variants
    // each oscillator is. The position drifts at its own pace per oscillator and
    // every note pushes it on, eased so a held note never hears a step.
    static float shapeAmount (int level) noexcept;
    float shapePosition (int osc) const noexcept   { return shapePos[juce::jlimit (0, kNumOscs - 1, osc)]; }
    void setShapePosition (int osc, float pos) noexcept   { shapePos[juce::jlimit (0, kNumOscs - 1, osc)] = shapeTarget[juce::jlimit (0, kNumOscs - 1, osc)] = pos; }

    // Freeze: with `tablesHeld`, the tables stop where they are. The ring
    // positions stand still, and the knobs that are the tables' own (the three
    // Morphs and A's warp amount) stay at the offsets given here while every
    // other knob keeps wandering. Let go, they ease back into the drift.
    static constexpr int kTableTargets = 4;
    float tableOffset (int k) const noexcept       { return tableOffsetNow[juce::jlimit (0, kTableTargets - 1, k)]; }   // where Life has knob k now, as a fraction of its travel
    void holdTableOffsets (const float* offsets) noexcept   { for (int k = 0; k < kTableTargets; ++k) heldOffset[k] = offsets[k]; }

private:
    struct Target { P param; float excursion; };    // excursion: fraction of the knob's range at level 5
    static constexpr int kTargets = 19;
    static const Target targets[kTargets];
    float phase[kTargets][3] {}, rate[kTargets][3] {};
    float kick[kTargets] {};
    float shapePos[kNumOscs] {}, shapeTarget[kNumOscs] {}, shapePhase[kNumOscs] {}, shapeRate[kNumOscs] {};
    float tableOffsetNow[kTableTargets] {}, heldOffset[kTableTargets] {};
    float release = 1.0f;                           // 0 while the tables are held, back to 1 over half a second after
    double sampleRate = 48000.0;
    juce::Random rng;
    int pendingKicks = 0;
};

} // namespace stacks
