#pragma once

#include <juce_core/juce_core.h>

namespace stacks
{

// `StacksTests --audit <patch.json | folder>... [--wav <dir>] [--out <file.md>] [--note <midi>]`
//
// Plays every patch through the real voice engine and effect chain, offline,
// and measures what comes out: level, attack time, release length and shape,
// spectral centroid, high and low energy, stereo width, and how much the
// oscillator aliases on a high note. One line per patch, a summary with the
// worst offenders, optionally the renders as WAV files. The engine's own
// benchmark: run it before and after a DSP change and compare the tables.
int audioAudit (const juce::StringArray& args);

// `StacksTests --level <folder>... [--target <dBFS>] [--dry-run]`
//
// Evens out a library's loudness: every patch is rendered (one note, the
// category's usual octave), and its Master is moved so the note peaks at the
// target (-10 dBFS by default) within Master's range. Only master_gain changes.
int levelPatches (const juce::StringArray& args);

// Twenty-four quick notes of a long-release sine pad on sixteen voices, so the
// last eight steal. Returns the largest sample-to-sample jump in the output as a
// fraction of the peak: a one-sample cut reads near 1, a fade near the sine's
// own slope (0.03). Printed and checked by the engine tests.
float stealJumpRatio();

// A held note with Life reshaping its table at full amount while the position
// moves as fast as it does at level 5 under fast playing. Returns the largest
// sample-to-sample jump as a fraction of the peak (a click reads near 1) and,
// through the references, the level against the same note without Life (dB)
// and how much the harmonics move (the mean change of harmonics 2 to 16
// between windows half a second apart, in dB).
// With `newShapes`, new shapes arrive on the ring while the note is held (LifeShapes), and their count comes back.
float lifeJumpRatio (const char* table, float& levelDb, float& harmonicMoveDb, int* newShapes = nullptr, float unitsPerSecond = 0.35f);
float lifeNoteDifferenceDb (bool frozen);   // two notes in a row at full Life with the tables still: the largest difference between their harmonics, dB

// Oscillator A alone at C7 with the given warp and amount (the audit's alias
// measure): energy between the harmonics against the harmonics, in dB.
float warpAliasDb (int warp, float amount, const char* table);

} // namespace stacks
