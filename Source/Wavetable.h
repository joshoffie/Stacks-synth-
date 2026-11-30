#pragma once

#include <cmath>
#include <algorithm>

#include <juce_core/juce_core.h>
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace stacks
{

// What Life needs to know about a table to reshape it: its frames, how many,
// and the three variants it was built with. Lives as long as its table, and
// its address is the table's identity.
struct TableRef
{
    const float* data = nullptr;    // [frame][level][kStride]
    const float* fixed = nullptr;   // the built-in variants, [variant][frame][level][kStride]
    int frames = 0;
    uint32_t serial = 0;            // unlike any other table's, so a new table at an old address is never mistaken for it
    static uint32_t nextSerial() noexcept { static std::atomic<uint32_t> n { 0 }; return ++n; }
};

// Life's ring of shapes for one oscillator, as its voices read it this block
// (LifeShapes fills it in: the next keyframes of the table's drift arrive while
// you play, each into the slot behind the one being read).
struct LifeRing
{
    static constexpr int kSlots = 32;   // room for the keyframes a fast journey needs made ahead; a slow one keeps four on it
    const TableRef* table = nullptr;   // the table these shapes are of; a voice reading any other table uses that table's own three
    const float* slot[kSlots] {};      // each [frame][level][kStride]; a slot with nothing made yet is the table itself
    const float* level[kSlots] {};     // each [frame][Tables::kLifeComp]: the gain that makes that shape as loud as the table through a low-pass (Tables::lifeLevel; null: 1)
    float gain = 0.0f;                 // how far in the ring is: 0 while its first shapes are being made, eased to 1
};

// Shared constants for every table: one cycle is kSize samples, each stored at
// kLevels mip levels with fewer harmonics than the last, so high notes don't alias.
struct Tables
{
    static constexpr int kLevels = 10;        // level k keeps harmonics up to 1024 >> k
    static constexpr int kSize   = 2048;      // samples per cycle
    static constexpr int kStride = kSize + 1; // +1 guard sample for interpolation

    // Band-limits one cycle into kLevels tables (dst holds kLevels * kStride floats).
    // `normalise` scales the full-bandwidth cycle to peak 1 first.
    static void buildMips (const float* cycle, float* dst, bool normalise = true);

    // Life: every table carries kLifeVariants relatives of itself, the same
    // frames with their harmonics reshaped (a tilt, a moving formant ripple, the
    // odd/even balance, each harmonic a little up or down and turned in phase,
    // a few faint new ones), as loud as the original. A voice reads between two
    // neighbouring variants at a slowly wandering position and blends that with
    // the table itself, so the wave's own shape drifts while it plays instead of
    // only its Morph position. Laid out [variant][frame][level][kStride].
    static constexpr int kLifeVariants = 3;
    static void buildLife (const float* base, int frames, std::vector<float>& life);

    // One relative of a table. Numbers 0 .. kLifeVariants-1 are the three every
    // table is built with. Any other number is a keyframe of the table's journey:
    // the wave at drift time `idea * walkStep (frames)`, having set out from
    // keyframe `home` (none given: just setting out). The journey passes through
    // one invented timbre after another and leaves the table's own wave further
    // behind the longer it has travelled, every harmonic crossing over when it
    // likes and stirring a little where it is. The same two numbers are the same
    // wave on any day (LifeShapes makes the keyframes one after another while you
    // play). Neighbouring keyframes are a small step apart, so a blend between
    // them is the journey itself.
    // dst holds frames * kLevels * kStride floats, laid out [frame][level][kStride].
    struct WalkSource   // what whoever makes many keyframes of one table keeps between them
    {
        const float* base = nullptr; int frames = 0;
        std::vector<float> spectra;          // the table's harmonics
        uint32_t segment = 0xffffffffu;      // which two destinations `from` and `to` are
        std::vector<float> from, to;         // [frame][harmonic] as (re, im)
    };
    static void buildVariant (const float* base, int frames, uint32_t idea, float* dst, WalkSource* kept = nullptr, uint32_t home = 0xffffffffu, float* level = nullptr);
    // A keyframe is as loud as its table over the whole band. Through a low-pass that is not enough: a
    // sound whose harmonics have moved up is quieter behind a closed filter, one whose harmonics have
    // moved down is louder. So every keyframe comes with a small table, per frame: the gain that makes
    // it as loud as the table's own frame through a low-pass whose cutoff sits `x` times the note's
    // pitch, for x = 1, 1.41, 2 ... 64 (kLifeCompPoints of them), once for a 12 dB and once for a 24 dB
    // slope (the slopes as the filters have them: already a few dB down well under the cutoff). A voice
    // looks up its own note against its own cutoff. `level` holds frames * kLifeComp floats.
    static constexpr int kLifeCompPoints = 13;
    static constexpr int kLifeComp = 2 * kLifeCompPoints;
    static float lifeResponse (int slope, float harmonicOverCutoff) noexcept   // how much of a harmonic's energy a low-pass lets by
    {
        const float u2 = harmonicOverCutoff * harmonicOverCutoff;
        if (slope == 0) return 1.0f / (1.0f + u2 * u2);                        // 12 dB: two poles, flat to the cutoff
        const float one = 1.0f / (1.0f + u2);                                   // 24 dB: four poles in a row, 12 dB down at the cutoff
        return one * one * one * one;
    }
    // slope: 0 a 12 dB low-pass, 1 a 24 dB one, anything else no low-pass at all (the whole band: 1).
    static float lifeLevel (const float* level, int frames, float morph, int slope, float cutoffOverPitch) noexcept
    {
        if (level == nullptr || frames <= 0 || slope < 0 || slope > 1)
            return 1.0f;
        const float at = 2.0f * std::log2 (juce::jmax (1.0f, cutoffOverPitch));
        if (at >= (float) (kLifeCompPoints - 1))
            return 1.0f;   // wide open
        const int f = juce::jlimit (0, frames - 1, (int) std::lround (morph * (float) (frames - 1)));
        const float* row = level + (size_t) f * (size_t) kLifeComp + (size_t) slope * (size_t) kLifeCompPoints;
        const int i = (int) at;
        const float open = i + 1 >= kLifeCompPoints - 1 ? 1.0f : row[i + 1];   // the last point is the open end
        return row[i] + (at - (float) i) * (open - row[i]);
    }

    static double walkStep (int frames) noexcept;   // seconds of the drift from one keyframe to the next
    static constexpr double kJourneySegment = 20.0;   // seconds of drift from one destination to the next: twelve crossing over, eight arrived
    static constexpr double kJourneyAway = 90.0;      // seconds of drift until none of the table's own wave is left
    static float journeyAway (double travelled) noexcept;   // 0 at home .. 1 with nothing of home left

    // The table at `morph`, blended `amt` (0..1) of the way toward the variants at
    // ring position `pos` (any value; it wraps every kLifeVariants).
    static float readLife (const float* base, const float* life, int frames, float level, float morph, float phase, float pos, float amt) noexcept
    {
        const float a = read (base, frames, level, morph, phase);
        if (amt <= 0.001f || life == nullptr)
            return a;
        pos -= (float) kLifeVariants * std::floor (pos / (float) kLifeVariants);
        int i0 = (int) pos;
        if (i0 >= kLifeVariants) i0 = kLifeVariants - 1;
        const float t = pos - (float) i0;
        const int i1 = (i0 + 1) % kLifeVariants;
        const size_t span = (size_t) frames * kLevels * kStride;
        const float v0 = read (life + (size_t) i0 * span, frames, level, morph, phase);
        const float v1 = read (life + (size_t) i1 * span, frames, level, morph, phase);
        return a + amt * (v0 + t * (v1 - v0) - a);
    }

    // The same with the two shapes handed in: `t` of the way from shape0 to shape1, the shapes scaled by `gain`.
    static float readShaped (const float* base, const float* shape0, const float* shape1, int frames, float level, float morph, float phase, float t, float amt, float gain = 1.0f) noexcept
    {
        const float a = read (base, frames, level, morph, phase);
        const float v0 = read (shape0, frames, level, morph, phase);
        const float v1 = read (shape1, frames, level, morph, phase);
        return a + amt * (gain * (v0 + t * (v1 - v0)) - a);
    }

    // Mip level whose harmonics stay below Nyquist for this fundamental.
    static int levelFor (float freqHz, double sampleRate) noexcept
    {
        const float x = freqHz * (float) kSize / (float) sampleRate; // = freq * 1024 / nyquist
        if (x <= 1.0f) return 0;
        const int level = (int) std::ceil (std::log2 (x));
        return level < kLevels ? level : kLevels - 1;
    }

    // The same as a fraction: the integer part is the safe level, the fraction
    // says how far the pitch has climbed toward the next one. Read with the
    // fractional overload below, two levels blend and a pitch sweep never
    // steps in brightness (the blend leans on the duller level late, so it
    // never lets a harmonic past Nyquist).
    static float levelForF (float freqHz, double sampleRate) noexcept
    {
        const float x = freqHz * (float) kSize / (float) sampleRate;
        if (x <= 1.0f) return 0.0f;
        const float lx = std::log2 (x);
        const float safe = std::ceil (lx);
        const float w = lx - (safe - 1.0f);          // (0, 1]: 1 means the next level is due
        return std::min ((float) (kLevels - 1), safe + w);
    }

    // Interpolated read from a frame set laid out [frame][level][kStride].
    static float read (const float* data, int frames, float level, float morph, float phase) noexcept
    {
        const int l0 = (int) level;
        const float w = level - (float) l0;
        const float a = read (data, frames, l0, morph, phase);
        if (w < 1.0e-3f || l0 + 1 >= kLevels)
            return a;
        const float w2 = w * w;                      // stay bright for most of the octave, fade late
        return a + w2 * (read (data, frames, l0 + 1, morph, phase) - a);
    }

    // Interpolated read from a frame set laid out [frame][level][kStride].
    static float read (const float* data, int frames, int level, float morph, float phase) noexcept
    {
        const float fpos = morph * (float) (frames - 1);
        int f0 = (int) fpos;
        if (f0 >= frames - 1) f0 = juce::jmax (0, frames - 2);
        const float ft = frames > 1 ? fpos - (float) f0 : 0.0f;
        const int f1 = juce::jmin (frames - 1, f0 + 1);

        const float x = phase * (float) kSize;
        int i0 = (int) x;
        if (i0 >= kSize) i0 = kSize - 1;
        if (i0 < 0) i0 = 0;
        const float t = x - (float) i0;

        const float* a = data + ((size_t) f0 * kLevels + (size_t) level) * kStride;
        const float* b = data + ((size_t) f1 * kLevels + (size_t) level) * kStride;
        const float sa = a[i0] + t * (a[i0 + 1] - a[i0]);
        const float sb = b[i0] + t * (b[i0 + 1] - b[i0]);
        return sa + ft * (sb - sa);
    }
};

// The ten built-in morphing wavetables, generated once at startup.
class WavetableBank
{
public:
    static constexpr int kNumBuiltIn = 10;
    static constexpr int kFrames = 8;
    static constexpr int kLevels = Tables::kLevels;
    static constexpr int kSize = Tables::kSize;
    static constexpr int kStride = Tables::kStride;

    WavetableBank();

    float read (int wave, int level, float morph, float phase) const noexcept
    {
        return Tables::read (data.data() + (size_t) wave * kFrames * kLevels * kStride, kFrames, level, morph, phase);
    }
    float read (int wave, float level, float morph, float phase) const noexcept
    {
        return Tables::read (data.data() + (size_t) wave * kFrames * kLevels * kStride, kFrames, level, morph, phase);
    }
    // The table with Life: its shape `amt` of the way toward its variants at `pos`.
    float readLife (int wave, float level, float morph, float phase, float pos, float amt) const noexcept
    {
        const size_t span = (size_t) kFrames * kLevels * kStride;
        return Tables::readLife (data.data() + (size_t) wave * span, life.data() + (size_t) wave * Tables::kLifeVariants * span, kFrames, level, morph, phase, pos, amt);
    }

    static int levelFor (float freqHz, double sampleRate) noexcept { return Tables::levelFor (freqHz, sampleRate); }
    const TableRef& ref (int wave) const noexcept               { return refs[wave < 0 ? 0 : wave >= kNumBuiltIn ? kNumBuiltIn - 1 : wave]; }

private:
    static double sampleFn (int wave, double morph, double phase);
    std::vector<float> data;
    std::vector<float> life;   // [wave][variant][frame][level][kStride]
    TableRef refs[kNumBuiltIn];
};

// An imported wavetable: `frames` cycles, each band-limited.
struct UserTable
{
    juce::String name;
    int frames = 0;
    std::vector<float> data;   // [frame][level][kStride]

    float read (int level, float morph, float phase) const noexcept
    {
        return Tables::read (data.data(), frames, level, morph, phase);
    }
    float read (float level, float morph, float phase) const noexcept
    {
        return Tables::read (data.data(), frames, level, morph, phase);
    }
    std::vector<float> life;   // the Life variants, [variant][frame][level][kStride]; empty until buildLife()
    TableRef ref;              // for Life's ring; filled in by buildLife(), after which the table must not change
    void buildLife()           { Tables::buildLife (data.data(), frames, life); ref = { data.data(), life.data(), frames, TableRef::nextSerial() }; }
    float readLife (float level, float morph, float phase, float pos, float amt) const noexcept
    {
        return Tables::readLife (data.data(), life.empty() ? nullptr : life.data(), frames, level, morph, phase, pos, amt);
    }
};

// A wavetable described by its spectrum: 2-4 frames of harmonic amplitudes
// (harmonic 1 = the fundamental); the Morph knob sweeps from the first frame
// to the last. `tail` continues the series above the listed harmonics with a
// 1/k slope, so a table can be as bright as a saw without listing 1000 numbers.
// This is what the AI (and the random breeder) design; it lives inside a patch.
struct WaveSpec
{
    static constexpr int kHarmonics = 16;
    static constexpr int kMaxFrames = 4;

    juce::String name;
    float tail = 0.0f;                        // 0..1
    float scatter = 0.0f;                     // 0..1: how far the harmonics' phases are spread. 0 keeps them in step (a sharp,
                                              // buzzy peak like a saw); 1 scrambles them (the same spectrum, round and smooth)
    std::vector<std::vector<float>> frames;   // each kHarmonics amplitudes, 0..1

    // The phase harmonic k (1-based) is given at a scatter amount: a fixed
    // pseudo-random angle per harmonic, scaled, so every frame of a table and
    // the display agree.
    static float harmonicPhase (int k, float scatter) noexcept
    {
        uint32_t x = (uint32_t) k * 2654435761u;
        x ^= x >> 15; x *= 0x2c1b3c6dU; x ^= x >> 12; x *= 0x297a2d39U; x ^= x >> 15;
        const float u = (float) (x & 0xffffffU) / 16777216.0f * 2.0f - 1.0f;   // -1..1
        return scatter * 3.14159265f * u;
    }

    bool isEmpty() const noexcept { return frames.empty(); }
    bool operator== (const WaveSpec&) const noexcept;
    bool operator!= (const WaveSpec& o) const noexcept { return ! (*this == o); }

    // Stored as 0..1 amplitudes ("frames"). The language model writes digits
    // 0-9 instead ("spectra": 0 = silent, 9 = full, 4 dB per step); both are read.
    juce::var toVar (bool asDigits = false) const;
    static std::optional<WaveSpec> fromVar (const juce::var&);
    juce::String toJson (bool asDigits = false) const;
    static std::optional<WaveSpec> fromJson (const juce::String&);

    static float digitToAmplitude (int digit) noexcept;
    static int amplitudeToDigit (float amplitude) noexcept;
};

// Renders a spectrum into a playable, band-limited 16-frame table.
std::shared_ptr<UserTable> buildSpectralTable (const WaveSpec&);

// The spectrum of an existing wave at morph 0, 0.5 and 1, so a generator can
// design a relative of it. `sample (morph, phase)` returns the waveform.
WaveSpec analyseWave (const std::function<float (float, float)>& sample, const juce::String& name);

// Reads a Serum-style wavetable (.wav of 2048-sample frames; other frame sizes
// and single cycles are resampled). Returns null and fills `error` on failure.
std::shared_ptr<UserTable> loadUserTable (const juce::File&, juce::String& error);

// The imported user slots plus the two designed ("Custom") tables of the loaded
// patch. Published to the audio thread by atomic pointer; the
// previous table is kept alive until retireOld() says no voice can still read it.
class UserWavetables
{
public:
    static constexpr int kUserSlots = 4;                       // "User 1-4": imported files
    static constexpr int kCustomSlotA = 4, kCustomSlotB = 5, kCustomSlotC = 6;   // "Custom": the loaded patch's designed tables
    static constexpr int kSlots = 7;
    static int customSlot (int osc) noexcept                   { return kUserSlots + (osc < 0 ? 0 : osc > 2 ? 2 : osc); }

    const UserTable* active (int slot) const noexcept
    {
        return slot >= 0 && slot < kSlots ? slots[slot].load (std::memory_order_acquire) : nullptr;
    }

    void set (int slot, std::shared_ptr<UserTable> table);
    void retireOld (double olderThanSeconds);   // message thread
    juce::String name (int slot) const          { return slot >= 0 && slot < kSlots && owned[slot] ? owned[slot]->name : juce::String(); }

private:
    std::atomic<const UserTable*> slots[kSlots] {};
    std::shared_ptr<UserTable> owned[kSlots];
    std::vector<std::pair<std::shared_ptr<UserTable>, double>> retired;
};

// Index of "Custom" in waveNames(): the built-ins, then User 1-4, then Custom.
constexpr int kCustomWave = WavetableBank::kNumBuiltIn + UserWavetables::kUserSlots;

// Oscillator warps. Sync, Bend, PWM and Mirror reshape the phase before the
// table is read; Fold and Quantize reshape the sample after it. amt is 0..1
// and every mode is the identity at 0.
enum WarpMode { WarpOff = 0, WarpSync, WarpBend, WarpPwm, WarpMirror, WarpFold, WarpQuantize, kNumWarpModes };

inline float warpPhase (int mode, float p, float amt) noexcept
{
    switch (mode)
    {
        case WarpSync:   { const float q = p * (1.0f + 7.0f * amt); return q - std::floor (q); }   // the cycle restarts early: hard-sync buzz
        case WarpBend:   { const float x0 = 0.5f - 0.48f * amt;                                     // phase distortion: the pivot slides toward the start
                           return p < x0 ? 0.5f * p / x0 : 0.5f + 0.5f * (p - x0) / (1.0f - x0); }
        case WarpPwm:    return std::min (0.9995f, p / (1.0f - 0.95f * amt));                       // the wave is squeezed into the first part of the cycle
        case WarpMirror: { const float c = 1.0f - 0.5f * amt;                                    // forward to the peak, then backward to the start:
                           return p <= c ? p / c : (1.0f - p) / (1.0f - c); }                      // the peak slides from the end (identity) to the middle, no jump at the wrap (<=: at amount 0 and phase exactly 1 the other branch is 0/0)
        default:         return p;
    }
}

inline float warpSample (int mode, float s, float amt) noexcept
{
    if (mode == WarpFold)
    {
        float t = (s * (1.0f + 4.0f * amt) + 1.0f) * 0.5f;   // 0..1 inside the ceiling, beyond it folds back
        t = t - 2.0f * std::floor (t * 0.5f);
        if (t > 1.0f) t = 2.0f - t;
        return 2.0f * t - 1.0f;
    }
    if (mode == WarpQuantize)
    {
        const float levels = 2.0f + 126.0f * (1.0f - amt) * (1.0f - amt);
        return std::round (s * levels) / levels;
    }
    return s;
}

// Sync reads the table that many times faster, so it needs a higher mip level.
inline float warpRateFactor (int mode, float amt) noexcept { return mode == WarpSync ? 1.0f + 7.0f * amt : 1.0f; }

// The fold warp with first-order antiderivative anti-aliasing: the output is
// the average of the fold over the step from the previous input to this one,
// which is what a band-limited fold would have done, instead of the fold of
// one point. `prev` is the previous input, kept per oscillator copy.
inline float foldAntiderivative (float s, float g) noexcept
{
    const float t = (s * g + 1.0f) * 0.5f;
    const float tp = t - 2.0f * std::floor (t * 0.5f);           // 0..2: the fold's period in t
    const float H = tp <= 1.0f ? tp * tp - tp : 3.0f * tp - tp * tp - 2.0f;
    return 2.0f * H / g;
}
inline float foldAdaa (float s, float& prev, float amt) noexcept
{
    const float g = 1.0f + 4.0f * amt;
    const float d = s - prev;
    const float y = std::abs (d) < 1.0e-4f ? warpSample (WarpFold, 0.5f * (s + prev), amt)
                                           : (foldAntiderivative (s, g) - foldAntiderivative (prev, g)) / d;
    prev = s;
    return y;
}

} // namespace stacks
