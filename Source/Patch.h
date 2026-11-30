#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <optional>

#include "Parameters.h"
#include "LfoTable.h"
#include "Wavetable.h"

namespace stacks
{

// A complete sound: a name, a few words about it, and a value for every
// parameter. This is what the generators produce and what gets saved as JSON.
struct Patch
{
    Patch(); // every parameter at its default

    juce::String name { "Init" };
    juce::String description;
    juce::String category;                 // e.g. "Pad", "Bass" — free text
    juce::String origin;                   // "AI" when a language model designed it, otherwise empty
    bool isGrown() const noexcept          { return origin == "grown" || origin == "AI"; }   // designed by the engine (older files say "AI")
    std::array<float, kNumParams> values;  // real-world values; Choice params hold the index
    std::array<juce::String, kNumLfos> lfoShapes; // drawn LFO shapes as point JSON, empty = none
    std::array<juce::String, 4> userWaves;        // file names of the imported wavetables in User 1-4
    juce::String sampleFile;                       // the sample oscillator's file (name in the Samples folder, or a full path)
    juce::String seqSteps;                         // the sequencer lane: JSON array of up to 16 values -1..1 (empty = flat)
    juce::String lifeHold;                         // Freeze: the shapes Life's tables are held at, as JSON (empty = they move); see StacksAudioProcessor::setLifeFrozen
    std::array<WaveSpec, kNumOscs> waves;         // designed tables behind "Custom" for osc A, B and C
    static const char* waveKey (int osc) noexcept { return osc == 0 ? "waveA" : osc == 1 ? "waveB" : "waveC"; }   // JSON keys
    juce::StringArray tags;                // lowercase words a producer would search for
    juce::String parentName;               // the sound this one grew from (empty for fresh ideas)
    juce::String prompt;                   // the direction it was designed to
    juce::String recipe;                   // the engine recipe a fresh patch was written to ("fm", "two saws"), "grow:far", "random"; the tuning rig reads it
    juce::String filePath;                 // library file this patch is saved as (not part of the JSON)
    bool favourite = false;                // the heart

    float get (P p) const noexcept { return values[(size_t) p]; }
    void set (P p, float v) noexcept { set ((int) p, v); }
    void set (int index, float v) noexcept; // clamps to range, rounds Int/Choice

    bool sameValuesAs (const Patch& other) const noexcept;

    // JSON: {"name": ..., "description": ..., "category": ..., "params": {"oscA_wave": "Saw", "filter_cutoff": 1200, ...}}
    // Parameters missing from the JSON take their value from `base` (defaults when null).
    juce::var toVar() const;
    juce::var paramsToVar() const;
    juce::String toJson() const;
    static std::optional<Patch> fromVar (const juce::var&, const Patch* base = nullptr);
    static std::optional<Patch> fromJson (const juce::String&, const Patch* base = nullptr);
    // A file in the library is a sound only when it says so: a "params" object, or parameter ids of
    // its own. Other JSON that happens to sit there (the theme, a skin's manifest) reads as a default
    // patch through fromVar, so whatever opens or rewrites library files asks this first.
    static bool looksLikePatch (const juce::var&);

    // Read the live parameter values / push this patch into the processor.
    // Both are message-thread operations.
    static Patch capture (const juce::AudioProcessorValueTreeState&);
    void applyTo (juce::AudioProcessorValueTreeState&) const;

    // Where drawn LFO shapes live inside the processor's state tree.
    static const juce::Identifier& lfoShapesTreeType();
    static juce::Identifier lfoShapeProperty (int k);
    static const juce::Identifier& userWavesTreeType();
    static juce::Identifier userWaveProperty (int slot);
    static const juce::Identifier& customWavesTreeType();   // the designed tables, as JSON per oscillator
    static juce::Identifier customWaveProperty (int osc);
    static const juce::Identifier& sampleTreeType();        // the sample oscillator's file
    static const juce::Identifier& sampleFileProperty();
    static const juce::Identifier& sequenceTreeType();       // the sequencer lane
    static const juce::Identifier& sequenceStepsProperty();
    static const juce::Identifier& lifeHoldTreeType();       // Freeze: the held table shapes
    static const juce::Identifier& lifeHoldProperty();
};

// Keeps a patch in tune with the note that is played: oscillator A only at
// octaves, an audible oscillator B only at octaves (classic FM ratios are
// allowed when B is a silent modulator), fine detune and pitch-LFO depth capped.
void keepPatchInTune (Patch&);

// Gives a patch its macro routings if it has none: Brightness > Cutoff and so
// on, in free slots from the top down, so every sound answers the big knobs.
void ensureMacroRoutings (Patch&);

// A blend of two sounds: t = 0 is `from`, 1 is `to`, past 1 keeps going in the
// same direction (clamped to each knob's range). Knobs move in normalised
// space; choices and designed tables switch over at 0.5. Kept in tune.
Patch morphPatch (const Patch& from, const Patch& to, float t);

// Tags from the sound itself (category, dark/bright, plucky, wide, moving...).
juce::StringArray autoTags (const Patch&);

// Plain-words tips: what the main knobs do for this sound and what to try. Instant, no model.
juce::String patchTips (const Patch&);

// A short, human-readable account of how a patch is built
// ("Saw + Pulse(-12), 4-voice unison, LP24 @ 1.2 kHz, slow attack, big reverb").
juce::String describePatch (const Patch&);

} // namespace stacks
