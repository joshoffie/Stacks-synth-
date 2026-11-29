#include "Wavetable.h"

#include <juce_dsp/juce_dsp.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <cmath>
#include <memory>

namespace stacks
{

namespace
{
    constexpr double twoPi = juce::MathConstants<double>::twoPi;

    // Deterministic pseudo-random value in [0,1) for the "Grit" table.
    float hash01 (uint32_t x) noexcept
    {
        x ^= x >> 16; x *= 0x7feb352dU;
        x ^= x >> 15; x *= 0x846ca68bU;
        x ^= x >> 16;
        return (float) (x & 0xffffffU) / 16777216.0f;
    }
}

// Each wave is defined as a plain time-domain cycle; the constructor then
// band-limits it with an FFT, so these can use discontinuities freely.
double WavetableBank::sampleFn (int wave, double m, double p)
{
    switch (wave)
    {
        case 0: // Sine -> soft saturated sine
        {
            const double x = std::sin (twoPi * p);
            return (1.0 - m) * x + m * std::tanh (5.0 * x) / std::tanh (5.0);
        }
        case 1: // Triangle -> skewed towards a saw
        {
            const double s = 0.5 - 0.45 * m;
            return p < s ? -1.0 + 2.0 * p / s : 1.0 - 2.0 * (p - s) / (1.0 - s);
        }
        case 2: // Saw via phase distortion: sine at m=0, sharp saw at m=1
        {
            const double k  = 0.5 - 0.49 * m;
            const double pd = p < k ? 0.5 * p / k : 0.5 + 0.5 * (p - k) / (1.0 - k);
            return std::cos (twoPi * pd);
        }
        case 3: // Pulse, width 50% -> 5%
        {
            const double w = 0.5 - 0.45 * m;
            return p < w ? 1.0 : -1.0;
        }
        case 4: // Sync: higher-pitched sine reset every cycle
        {
            const double r = 1.0 + 7.0 * m;
            return std::sin (twoPi * p * r) * (1.0 - p);
        }
        case 5: // Organ drawbars, morph between two registrations
        {
            static const double h[6]  = { 1, 2, 3, 4, 6, 8 };
            static const double r0[6] = { 1.0, 0.0, 0.5, 0.0, 0.2, 0.0 };
            static const double r1[6] = { 0.6, 0.9, 0.3, 0.7, 0.5, 0.5 };
            double y = 0.0;
            for (int i = 0; i < 6; ++i)
                y += (r0[i] + (r1[i] - r0[i]) * m) * std::sin (twoPi * h[i] * p);
            return y;
        }
        case 6: // Formant: windowed sine burst, formant moves up with morph
        {
            const double f   = 2.0 + 14.0 * m;
            const double win = 0.5 - 0.5 * std::cos (twoPi * p);
            return std::sin (twoPi * p * f) * win;
        }
        case 7: // Glass: sparse upper partials, morph tilts towards them
        {
            static const double h[7]    = { 1, 3, 5, 7, 11, 14, 19 };
            static const double base[7] = { 1.0, 0.5, 0.35, 0.3, 0.2, 0.15, 0.1 };
            double y = 0.0;
            for (int i = 0; i < 7; ++i)
            {
                const double amp = base[i] * (i == 0 ? (1.2 - 0.6 * m) : (0.3 + 1.4 * m));
                y += amp * std::sin (twoPi * h[i] * p);
            }
            return y;
        }
        case 8: // Fold: overdriven sine folded back on itself
        {
            double x = std::sin (twoPi * p) * (1.0 + 5.0 * m);
            while (x > 1.0 || x < -1.0)
                x = x > 1.0 ? 2.0 - x : -2.0 - x;
            return x;
        }
        case 9: // Grit: random harmonic series, morph between two seeds
        default:
        {
            double y = 0.0;
            for (uint32_t h = 1; h <= 48; ++h)
            {
                const double aA = hash01 (h * 7919u + 1u),   aB = hash01 (h * 7919u + 2u);
                const double pA = hash01 (h * 104729u + 3u), pB = hash01 (h * 104729u + 4u);
                const double amp = (aA + (aB - aA) * m) / std::pow ((double) h, 0.7);
                const double ph  = pA + (pB - pA) * m;
                y += amp * std::sin (twoPi * ((double) h * p + ph));
            }
            return y;
        }
    }
}

void Tables::buildMips (const float* cycle, float* dst, bool normalise)
{
    static thread_local std::unique_ptr<juce::dsp::FFT> fft;
    if (fft == nullptr)
        fft = std::make_unique<juce::dsp::FFT> (11); // 2^11 == kSize

    std::vector<float> time (cycle, cycle + kSize);

    // Remove DC, normalise the full-bandwidth cycle to peak 1.
    double mean = 0.0;
    for (float v : time) mean += v;
    mean /= kSize;
    float peak = 1.0e-9f;
    for (auto& v : time) { v -= (float) mean; peak = std::max (peak, std::abs (v)); }
    if (normalise)
        for (auto& v : time) v /= peak;

    std::vector<float> spectrum ((size_t) kSize * 2, 0.0f), work ((size_t) kSize * 2);
    std::copy (time.begin(), time.end(), spectrum.begin());
    fft->performRealOnlyForwardTransform (spectrum.data(), true);

    for (int level = 0; level < kLevels; ++level)
    {
        const int maxHarmonic = (kSize / 2) >> level;
        work = spectrum;
        work[0] = work[1] = 0.0f; // DC
        for (int h = maxHarmonic + 1; h <= kSize / 2; ++h)
            work[(size_t) h * 2] = work[(size_t) h * 2 + 1] = 0.0f;
        fft->performRealOnlyInverseTransform (work.data());

        float* out = dst + (size_t) level * kStride;
        std::copy (work.begin(), work.begin() + kSize, out);
        out[kSize] = out[0];
    }
}

namespace
{
    // What one of a table's three built-in Life variants does to its harmonics.
    struct LifeIdea
    {
        float tilt = 0.0f;                                // nepers per octave
        float rippleDepth = 1.15f, rippleRate = 0.5f;     // a ripple along the harmonics: nepers, cycles per octave
        float rippleStart = 0.0f, slide = 0.5f;           // where it starts; how far it slides from the first frame to the last (turns)
        float even = 0.0f;                                // the even harmonics, nepers
        float scatter = 0.5f, turn = 1.3f;                // each harmonic a little up or down, and turned in phase (radians)
        float fresh = 0.12f;                              // faint new harmonics low down, so even a pure sine has a shape to drift into
        uint32_t salt = 0;
    };

    float lifeHash (uint32_t k, uint32_t salt) noexcept   // -1..1, fixed per harmonic and idea
    {
        uint32_t x = k * 2654435761u + salt * 40503u;
        x ^= x >> 15; x *= 0x2c1b3c6dU; x ^= x >> 12; x *= 0x297a2d39U; x ^= x >> 15;
        return (float) (x & 0xffffffU) / 8388608.0f - 1.0f;
    }

    LifeIdea lifeIdea (uint32_t id) noexcept
    {
        // The three every table is built with: a tilt, a ripple, how far the even harmonics move.
        static const float tilt[Tables::kLifeVariants]   = { 0.26f, -0.32f, 0.04f };
        static const float ripple[Tables::kLifeVariants] = { 0.45f, 0.7f, 1.1f };
        static const float start[Tables::kLifeVariants]  = { 0.3f, 2.1f, 4.0f };
        static const float even[Tables::kLifeVariants]   = { -0.2f, 0.8f, -1.0f };
        LifeIdea d;
        d.salt = id;
        id = juce::jmin (id, (uint32_t) Tables::kLifeVariants - 1u);
        d.tilt = tilt[id]; d.rippleRate = ripple[id]; d.rippleStart = start[id]; d.even = even[id];
        return d;
    }

    // One of the three built-in variants: the table's harmonics reshaped the way `idea` (0..2) says.
    void buildFixedVariant (const float* base, int frames, uint32_t idea, float* dst)
    {
        using T = Tables;
        static thread_local std::unique_ptr<juce::dsp::FFT> fft;
        if (fft == nullptr)
            fft = std::make_unique<juce::dsp::FFT> (11);
        std::vector<float> spectrum ((size_t) T::kSize * 2), cycle ((size_t) T::kSize);
        const auto d = lifeIdea (idea);

        for (int f = 0; f < frames; ++f)
        {
            const float* src = base + ((size_t) f * T::kLevels) * T::kStride;   // level 0: the full-band cycle
            std::fill (spectrum.begin(), spectrum.end(), 0.0f);
            double baseSq = 0.0;
            for (int i = 0; i < T::kSize; ++i) { spectrum[(size_t) i] = src[i]; baseSq += (double) src[i] * src[i]; }
            fft->performRealOnlyForwardTransform (spectrum.data(), true);
            const float fundamental = std::hypot (spectrum[2], spectrum[3]);
            double restBefore = 0.0;
            for (int k = 2; k < T::kSize / 2; ++k) restBefore += (double) spectrum[(size_t) k * 2] * spectrum[(size_t) k * 2] + (double) spectrum[(size_t) k * 2 + 1] * spectrum[(size_t) k * 2 + 1];
            const float frameTurn = d.slide * (float) f / (float) juce::jmax (1, frames - 1);   // the ripple slides a little along the table
            for (int k = 1; k < T::kSize / 2; ++k)
            {
                const float octave = std::log2 ((float) k);
                float nepers = d.tilt * octave
                             + d.rippleDepth * std::sin (juce::MathConstants<float>::twoPi * (octave * d.rippleRate + frameTurn) + d.rippleStart)   // up to 10 dB either way
                             + (k % 2 == 0 ? d.even : 0.0f)
                             + d.scatter * lifeHash ((uint32_t) k, d.salt);
                if (k == 1) nepers *= 0.25f;   // the fundamental holds the note: it barely moves
                const float gain = std::exp (nepers);
                const float theta = (k == 1 ? 0.15f : d.turn) * lifeHash ((uint32_t) k, d.salt + 17u);
                const float c = std::cos (theta) * gain, sn = std::sin (theta) * gain;
                float re = spectrum[(size_t) k * 2], im = spectrum[(size_t) k * 2 + 1];
                if (k >= 2 && k <= 8) im += fundamental * d.fresh / (float) k * (0.5f + 0.5f * lifeHash ((uint32_t) k, d.salt + 31u));
                spectrum[(size_t) k * 2]     = re * c - im * sn;
                spectrum[(size_t) k * 2 + 1] = re * sn + im * c;
            }
            spectrum[0] = spectrum[1] = 0.0f;
            // The body stays: however the harmonics were reshaped, the fundamental's share of the
            // sound ends within kBodyDb of where the table has it, so a shape never thins a bass
            // out or buries a bright table under its own fundamental.
            {
                constexpr double kBodyDb = 6.0;
                const double oneBefore = (double) fundamental * fundamental;
                const double oneAfter = (double) spectrum[2] * spectrum[2] + (double) spectrum[3] * spectrum[3];
                double restAfter = 0.0;
                for (int k = 2; k < T::kSize / 2; ++k) restAfter += (double) spectrum[(size_t) k * 2] * spectrum[(size_t) k * 2] + (double) spectrum[(size_t) k * 2 + 1] * spectrum[(size_t) k * 2 + 1];
                const double shareBefore = oneBefore / (oneBefore + restBefore + 1.0e-30), shareAfter = oneAfter / (oneAfter + restAfter + 1.0e-30);
                if (shareBefore > 1.0e-4 && oneAfter > 0.0 && restAfter > 0.0)
                {
                    const double lowest = shareBefore * std::pow (10.0, -kBodyDb / 10.0), highest = std::min (0.9999, shareBefore * std::pow (10.0, kBodyDb / 10.0));
                    const double wanted = juce::jlimit (lowest, std::max (lowest, highest), shareAfter);
                    if (wanted != shareAfter)
                    {
                        const float g = (float) std::sqrt (oneAfter * (1.0 - wanted) / (wanted * restAfter));
                        for (int k = 2; k < T::kSize / 2; ++k) { spectrum[(size_t) k * 2] *= g; spectrum[(size_t) k * 2 + 1] *= g; }
                    }
                }
            }
            fft->performRealOnlyInverseTransform (spectrum.data());
            double sq = 0.0;
            for (int i = 0; i < T::kSize; ++i) sq += (double) spectrum[(size_t) i] * spectrum[(size_t) i];
            const float match = sq > 1.0e-12 ? (float) std::sqrt (baseSq / sq) : 1.0f;   // as loud as the frame it came from
            for (int i = 0; i < T::kSize; ++i) cycle[(size_t) i] = spectrum[(size_t) i] * match;
            T::buildMips (cycle.data(), dst + ((size_t) f * T::kLevels) * T::kStride, false);
        }
    }

    //==========================================================================
    // The walk: where a table's harmonics have drifted to at one moment. Every
    // harmonic has its own slow rise and fall and its own turning phase, two
    // formants wander up and down the series and come and go, the even
    // harmonics breathe against the odd ones. Nothing in it repeats and no two
    // harmonics move together, so the wave never sweeps from one shape to
    // another: it is always a little somewhere new. Moments a keyframe apart
    // are close enough that a straight blend between them is the walk itself.
    float walkHash (uint32_t stream, uint32_t i) noexcept   // -1..1
    {
        uint32_t x = stream * 0x9e3779b1u + i * 0x85ebca6bu + 0x27d4eb2fu;
        x ^= x >> 15; x *= 0x2c1b3c6dU; x ^= x >> 12; x *= 0x297a2d39U; x ^= x >> 15;
        return (float) (x & 0xffffffU) / 8388608.0f - 1.0f;
    }

    // Smooth noise for one stream at walk time `w` (seconds): random values `period`
    // apart, joined by a curve that goes through them without pausing. About -1..1.
    float walkNoise (uint32_t stream, double w, double period) noexcept
    {
        const double x = w / period + 0.5 * (1.0 + (double) walkHash (stream, 0x5bd1e995u));   // every stream's values fall at their own moments
        const double fl = std::floor (x);
        const auto i = (uint32_t) (int64_t) fl;
        const float t = (float) (x - fl);
        const float p0 = walkHash (stream, i - 1u), p1 = walkHash (stream, i), p2 = walkHash (stream, i + 1u), p3 = walkHash (stream, i + 2u);
        return p1 + 0.5f * t * (p2 - p0 + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + t * (3.0f * (p1 - p2) + p3 - p0)));
    }

    float walk01 (uint32_t stream) noexcept   { return 0.5f * (1.0f + walkHash (stream, 0x1b873593u)); }   // a fixed 0..1 per stream

    enum WalkStream : uint32_t { wsGainSlow = 1u << 12, wsGainFast = 2u << 12, wsPhase = 3u << 12, wsFresh = 4u << 12, wsGlobal = 5u << 12 };

    // A keyframe of the walk for one table: [frame][level][kStride] into dst.
    void buildWalk (const float* base, int frames, uint32_t key, float* dst, Tables::WalkSource* kept)
    {
        using T = Tables;
        constexpr int half = T::kSize / 2;
        static thread_local std::unique_ptr<juce::dsp::FFT> fft;
        if (fft == nullptr)
            fft = std::make_unique<juce::dsp::FFT> (11);

        // The table's own harmonics, per frame: bins 0 .. half as (re, im). Kept by whoever makes many keyframes of one table.
        T::WalkSource local;
        auto& source = kept != nullptr ? *kept : local;
        const size_t perFrame = (size_t) (half + 1) * 2;
        if (source.base != base || source.frames != frames || source.spectra.size() != (size_t) frames * perFrame)
        {
            source.base = base;
            source.frames = frames;
            source.spectra.assign ((size_t) frames * perFrame, 0.0f);
            std::vector<float> spectrum ((size_t) T::kSize * 2);
            for (int f = 0; f < frames; ++f)
            {
                const float* src = base + ((size_t) f * T::kLevels) * T::kStride;
                std::fill (spectrum.begin(), spectrum.end(), 0.0f);
                std::copy (src, src + T::kSize, spectrum.begin());
                fft->performRealOnlyForwardTransform (spectrum.data(), true);
                std::copy (spectrum.begin(), spectrum.begin() + (std::ptrdiff_t) perFrame, source.spectra.begin() + (std::ptrdiff_t) ((size_t) f * perFrame));
            }
        }

        // Where every harmonic is at this moment: a gain and a turn each (the same for every frame).
        const double w = (double) key * T::walkStep (frames);
        static thread_local std::vector<float> mulRe, mulIm, fresh;
        constexpr int kFresh = 32;   // the harmonics that can appear where the table has none
        mulRe.assign ((size_t) half, 0.0f); mulIm.assign ((size_t) half, 0.0f); fresh.assign ((size_t) kFresh + 1, 0.0f);
        const float tilt = 0.12f * walkNoise (wsGlobal + 1u, w, 16.0);                         // nepers per octave: a little, a tilt reads as a filter
        const float even = 0.8f * walkNoise (wsGlobal + 2u, w, 10.0);                          // the even harmonics against the odd
        struct Formant { float at, width, height; } formants[2];
        for (uint32_t j = 0; j < 2; ++j)
        {
            const float c = juce::jlimit (0.0f, 1.0f, 0.5f + 0.5f * walkNoise (wsGlobal + 10u + j, w, j == 0 ? 13.0 : 17.0));
            formants[j].at = 0.7f + 4.6f * c * c;                                              // octaves above the fundamental: more of its time low down, where it is heard through a closed filter
            formants[j].width = 0.45f + 0.3f * juce::jlimit (0.0f, 1.0f, 0.5f + 0.5f * walkNoise (wsGlobal + 20u + j, w, j == 0 ? 20.0 : 23.0));
            formants[j].height = (j == 0 ? 1.3f : 1.1f) * walkNoise (wsGlobal + 30u + j, w, j == 0 ? 8.0 : 11.0);   // through nothing: it comes and goes, a peak or a dip
        }
        for (int k = 1; k < half; ++k)
        {
            const auto ku = (uint32_t) k;
            const float octave = std::log2 ((float) k);
            float nepers = 0.85f * walkNoise (wsGainSlow + ku, w, 7.0 + 6.0 * (double) walk01 (wsGainSlow + ku))    // a slow rise and fall of its own
                         + 0.35f * walkNoise (wsGainFast + ku, w, 1.6 + 1.6 * (double) walk01 (wsGainFast + ku))    // and a quicker flutter on top
                         + tilt * octave
                         + (k % 2 == 0 ? even : 0.0f);
            for (const auto& fm : formants)
            {
                const float x = (octave - fm.at) / fm.width;
                nepers += fm.height * std::exp (-0.5f * x * x);
            }
            nepers = 1.6f * std::tanh (nepers / 1.6f);     // never past 14 dB either way
            if (k == 1) nepers *= 0.25f;                   // the fundamental holds the note: it barely moves
            const float gain = std::exp (nepers);
            const float theta = (k == 1 ? 0.15f : 1.0f) * walkNoise (wsPhase + ku, w, 5.0 + 6.0 * (double) walk01 (wsPhase + ku));
            mulRe[(size_t) k] = std::cos (theta) * gain;
            mulIm[(size_t) k] = std::sin (theta) * gain;
            // New harmonics that come and go, each when it likes: a table with little above its fundamental (a sine,
            // a soft saw) has nothing there to reshape, so its drift is these. Up to about -12 dB for the second,
            // falling away above; on a table that is rich already they are one more small push.
            if (k >= 2 && k <= kFresh)
                fresh[(size_t) k] = 0.6f * std::pow ((float) k, -1.2f) * juce::jmax (0.0f, 0.25f + 0.75f * walkNoise (wsFresh + ku, w, 5.0 + 4.0 * (double) walk01 (wsFresh + ku)));
        }

        // How loud a set of harmonics is where it counts: the low ones in full, the high ones less
        // (they are what a filter takes and what the ear weighs least), so the level a sound is
        // heard at stays put while its harmonics trade places.
        static thread_local std::vector<float> weight;
        if (weight.size() != (size_t) half)
        {
            weight.assign ((size_t) half, 0.0f);
            for (int k = 1; k < half; ++k) weight[(size_t) k] = 1.0f / (1.0f + ((float) k / 6.0f) * ((float) k / 6.0f));
        }

        std::vector<float> shaped (perFrame), work ((size_t) T::kSize * 2);
        for (int f = 0; f < frames; ++f)
        {
            const float* src = source.spectra.data() + (size_t) f * perFrame;
            const float fundamental = std::hypot (src[2], src[3]);
            double heardBefore = 0.0, allBefore = 0.0, heardAfter = 0.0, allAfter = 0.0;
            double size = 0.0;
            for (int k = 1; k < half; ++k) size += (double) src[(size_t) k * 2] * src[(size_t) k * 2] + (double) src[(size_t) k * 2 + 1] * src[(size_t) k * 2 + 1];
            const float whole = (float) std::sqrt (size);   // how big the frame is: what a new harmonic is measured against
            shaped[0] = shaped[1] = 0.0f;
            shaped[(size_t) half * 2] = shaped[(size_t) half * 2 + 1] = 0.0f;
            for (int k = 1; k < half; ++k)
            {
                const float re = src[(size_t) k * 2];
                float im = src[(size_t) k * 2 + 1];
                const double before = (double) re * re + (double) im * im;
                heardBefore += before * weight[(size_t) k]; allBefore += before;
                if (k >= 2 && k <= kFresh) im += whole * fresh[(size_t) k];
                shaped[(size_t) k * 2]     = re * mulRe[(size_t) k] - im * mulIm[(size_t) k];
                shaped[(size_t) k * 2 + 1] = re * mulIm[(size_t) k] + im * mulRe[(size_t) k];
            }
            // The body stays: the fundamental's share of the sound ends within kBodyDb of where the table has it.
            {
                constexpr double kBodyDb = 4.0;
                const double oneBefore = (double) fundamental * fundamental, restBefore = allBefore - oneBefore;
                const double oneAfter = (double) shaped[2] * shaped[2] + (double) shaped[3] * shaped[3];
                double restAfter = 0.0;
                for (int k = 2; k < half; ++k) restAfter += (double) shaped[(size_t) k * 2] * shaped[(size_t) k * 2] + (double) shaped[(size_t) k * 2 + 1] * shaped[(size_t) k * 2 + 1];
                const double shareBefore = oneBefore / (oneBefore + restBefore + 1.0e-30), shareAfter = oneAfter / (oneAfter + restAfter + 1.0e-30);
                if (shareBefore > 1.0e-4 && oneAfter > 0.0 && restAfter > 0.0)
                {
                    const double lowest = shareBefore * std::pow (10.0, -kBodyDb / 10.0), highest = std::min (0.9999, shareBefore * std::pow (10.0, kBodyDb / 10.0));
                    const double wanted = juce::jlimit (lowest, std::max (lowest, highest), shareAfter);
                    if (wanted != shareAfter)
                    {
                        const float g = (float) std::sqrt (oneAfter * (1.0 - wanted) / (wanted * restAfter));
                        for (int k = 2; k < half; ++k) { shaped[(size_t) k * 2] *= g; shaped[(size_t) k * 2 + 1] *= g; }
                    }
                }
            }
            for (int k = 1; k < half; ++k)
            {
                const double after = (double) shaped[(size_t) k * 2] * shaped[(size_t) k * 2] + (double) shaped[(size_t) k * 2 + 1] * shaped[(size_t) k * 2 + 1];
                heardAfter += after * weight[(size_t) k]; allAfter += after;
            }
            // As loud as the frame it came from where it is heard, and never more than 3 dB away from it over the whole band.
            double match = heardAfter > 1.0e-18 ? std::sqrt (heardBefore / heardAfter) : 1.0;
            if (allAfter > 1.0e-18 && allBefore > 1.0e-18)
            {
                const double band = match * std::sqrt (allAfter / allBefore);
                match *= juce::jlimit (0.708, 1.413, band) / band;
            }
            for (auto& v : shaped) v *= (float) match;

            // Band-limited copies, straight from the harmonics.
            float* out = dst + ((size_t) f * T::kLevels) * T::kStride;
            for (int level = 0; level < T::kLevels; ++level)
            {
                const int maxHarmonic = juce::jmin (half - 1, half >> level);
                std::fill (work.begin(), work.end(), 0.0f);
                std::copy (shaped.begin(), shaped.begin() + (std::ptrdiff_t) ((size_t) (maxHarmonic + 1) * 2), work.begin());
                fft->performRealOnlyInverseTransform (work.data());
                float* o = out + (size_t) level * T::kStride;
                std::copy (work.begin(), work.begin() + T::kSize, o);
                o[T::kSize] = o[0];
            }
        }
    }
}

double Tables::walkStep (int frames) noexcept
{
    return frames <= 16 ? 1.0 / 6.0 : frames <= 32 ? 0.25 : 0.4;   // a big table takes longer to make: fewer, wider steps
}

void Tables::buildVariant (const float* base, int frames, uint32_t idea, float* dst, WalkSource* kept)
{
    if (idea < (uint32_t) kLifeVariants)
        buildFixedVariant (base, frames, idea, dst);
    else
        buildWalk (base, frames, idea, dst, kept);
}

void Tables::buildLife (const float* base, int frames, std::vector<float>& life)
{
    const size_t span = (size_t) frames * kLevels * kStride;
    life.assign ((size_t) kLifeVariants * span, 0.0f);
    for (int v = 0; v < kLifeVariants; ++v)
        buildVariant (base, frames, (uint32_t) v, life.data() + (size_t) v * span);
}

WavetableBank::WavetableBank()
{
    data.assign ((size_t) kNumBuiltIn * kFrames * kLevels * kStride, 0.0f);
    std::vector<float> cycle ((size_t) kSize);

    for (int wave = 0; wave < kNumBuiltIn; ++wave)
    {
        for (int frame = 0; frame < kFrames; ++frame)
        {
            const double morph = (double) frame / (double) (kFrames - 1);
            for (int i = 0; i < kSize; ++i)
                cycle[(size_t) i] = (float) sampleFn (wave, morph, (double) i / kSize);
            Tables::buildMips (cycle.data(), data.data() + ((size_t) wave * kFrames + (size_t) frame) * kLevels * kStride);
        }
    }

    // Life's variants of every built-in table.
    const size_t span = (size_t) kFrames * kLevels * kStride;
    life.assign ((size_t) kNumBuiltIn * Tables::kLifeVariants * span, 0.0f);
    std::vector<float> one;
    for (int wave = 0; wave < kNumBuiltIn; ++wave)
    {
        Tables::buildLife (data.data() + (size_t) wave * span, kFrames, one);
        std::copy (one.begin(), one.end(), life.begin() + (std::ptrdiff_t) ((size_t) wave * Tables::kLifeVariants * span));
    }
    for (int wave = 0; wave < kNumBuiltIn; ++wave)
        refs[wave] = { data.data() + (size_t) wave * span, life.data() + (size_t) wave * Tables::kLifeVariants * span, kFrames, TableRef::nextSerial() };
}

//==============================================================================
std::shared_ptr<UserTable> loadUserTable (const juce::File& file, juce::String& error)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "not an audio file I can read";
        return nullptr;
    }

    const auto length = (int) juce::jmin<juce::int64> (reader->lengthInSamples, 2048LL * 512LL);
    if (length < 64)
    {
        error = "file is too short";
        return nullptr;
    }

    juce::AudioBuffer<float> buffer ((int) reader->numChannels, length);
    reader->read (&buffer, 0, length, 0, true, true);

    // Mono sum
    std::vector<float> mono ((size_t) length, 0.0f);
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < length; ++i)
            mono[(size_t) i] += buffer.getReadPointer (ch)[i] / (float) buffer.getNumChannels();

    // Frame size: Serum tables are 2048 per frame; anything else is treated as
    // frames of its own length (or a single cycle) and resampled to 2048.
    int frameSize = Tables::kSize;
    if (length < Tables::kSize)                 frameSize = length;
    else if (length % Tables::kSize != 0 && length % 1024 == 0) frameSize = 1024;
    else if (length % Tables::kSize != 0 && length % 512 == 0)  frameSize = 512;

    const int available = juce::jmax (1, length / frameSize);
    const int frames = juce::jmin (64, available);

    auto table = std::make_shared<UserTable>();
    table->name = file.getFileName();
    table->frames = frames;
    table->data.assign ((size_t) frames * Tables::kLevels * Tables::kStride, 0.0f);

    std::vector<float> cycle ((size_t) Tables::kSize);
    for (int f = 0; f < frames; ++f)
    {
        // evenly spaced pick when the file has more frames than we keep
        const int src = frames == available ? f : (int) ((juce::int64) f * (available - 1) / juce::jmax (1, frames - 1));
        const float* in = mono.data() + (size_t) src * frameSize;
        for (int i = 0; i < Tables::kSize; ++i)
        {
            const float pos = (float) i * (float) frameSize / (float) Tables::kSize;
            const int i0 = (int) pos;
            const int i1 = (i0 + 1) % frameSize;
            const float t = pos - (float) i0;
            cycle[(size_t) i] = in[i0] + t * (in[i1] - in[i0]);
        }
        Tables::buildMips (cycle.data(), table->data.data() + (size_t) f * Tables::kLevels * Tables::kStride);
    }
    table->buildLife();
    return table;
}

void UserWavetables::set (int slot, std::shared_ptr<UserTable> table)
{
    if (slot < 0 || slot >= kSlots)
        return;
    if (owned[slot] != nullptr)
        retired.emplace_back (owned[slot], juce::Time::getMillisecondCounterHiRes());
    owned[slot] = std::move (table);
    slots[slot].store (owned[slot].get(), std::memory_order_release);
}

//==============================================================================
bool WaveSpec::operator== (const WaveSpec& o) const noexcept
{
    if (name != o.name || std::abs (tail - o.tail) > 1.0e-3f || std::abs (scatter - o.scatter) > 1.0e-3f || frames.size() != o.frames.size())
        return false;
    for (size_t f = 0; f < frames.size(); ++f)
    {
        if (frames[f].size() != o.frames[f].size())
            return false;
        for (size_t k = 0; k < frames[f].size(); ++k)
            if (std::abs (frames[f][k] - o.frames[f][k]) > 1.0e-3f)
                return false;
    }
    return true;
}

float WaveSpec::digitToAmplitude (int digit) noexcept
{
    digit = juce::jlimit (0, 9, digit);
    return digit == 0 ? 0.0f : std::pow (10.0f, -(float) (9 - digit) * 4.0f / 20.0f); // 4 dB per step
}

int WaveSpec::amplitudeToDigit (float amplitude) noexcept
{
    if (amplitude < 0.02f)
        return 0;
    return juce::jlimit (1, 9, 9 + juce::roundToInt (20.0f * std::log10 (juce::jmin (1.0f, amplitude)) / 4.0f));
}

juce::var WaveSpec::toVar (bool asDigits) const
{
    auto* obj = new juce::DynamicObject();
    obj->setProperty ("name", name);
    obj->setProperty ("tail", asDigits ? juce::var (juce::roundToInt (tail * 9.0f)) : juce::var (std::round (tail * 1000.0f) / 1000.0f));
    if (scatter > 0.001f)
        obj->setProperty ("scatter", asDigits ? juce::var (juce::roundToInt (scatter * 9.0f)) : juce::var (std::round (scatter * 1000.0f) / 1000.0f));
    juce::Array<juce::var> frameArray;
    for (const auto& frame : frames)
    {
        juce::Array<juce::var> amps;
        for (float a : frame)
            amps.add (asDigits ? juce::var (amplitudeToDigit (a)) : juce::var (std::round (a * 1000.0f) / 1000.0f));
        frameArray.add (juce::var (amps));
    }
    obj->setProperty (asDigits ? "spectra" : "frames", juce::var (frameArray));
    return juce::var (obj);
}

std::optional<WaveSpec> WaveSpec::fromVar (const juce::var& v)
{
    auto* obj = v.getDynamicObject();
    if (obj == nullptr)
        return std::nullopt;

    const bool digits = obj->hasProperty ("spectra");
    const auto* frameArray = obj->getProperty (digits ? "spectra" : "frames").getArray();
    if (frameArray == nullptr)
        return std::nullopt;

    WaveSpec s;
    s.name = obj->getProperty ("name").toString().trim().substring (0, 24);
    const auto tailVar = obj->getProperty ("tail");
    s.tail = juce::jlimit (0.0f, 1.0f, digits ? (float) (int) tailVar / 9.0f : (float) (double) tailVar);
    if (obj->hasProperty ("scatter"))
    {
        const auto sc = obj->getProperty ("scatter");
        s.scatter = juce::jlimit (0.0f, 1.0f, digits ? (float) (int) sc / 9.0f : (float) (double) sc);
    }

    float peak = 0.0f;
    for (const auto& frameVar : *frameArray)
    {
        auto* amps = frameVar.getArray();
        if (amps == nullptr)
            continue;
        std::vector<float> frame ((size_t) kHarmonics, 0.0f);
        for (int k = 0; k < kHarmonics && k < amps->size(); ++k)
        {
            const auto& a = (*amps)[k];
            frame[(size_t) k] = digits ? digitToAmplitude ((int) a) : juce::jlimit (0.0f, 1.0f, (float) (double) a);
            peak = std::max (peak, frame[(size_t) k]);
        }
        s.frames.push_back (std::move (frame));
        if ((int) s.frames.size() >= kMaxFrames)
            break;
    }
    if (s.frames.empty() || peak < 0.002f)  // nothing there, or silence
        return std::nullopt;
    return s;
}

juce::String WaveSpec::toJson (bool asDigits) const
{
    return juce::JSON::toString (toVar (asDigits), true);
}

std::optional<WaveSpec> WaveSpec::fromJson (const juce::String& text)
{
    if (text.trim().isEmpty())
        return std::nullopt;
    return fromVar (juce::JSON::parse (text));
}

namespace
{
    // The level the tail continues from: the loudest of the last four listed harmonics.
    float tailAnchor (const std::vector<float>& frame)
    {
        float top = 0.0f;
        for (size_t k = frame.size() >= 4 ? frame.size() - 4 : 0; k < frame.size(); ++k)
            top = std::max (top, frame[k]);
        return top;
    }
}

std::shared_ptr<UserTable> buildSpectralTable (const WaveSpec& spec)
{
    if (spec.isEmpty())
        return nullptr;

    constexpr int kOutFrames = 16;
    auto table = std::make_shared<UserTable>();
    table->name = spec.name.isNotEmpty() ? spec.name : juce::String ("Designed");
    table->frames = kOutFrames;
    table->data.assign ((size_t) kOutFrames * Tables::kLevels * Tables::kStride, 0.0f);

    juce::dsp::FFT fft (11);
    std::vector<float> spectrum ((size_t) Tables::kSize * 2), cycle ((size_t) Tables::kSize);
    const int last = (int) spec.frames.size() - 1;

    for (int f = 0; f < kOutFrames; ++f)
    {
        const float pos = last > 0 ? (float) f / (float) (kOutFrames - 1) * (float) last : 0.0f;
        const int i0 = juce::jlimit (0, last, (int) pos), i1 = juce::jmin (last, i0 + 1);
        const float t = pos - (float) i0;
        const auto& fa = spec.frames[(size_t) i0];
        const auto& fb = spec.frames[(size_t) i1];

        // Harmonic k is a sine with alternating sign, like a saw's series, so
        // 1/k levels really make a saw and odd-only levels really make a square.
        // Scatter turns each one by its own fixed angle: the same spectrum, a
        // rounder wave with a lower peak.
        std::fill (spectrum.begin(), spectrum.end(), 0.0f);
        auto setHarmonic = [&] (int k, float a)
        {
            const float sign = k % 2 == 1 ? -1.0f : 1.0f;
            const float theta = WaveSpec::harmonicPhase (k, spec.scatter);
            spectrum[(size_t) k * 2]     = -sign * a * std::sin (theta);
            spectrum[(size_t) k * 2 + 1] =  sign * a * std::cos (theta);
        };
        for (int k = 1; k <= WaveSpec::kHarmonics; ++k)
            setHarmonic (k, fa[(size_t) (k - 1)] + (fb[(size_t) (k - 1)] - fa[(size_t) (k - 1)]) * t);

        const float anchor = tailAnchor (fa) + (tailAnchor (fb) - tailAnchor (fa)) * t;
        if (spec.tail > 0.001f && anchor > 0.0f)
            for (int k = WaveSpec::kHarmonics + 1; k < Tables::kSize / 2; ++k)
                setHarmonic (k, anchor * spec.tail * (float) WaveSpec::kHarmonics / (float) k);

        fft.performRealOnlyInverseTransform (spectrum.data());
        std::copy (spectrum.begin(), spectrum.begin() + Tables::kSize, cycle.begin());
        Tables::buildMips (cycle.data(), table->data.data() + (size_t) f * Tables::kLevels * Tables::kStride);
    }
    table->buildLife();
    return table;
}

WaveSpec analyseWave (const std::function<float (float, float)>& sample, const juce::String& name)
{
    WaveSpec spec;
    spec.name = name;

    juce::dsp::FFT fft (11);
    std::vector<float> buf ((size_t) Tables::kSize * 2);
    float tailSum = 0.0f;
    int tailCount = 0;

    for (float morph : { 0.0f, 0.5f, 1.0f })
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < Tables::kSize; ++i)
            buf[(size_t) i] = sample (morph, (float) i / (float) Tables::kSize);
        fft.performRealOnlyForwardTransform (buf.data(), true);
        auto magnitude = [&] (int k) { return std::hypot (buf[(size_t) k * 2], buf[(size_t) k * 2 + 1]); };

        std::vector<float> frame ((size_t) WaveSpec::kHarmonics);
        float peak = 1.0e-9f;
        for (int k = 1; k <= WaveSpec::kHarmonics; ++k)
        {
            frame[(size_t) (k - 1)] = magnitude (k);
            peak = std::max (peak, frame[(size_t) (k - 1)]);
        }
        for (auto& a : frame)
            a = std::round (a / peak * 100.0f) / 100.0f;

        const float anchor = tailAnchor (frame);
        if (anchor > 0.02f)
            for (int k = WaveSpec::kHarmonics + 1; k <= 64; ++k)
            {
                tailSum += (magnitude (k) / peak) / (anchor * (float) WaveSpec::kHarmonics / (float) k);
                ++tailCount;
            }
        spec.frames.push_back (std::move (frame));
    }
    spec.tail = tailCount > 0 ? juce::jlimit (0.0f, 1.0f, std::round (tailSum / (float) tailCount * 10.0f) / 10.0f) : 0.0f;
    return spec;
}

void UserWavetables::retireOld (double olderThanSeconds)
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    retired.erase (std::remove_if (retired.begin(), retired.end(),
                                   [&] (const auto& r) { return now - r.second > olderThanSeconds * 1000.0; }),
                   retired.end());
}

} // namespace stacks
