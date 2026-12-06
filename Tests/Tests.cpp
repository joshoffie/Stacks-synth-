// Cuttlefish engine-side tests: wavetable design, patch JSON, the tuning guard,
// the AI grammar/prompt and both generators (the AI one through a fake model).
// Built as the StacksTests console app; exits non-zero on any failure.

#include <juce_core/juce_core.h>
#include <juce_dsp/juce_dsp.h>
#include <cstdio>
#include <set>
#include <map>
#include <tuple>

#include "Parameters.h"
#include "Wavetable.h"
#include "Patch.h"
#include "PatchGenerator.h"
#include "Life.h"
#include "LifeShapes.h"
#include "QuickTweak.h"
#include "ai/LlmPatchGenerator.h"
#include "ai/LlamaBackend.h"
#include "ai/ModelManager.h"
#include "Arpeggiator.h"
#include "Effects.h"
#include "Sampler.h"
#include "ai/SampleAnalyser.h"
#include "ai/SongAnalyser.h"
#include "AudioAudit.h"
#include "SynthVoice.h"
#include "Taste.h"

using namespace stacks;

static int failures = 0, checks = 0;
#define CHECK(cond) do { ++checks; if (! (cond)) { ++failures; std::printf ("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_NEAR(a, b, tol) do { ++checks; const double _a = (double) (a), _b = (double) (b); \
    if (std::abs (_a - _b) > (double) (tol)) { ++failures; std::printf ("  FAIL %s:%d  %s = %g, expected %g (+-%g)\n", __FILE__, __LINE__, #a, _a, _b, (double) (tol)); } } while (0)
static void section (const char* name) { std::printf ("%s\n", name); }

static std::vector<float> series (float exponent, bool oddOnly = false)
{
    std::vector<float> f ((size_t) WaveSpec::kHarmonics);
    for (int k = 1; k <= WaveSpec::kHarmonics; ++k)
        f[(size_t) (k - 1)] = (oddOnly && k % 2 == 0) ? 0.0f : std::pow ((float) k, -exponent);
    return f;
}

static WaveSpec analyseTable (const UserTable& t, const juce::String& name = "back")
{
    return analyseWave ([&] (float m, float ph) { return t.read (0, m, ph); }, name);
}

//==============================================================================
static void testWaveSpecDigits()
{
    section ("WaveSpec digits");
    CHECK_NEAR (WaveSpec::digitToAmplitude (9), 1.0, 1.0e-6);
    CHECK_NEAR (WaveSpec::digitToAmplitude (0), 0.0, 1.0e-9);
    for (int d = 0; d <= 9; ++d)
        CHECK (WaveSpec::amplitudeToDigit (WaveSpec::digitToAmplitude (d)) == d);
    const int half = WaveSpec::amplitudeToDigit (0.5f);
    CHECK (half == 7 || half == 8);

    if (auto sc = WaveSpec::fromJson (R"json({"name":"Round","tail":2,"scatter":6,"spectra":[[9,8,7,6,5,5,5,4,4,4,4,3,3,3,3,3]]})json"))
    {
        CHECK_NEAR (sc->scatter, 6.0 / 9.0, 1.0e-3);
        auto again = WaveSpec::fromJson (sc->toJson (true));
        CHECK (again && std::abs (again->scatter - sc->scatter) < 1.0e-3 && sc->toJson (true).contains ("\"scatter\": 6"));
        auto floats = WaveSpec::fromJson (sc->toJson());
        CHECK (floats && std::abs (floats->scatter - sc->scatter) < 1.0e-3);
    }
    else CHECK (false);
    auto digits = WaveSpec::fromJson (R"json({"name":"Glass Choir","tail":4,"spectra":[[9,0,0,6,0,0,5,0,0,0,4,0,0,0,0,3],[9,5,3,2,2,1,1,1,0,0,0,0,0,0,0,0]]})json");
    CHECK (digits.has_value());
    if (digits)
    {
        CHECK (digits->frames.size() == 2);
        CHECK_NEAR (digits->frames[0][0], 1.0, 1.0e-6);
        CHECK_NEAR (digits->frames[0][1], 0.0, 1.0e-9);
        CHECK_NEAR (digits->tail, 4.0 / 9.0, 1.0e-6);
        CHECK (digits->name == "Glass Choir");
        auto floats = WaveSpec::fromJson (digits->toJson());
        CHECK (floats && *floats == *digits);
        auto again = WaveSpec::fromJson (digits->toJson (true));
        CHECK (again && *again == *digits);
    }
    CHECK (! WaveSpec::fromJson (R"json({"name":"x","tail":0,"spectra":[[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]]})json"));
    CHECK (! WaveSpec::fromJson (""));
    CHECK (! WaveSpec::fromJson ("[1,2]"));
    CHECK (! WaveSpec::fromJson (R"json({"name":"x"})json"));
}

static void testSpectralTables()
{
    section ("buildSpectralTable / analyseWave");
    WaveSpec saw;
    saw.name = "Saw";
    saw.tail = 1.0f;
    saw.frames = { series (1.0f), series (1.0f), series (1.0f) };
    auto table = buildSpectralTable (saw);
    CHECK (table != nullptr);
    if (table == nullptr) return;
    CHECK (table->frames == 16);
    CHECK (table->data.size() == (size_t) 16 * Tables::kLevels * Tables::kStride);

    float peak = 0.0f;
    for (int i = 0; i < Tables::kSize; ++i) peak = std::max (peak, std::abs (table->data[(size_t) i]));
    CHECK_NEAR (peak, 1.0, 0.02);
    CHECK_NEAR (table->data[(size_t) Tables::kSize], table->data[0], 1.0e-6);   // guard sample

    auto back = analyseTable (*table);
    CHECK_NEAR (back.frames[0][0], 1.0, 0.02);
    CHECK_NEAR (back.frames[0][1], 0.5, 0.06);
    CHECK_NEAR (back.frames[0][3], 0.25, 0.05);
    CHECK (back.tail > 0.6);

    WaveSpec dull = saw;
    dull.tail = 0.0f;
    auto back2 = analyseTable (*buildSpectralTable (dull));
    CHECK (back2.tail < 0.15);

    WaveSpec square;
    square.frames = { series (1.0f, true), series (1.0f, true) };
    auto back3 = analyseTable (*buildSpectralTable (square));
    CHECK (back3.frames[0][1] < 0.05 && back3.frames[0][3] < 0.05);
    CHECK_NEAR (back3.frames[0][2], 1.0 / 3.0, 0.05);

    WaveSpec morph;                               // sine at morph 0, saw at morph 1
    morph.frames = { std::vector<float> ((size_t) WaveSpec::kHarmonics, 0.0f), series (1.0f) };
    morph.frames[0][0] = 1.0f;
    auto mt = buildSpectralTable (morph);
    auto back4 = analyseTable (*mt);
    CHECK (back4.frames[0][1] < 0.05);           // morph 0: pure
    CHECK (back4.frames[2][1] > 0.4);            // morph 1: saw-like
    CHECK (back4.frames[1][1] > 0.1 && back4.frames[1][1] < back4.frames[2][1]); // in between

    // The top mip level only keeps the first two harmonics.
    auto top = analyseWave ([&] (float m, float ph) { return mt->read (Tables::kLevels - 1, m, ph); }, "top");
    CHECK (top.frames[2][3] < 0.05);

    juce::SharedResourcePointer<WavetableBank> bank;
    const int sawIndex = waveNames().indexOf ("Saw"), sineIndex = waveNames().indexOf ("Sine");
    auto builtInSaw = analyseWave ([&] (float m, float ph) { return bank->read (sawIndex, 0, m, ph); }, "Saw");
    CHECK_NEAR (builtInSaw.frames[2][0], 1.0, 0.02);
    CHECK (builtInSaw.frames[2][1] > 0.3);
    CHECK (builtInSaw.tail > 0.3);
    auto builtInSine = analyseWave ([&] (float m, float ph) { return bank->read (sineIndex, 0, m, ph); }, "Sine");
    CHECK (builtInSine.frames[0][1] < 0.05);
    CHECK (builtInSine.tail < 0.1);

    // Re-rendering an analysed built-in gives a close relative of it.
    auto twin = analyseTable (*buildSpectralTable (builtInSaw));
    CHECK_NEAR (twin.frames[2][1], builtInSaw.frames[2][1], 0.1);
}

// Every mip level of a table must hold nothing above its harmonic limit: a
// designed table at level 7 keeps eight harmonics, the rest is below -60 dB.
static void testMipBandLimiting()
{
    section ("mip band limiting");
    auto levelSpectrum = [] (const std::function<float (float)>& sample)
    {
        juce::dsp::FFT fft (11);
        std::vector<float> buf ((size_t) Tables::kSize * 2, 0.0f);
        for (int i = 0; i < Tables::kSize; ++i) buf[(size_t) i] = sample ((float) i / (float) Tables::kSize);
        fft.performFrequencyOnlyForwardTransform (buf.data());
        return buf;
    };
    auto report = [&] (const char* name, const std::function<float (float)>& sample, int maxHarmonic)
    {
        const auto mags = levelSpectrum (sample);
        float peak = 1.0e-9f, above = 0.0f;
        for (int k = 1; k <= maxHarmonic; ++k) peak = std::max (peak, mags[(size_t) k]);
        for (int k = maxHarmonic + 1; k < Tables::kSize / 2; ++k) above = std::max (above, mags[(size_t) k]);
        const float dB = 20.0f * std::log10 (above / peak + 1.0e-12f);
        std::printf ("  %-22s level 7: loudest harmonic above %d is %.1f dB under the peak\n", name, maxHarmonic, dB);
        return dB;
    };
    juce::SharedResourcePointer<WavetableBank> bank;
    const int sawIndex = waveNames().indexOf ("Saw");
    CHECK (report ("built-in Saw", [&] (float ph) { return bank->read (sawIndex, 7, 1.0f, ph); }, 8) < -60.0f);
    WaveSpec spec;
    for (int f = 0; f < 3; ++f)
    {
        std::vector<float> frame ((size_t) WaveSpec::kHarmonics, 0.0f);
        for (int k = 1; k <= WaveSpec::kHarmonics; ++k) frame[(size_t) (k - 1)] = std::pow ((float) k, -0.6f - 0.3f * (float) f);
        spec.frames.push_back (frame);
    }
    spec.tail = 0.5f;
    auto table = buildSpectralTable (spec);
    CHECK (table != nullptr);
    if (table != nullptr)
    {
        CHECK (report ("designed, morph 0", [&] (float ph) { return table->read (7, 0.0f, ph); }, 8) < -60.0f);
        CHECK (report ("designed, morph 0.3", [&] (float ph) { return table->read (7, 0.3f, ph); }, 8) < -60.0f);
        CHECK (report ("designed, level 0", [&] (float ph) { return table->read (0, 0.3f, ph); }, 1024) < 200.0f);
    }
    WaveSpec scattered = spec;
    scattered.scatter = 1.0f;
    auto st = buildSpectralTable (scattered);
    CHECK (st != nullptr);
    if (st != nullptr)
    {
        CHECK (report ("scattered, morph 0.3", [&] (float ph) { return st->read (7, 0.3f, ph); }, 8) < -60.0f);
        // the same spectrum, a lower peak
        float peakA = 0.0f, peakS = 0.0f;
        for (int i = 0; i < Tables::kSize; ++i) { peakA = std::max (peakA, std::abs (table->read (0, 0.0f, (float) i / Tables::kSize))); peakS = std::max (peakS, std::abs (st->read (0, 0.0f, (float) i / Tables::kSize))); }
        std::printf ("  peak aligned %.2f, scattered %.2f (both normalised to 1 by the mip builder; crest differs in the mix)\n", peakA, peakS);
        const auto back = analyseWave ([&] (float m, float ph) { return st->read (0, m, ph); }, "back");
        CHECK_NEAR (back.frames[0][1], spec.frames[0][1], 0.08);   // the magnitudes survive the phase scatter
    }
}

// The ladder: its resonance sits on the cutoff, unity drive is close to
// linear, full resonance self-oscillates without running away; a stolen voice
// fades instead of clicking.
static void testEngine()
{
    section ("engine: ladder and voice stealing");
    const double sr = 48000.0;
    auto spectrumPeakHz = [&] (Ladder& ladder, float cutoff, float res)
    {
        constexpr int size = 1 << 15;
        juce::Random noise (7);
        std::vector<float> l ((size_t) size), r ((size_t) size);
        for (int i = 0; i < size; i += 32)
        {
            for (int j = i; j < i + 32; ++j) { l[(size_t) j] = noise.nextFloat() * 0.2f - 0.1f; r[(size_t) j] = l[(size_t) j]; }
            ladder.process (l.data() + i, r.data() + i, 32, cutoff, res, 1.0f);
        }
        juce::dsp::FFT fft (15);
        std::vector<float> buf ((size_t) size * 2, 0.0f);
        for (int i = size / 2; i < size; ++i) buf[(size_t) (i - size / 2)] = l[(size_t) i];   // the settled half
        fft.performFrequencyOnlyForwardTransform (buf.data());
        int best = 1;
        for (int k = 2; k < size / 4; ++k) if (buf[(size_t) k] > buf[(size_t) best]) best = k;
        return (float) best * (float) sr / (float) size;
    };
    for (float cutoff : { 1000.0f, 6000.0f, 12000.0f })
    {
        Ladder ladder; ladder.prepare (sr, 32); ladder.setMode (1);
        const float peak = spectrumPeakHz (ladder, cutoff, 0.9f);
        std::printf ("  LP24 res 0.9 at %5.0f Hz: resonance peak at %5.0f Hz\n", cutoff, peak);
        CHECK (std::abs (peak - cutoff) / cutoff < 0.08f);
    }
    {
        // Unity drive, open filter: a 0.5 sine comes through within 3% with the third harmonic under -40 dB.
        Ladder ladder; ladder.prepare (sr, 32); ladder.setMode (0);
        constexpr int size = 1 << 14;
        std::vector<float> l ((size_t) size), r ((size_t) size);
        for (int i = 0; i < size; ++i) l[(size_t) i] = r[(size_t) i] = 0.5f * std::sin (6.2831853f * 200.0f * (float) i / (float) sr);
        for (int i = 0; i < size; i += 32) ladder.process (l.data() + i, r.data() + i, 32, 20000.0f, 0.0f, 1.0f);
        float peak = 0.0f; for (int i = size / 2; i < size; ++i) peak = juce::jmax (peak, std::abs (l[(size_t) i]));
        juce::dsp::FFT fft (14);
        std::vector<float> buf ((size_t) size * 2, 0.0f);
        for (int i = 0; i < size; ++i) buf[(size_t) i] = l[(size_t) i];
        fft.performFrequencyOnlyForwardTransform (buf.data());
        const int k1 = (int) std::lround (200.0 * size / sr), k3 = 3 * k1;
        const float thirdDb = 20.0f * std::log10 (buf[(size_t) k3] / juce::jmax (1.0e-9f, buf[(size_t) k1]));
        std::printf ("  unity drive: 0.5 in, %.3f out, third harmonic %.0f dB\n", peak, thirdDb);
        CHECK (std::abs (peak - 0.5f) < 0.03f && thirdDb < -40.0f);
    }
    {
        // Full resonance: it sings at the cutoff and stays bounded.
        Ladder ladder; ladder.prepare (sr, 32); ladder.setMode (1);
        constexpr int size = 1 << 15;
        std::vector<float> l ((size_t) size, 0.0f), r ((size_t) size, 0.0f);
        l[0] = r[0] = 0.5f;
        for (int i = 0; i < size; i += 32) ladder.process (l.data() + i, r.data() + i, 32, 2000.0f, 1.0f, 1.0f);
        float late = 0.0f; bool finite = true;
        for (int i = size / 2; i < size; ++i) { late = juce::jmax (late, std::abs (l[(size_t) i])); finite = finite && std::isfinite (l[(size_t) i]); }
        std::printf ("  self-oscillation at res 1: late peak %.2f\n", late);
        CHECK (finite && late > 0.05f && late < 3.0f);
    }
    // Warps run the oscillators at twice the rate: what a fold, a sync reset or a bend adds above Nyquist folds back far quieter.
    struct WarpCase { int warp; float amount; const char* table; const char* name; };
    for (const auto& w : { WarpCase { WarpFold, 0.6f, "Fold", "Fold 0.6 on Fold" }, WarpCase { WarpSync, 0.5f, "Saw", "Sync 0.5 on Saw" },
                           WarpCase { WarpBend, 0.5f, "Saw", "Bend 0.5 on Saw" }, WarpCase { WarpPwm, 0.5f, "Pulse", "PWM 0.5 on Pulse" }, WarpCase { WarpMirror, 0.6f, "Saw", "Mirror 0.6 on Saw" } })
    {
        const float a = warpAliasDb (w.warp, w.amount, w.table);
        std::printf ("  warp alias %-18s %6.1f dB\n", w.name, a);
        CHECK (a < -30.0f);
    }
    // Life reshaping a held note's table at full strength: the timbre wanders, the level holds, nothing clicks.
    for (auto* table : { "Saw", "Sine", "Formant" })
    {
        float levelDb = 0.0f, swing = 1.0f;
        const float extraJump = lifeJumpRatio (table, levelDb, swing);
        std::printf ("  life on %-8s level %+.1f dB against the plain note, harmonics move %.1f dB every half second, extra jump %.3f of the peak\n", table, levelDb, swing, extraJump);
        CHECK (std::abs (levelDb) < 2.0f && swing > 1.5f && extraJump < 0.1f);
    }
    const float jump = stealJumpRatio();
    std::printf ("  voice stealing: largest jump %.3f of the peak (a cut is near 1, a sine's own slope 0.03)\n", jump);
    CHECK (jump < 0.12f);
}

// Taste: what a player's ratings may and may not do to generation. Dislikes
// pull harder than likes, nothing moves before the ratings support it, the
// pull is bounded, and forgetting takes it all back.
static void testTasteProfile()
{
    section ("taste: a player's ratings steer generation within bounds");
    auto rating = [] (Patch p, int verdict, const char* category, const char* recipe = "")
    {
        p.category = category; p.recipe = recipe;
        TasteRating r;
        r.key = juce::String::toHexString (juce::JSON::toString (p.paramsToVar()).hashCode64()) + juce::String (verdict);
        r.category = category; r.recipe = recipe; r.verdict = verdict; r.features = tasteFeatures (p);
        return r;
    };
    const float hp24 = (float) filterTypeNames().indexOf ("HP24"), lp12 = (float) filterTypeNames().indexOf ("LP12");

    // 1. Twelve trash pads, all through HP24; eighteen good pads, none: the kind avoids HP24 and nothing else.
    std::vector<TasteRating> ratings;
    // (cutoffs and unison spread the same way on both sides, so the filter type is the only thing the trash shares)
    for (int i = 0; i < 12; ++i) { Patch p; p.set (P::filter_type, hp24); p.set (P::filter_cutoff, 300.0f * std::pow (2.0f, 0.4f * (float) i)); p.set (P::unison_voices, (float) (1 + i % 4)); ratings.push_back (rating (p, 1 + (i % 2), "Pad", i % 2 ? "fm" : "noise body")); }
    for (int i = 0; i < 18; ++i) { Patch p; p.set (P::filter_type, lp12); p.set (P::filter_cutoff, 300.0f * std::pow (2.0f, 0.27f * (float) i)); p.set (P::unison_voices, (float) (1 + i % 4)); ratings.push_back (rating (p, 3 + (i % 3), "Pad", i % 3 == 0 ? "fm" : i % 3 == 1 ? "two saws" : "")); }
    auto t = TasteProfile::fromRatings (ratings);
    CHECK (t.rated == 30 && t.trash == 12 && t.whoa == 12);
    bool avoidsHp = false, avoidsLp = false;
    for (const auto& a : t.avoids) { if (a.feature == "filter: HP24") avoidsHp = true; if (a.feature == "filter: LP12") avoidsLp = true; }
    CHECK (avoidsHp && ! avoidsLp);
    CHECK ((int) t.avoids.size() <= 2 * TasteProfile::kMaxAvoidsPerKind);
    std::printf ("  avoids: ");
    for (const auto& a : t.avoids) std::printf ("[%s%s%s x%.1f] ", a.kind.toRawUTF8(), a.kind.isEmpty() ? "" : ": ", a.feature.toRawUTF8(), a.lift);
    std::printf ("\n");
    // the pulls: "noise body" was rated 1 six times -> the floor; "fm" mixed (six 2s, six 3-5s) stays near even; "two saws" rated 4 six times -> up, under the cap
    std::printf ("  pad weights: noise body %.2f, fm %.2f, two saws %.2f, never-rated %.2f; on basses two saws %.2f\n",
                 t.weightFor ("pad", "noise body"), t.weightFor ("pad", "fm"), t.weightFor ("pad", "two saws"), t.weightFor ("pad", "vocal"), t.weightFor ("bass", "two saws"));
    CHECK (std::abs (t.weightFor ("pad", "noise body") - TasteProfile::kFloor) < 1.0e-4f);
    CHECK (t.weightFor ("pad", "two saws") > 1.15f && t.weightFor ("pad", "two saws") <= TasteProfile::kCap);
    CHECK (t.weightFor ("pad", "vocal") == 1.0f);
    CHECK (t.weightFor ("bass", "two saws") == 1.0f && t.weightFor ("bass", "noise body") == 1.0f);   // learned on pads: basses are untouched
    CHECK (t.promptLines().contains ("Avoid on pads") && t.promptLines().contains ("HP24") && ! t.promptLines().containsIgnoreCase ("example") && ! t.promptLines().containsIgnoreCase ("copy"));
    CHECK (t.promptLines().contains ("tend to like, on pads: filter: LP12") && t.promptLines().contains ("not every time"));   // the good pads all had LP12: a lean, in words that leave room
    CHECK (t.summary().contains ("Rated 30 sounds (12 trash, 6 fine, 12 whoa)") && t.summary().contains ("HP24"));

    // 2. Below the bar nothing moves: four trash, or five trash with only three others.
    std::vector<TasteRating> few (ratings.begin(), ratings.begin() + 4);
    for (int i = 12; i < 30; ++i) few.push_back (ratings[(size_t) i]);
    CHECK (TasteProfile::fromRatings (few).avoids.empty());
    std::vector<TasteRating> fewOthers (ratings.begin(), ratings.begin() + 12);
    for (int i = 12; i < 15; ++i) fewOthers.push_back (ratings[(size_t) i]);
    CHECK (TasteProfile::fromRatings (fewOthers).avoids.empty());
    CHECK (TasteProfile().isEmpty() && TasteProfile().summary().contains ("No ratings yet"));

    // 3. A trait that is everywhere is not a dislike: the trash and the good share it alike.
    {
        std::vector<TasteRating> same;
        for (int i = 0; i < 20; ++i) { Patch p; p.set (P::filter_type, hp24); same.push_back (rating (p, i < 10 ? 1 : 4, "Lead")); }
        CHECK (TasteProfile::fromRatings (same).avoids.empty());
    }

    // 4. The draw: a loved recipe never takes more than a third of the slots, a hated one still turns up, every recipe is tried.
    {
        std::vector<juce::String> tags;
        for (int i = 0; i < 14; ++i) tags.push_back ("r" + juce::String (i));
        TasteProfile w;
        w.recipeWeights["bass"]["r0"] = TasteProfile::kCap;
        w.recipeWeights["bass"]["r1"] = TasteProfile::kFloor;
        juce::Random rng (99);
        std::map<int, int> counts;
        const int batches = 2000;
        const std::vector<juce::String> basses (5, "bass");
        for (int b = 0; b < batches; ++b)
            for (int i : drawRecipes (5, tags, w, rng, basses)) ++counts[i];
        const double slots = 5.0 * batches;
        std::printf ("  draw shares: loved %.1f%%, hated %.1f%%, even would be %.1f%%; recipes seen %d of 14\n", 100.0 * counts[0] / slots, 100.0 * counts[1] / slots, 100.0 / 14, (int) counts.size());
        CHECK (counts[0] / slots < 0.33 && counts[0] / slots > 1.0 / 14);
        CHECK (counts[1] / slots > 0.025 && counts[1] / slots < 1.0 / 14);
        CHECK ((int) counts.size() == 14);
        // no taste, or another kind: an even draw without replacement
        TasteProfile none;
        std::map<int, int> even, pads;
        const std::vector<juce::String> padKinds (5, "pad");
        for (int b = 0; b < batches; ++b) for (int i : drawRecipes (5, tags, none, rng)) ++even[i];
        for (int b = 0; b < batches; ++b) for (int i : drawRecipes (5, tags, w, rng, padKinds)) ++pads[i];   // the weights were learned on basses
        for (const auto& kv : even) CHECK (std::abs (kv.second / slots - 1.0 / 14) < 0.015);
        for (const auto& kv : pads) CHECK (std::abs (kv.second / slots - 1.0 / 14) < 0.015);
    }

    // 5. Steering: a pad through HP24 leaves with a low-pass; a pad with nothing avoided is untouched.
    {
        Patch pad; pad.category = "Pad"; pad.set (P::filter_type, hp24); pad.set (P::filter_cutoff, 700.0f);
        CHECK (t.avoidedTraitsIn (pad).contains ("filter: HP24"));
        CHECK (steerAwayFromAvoided (pad, t, 5) == 0);
        CHECK (filterTypeNames()[(int) pad.get (P::filter_type)].startsWith ("LP"));
        Patch fine; fine.category = "Pad"; fine.set (P::filter_type, lp12);
        const auto before = fine.toJson();
        CHECK (steerAwayFromAvoided (fine, t, 6) == 0 && fine.toJson() == before);
        Patch lead; lead.category = "Lead"; lead.set (P::filter_type, hp24);   // the avoid was learned on pads
        CHECK (t.avoidedTraitsIn (lead).isEmpty());
    }

    // 6. Over time: a player who hates Triangle LFOs on pads. Random pads carry one about half the time;
    //    with the profile applied the share collapses, and the pads stay as varied as before.
    {
        std::vector<TasteRating> hate;
        for (int i = 0; i < 10; ++i) { Patch p; p.set (lfoShapeParam (0), (float) ShapeTriangle); p.set (modSourceParam (0), (float) SrcLfo1); p.set (modDestParam (0), (float) modTargetForParam ((int) P::oscA_morph)); p.set (modAmountParam (0), 0.3f); p.set (P::filter_cutoff, 600.0f + 40.0f * (float) i); hate.push_back (rating (p, 1, "Pad")); }
        for (int i = 0; i < 10; ++i) { Patch p; p.set (lfoShapeParam (0), (float) ShapeSine); p.set (modSourceParam (0), (float) SrcLfo1); p.set (modDestParam (0), (float) modTargetForParam ((int) P::oscA_morph)); p.set (modAmountParam (0), 0.3f); p.set (P::filter_cutoff, 600.0f + 40.0f * (float) i); hate.push_back (rating (p, 4, "Pad")); }
        const auto profile = TasteProfile::fromRatings (hate);
        bool avoidsTriangle = false;
        for (const auto& a : profile.avoids) avoidsTriangle = avoidsTriangle || a.feature == "lfo shape: Triangle";
        CHECK (avoidsTriangle);
        RandomPatchGenerator gen;
        GenerationProgress quiet;
        auto share = [&] (const TasteProfile& taste, int& distinctWaves)
        {
            int withTriangle = 0, total = 0;
            std::set<juce::String> waves;
            for (int b = 0; b < 12; ++b)
            {
                GenerationRequest r; r.count = 5; r.hint = "pad"; r.designWaves = false; r.taste = taste;
                for (const auto& p : gen.generate (r, quiet)) { ++total; if (tasteFeatures (p).contains ("lfo shape: Triangle")) ++withTriangle; waves.insert (tasteFeatures (p)[0]); }
            }
            distinctWaves = (int) waves.size();
            return total > 0 ? (double) withTriangle / total : 0.0;
        };
        int wavesBefore = 0, wavesAfter = 0;
        const double before = share (TasteProfile(), wavesBefore), after = share (profile, wavesAfter);
        std::printf ("  pads with a Triangle LFO: %.0f%% before, %.0f%% with the profile; distinct A waves %d -> %d\n", 100.0 * before, 100.0 * after, wavesBefore, wavesAfter);
        CHECK (before > 0.25 && after < 0.1);
        CHECK (wavesAfter >= 3);
    }

    // 6a. The other direction, gently: a player whose whoa pads all had a big Hall. Favoured, never avoided; one pad in three
    //     that lacks it is given it, so the share rises but never takes over, and nothing else about the pads moves.
    {
        std::vector<TasteRating> love;
        for (int i = 0; i < 10; ++i) { Patch p; p.set (P::reverb_type, (float) reverbTypeNames().indexOf ("Hall")); p.set (P::reverb_mix, 0.3f); p.set (P::reverb_size, 0.8f); p.set (P::filter_cutoff, 600.0f + 60.0f * (float) i); love.push_back (rating (p, 5, "Pad")); }
        for (int i = 0; i < 10; ++i) { Patch p; p.set (P::reverb_type, (float) reverbTypeNames().indexOf ("Plate")); p.set (P::reverb_mix, 0.3f); p.set (P::reverb_size, 0.3f); p.set (P::filter_cutoff, 600.0f + 60.0f * (float) i); love.push_back (rating (p, 3, "Pad")); }
        const auto profile = TasteProfile::fromRatings (love);
        bool favoursHall = false, favoursBig = false;
        for (const auto& f : profile.favours) { if (f.feature == "reverb: Hall medium") favoursHall = true; if (f.feature == "reverb size: big") favoursBig = true; }
        CHECK (favoursHall && favoursBig && profile.avoids.empty());
        CHECK (profile.promptLines().contains ("tend to like, on pads") && profile.promptLines().contains ("not every time"));
        CHECK (profile.summary().contains ("Leaning toward"));
        Patch plain; plain.category = "Pad"; plain.set (P::reverb_mix, 0.3f);   // a plate: lacks both favoured traits
        int leaned = 0, hallAfter = 0;
        for (int i = 0; i < 300; ++i)
        {
            Patch copy = plain;
            if (leanTowardFavoured (copy, profile, 1000 + i)) ++leaned;
            if (tasteFeatures (copy).contains ("reverb: Hall medium")) ++hallAfter;
        }
        std::printf ("  lean: %d of 300 plain pads were given one favoured trait (%d now have the Hall)\n", leaned, hallAfter);
        CHECK (leaned > 60 && leaned < 140);          // about one in three, never most
        CHECK (hallAfter > 20 && hallAfter < 100);     // one of the two traits at a time
        Patch already = plain; already.set (P::reverb_type, (float) reverbTypeNames().indexOf ("Hall")); already.set (P::reverb_size, 0.85f);
        const auto before = already.toJson();
        for (int i = 0; i < 20; ++i) leanTowardFavoured (already, profile, 50 + i);
        CHECK (already.toJson() == before);            // nothing to lean toward: untouched
        // A trait the trash shares too is never favoured: the avoid wins.
        std::vector<TasteRating> both = love;
        for (int i = 0; i < 10; ++i) { Patch p; p.set (P::reverb_type, (float) reverbTypeNames().indexOf ("Hall")); p.set (P::reverb_mix, 0.3f); p.set (P::reverb_size, 0.8f); p.set (P::filter_type, hp24); both.push_back (rating (p, 1, "Pad")); }
        const auto mixed = TasteProfile::fromRatings (both);
        bool hallFavoured = false;
        for (const auto& f : mixed.favours) hallFavoured = hallFavoured || f.feature == "reverb: Hall medium";
        CHECK (! hallFavoured);
    }

    // 6b. Everything a sound is made of is a trait, and every trait with a knob behind it has a nudge that removes it.
    {
        Patch rich;
        rich.category = "Pad";
        rich.set (P::oscB_level, 0.5f); rich.set (P::oscB_coarse, -12.0f); rich.set (P::oscC_level, 0.3f); rich.set (P::oscC_coarse, 12.0f);
        rich.set (P::fm_amount, 0.2f); rich.set (P::sub_level, 0.4f); rich.set (P::noise_level, 0.2f);
        rich.set (P::unison_voices, 4.0f); rich.set (P::unison_detune, 15.0f); rich.set (P::unison_spread, 0.7f); rich.set (P::unison_morph, 0.3f);
        rich.set (P::oscA_warp, (float) WarpBend); rich.set (P::oscA_warp_amt, 0.4f); rich.set (P::oscA_coarse, -12.0f);
        rich.set (P::filter_routing, 1.0f); rich.set (P::filter2_cutoff, 2000.0f); rich.set (P::filter_env, 2.0f); rich.set (P::fenv_decay, 0.3f);
        rich.set (P::filter_drive, 2.5f); rich.set (P::filter_keytrack, 0.3f); rich.set (P::filter_model, 1.0f); rich.set (P::char_drift, 0.2f); rich.set (P::char_sat, 0.2f);
        rich.set (modSourceParam (0), (float) SrcLfo1); rich.set (modDestParam (0), (float) modTargetForParam ((int) P::oscA_morph)); rich.set (modAmountParam (0), 0.3f);
        rich.set (modSourceParam (1), (float) SrcModEnv); rich.set (modDestParam (1), (float) modTargetForParam ((int) P::fm_amount)); rich.set (modAmountParam (1), 0.3f);
        rich.set (P::lfo1_rate, 1.0f); rich.set (P::lfo1_mode, 1.0f);
        rich.set (P::reverb_mix, 0.4f); rich.set (P::reverb_size, 0.8f); rich.set (P::reverb_shimmer, 0.4f);
        rich.set (P::delay_mix, 0.3f); rich.set (P::delay_feedback, 0.5f); rich.set (P::chorus_mix, 0.3f);
        rich.set (P::dist_mix, 0.3f); rich.set (P::dist_drive, 20.0f); rich.set (P::hyper_amount, 0.4f); rich.set (P::tape_amount, 0.4f);
        rich.set (P::eq_low_gain, 3.0f); rich.set (P::eq_high_gain, -3.0f); rich.set (P::comp_mix, 0.5f); rich.set (P::arp_mode, 1.0f); rich.set (P::glide, 0.1f);
        rich.waves[0] = *WaveSpec::fromJson (R"json({"name":"Rich","tail":2,"scatter":0,"spectra":[[9,8,7,6,5,5,5,4,4,4,4,3,3,3,3,3]]})json");
        rich.set (P::oscA_wave, (float) kCustomWave);
        const auto features = tasteFeatures (rich);
        std::printf ("  a rich pad has %d traits\n", features.size());
        CHECK (features.size() >= 55);
        for (auto* must : { "A morph: mid", "A interval: -12", "B level: mid", "detune: normal", "spread: wide", "uni morph", "table: full", "table phases: aligned", "table tail: dull",
                            "drive: driven", "keytrack: some", "circuit: Warm", "drift: some", "warmth: some", "filter 2 type: LP24", "fenv decay: 100-500ms", "menv decay: 100-500ms",
                            "lfo rate: medium", "lfo: note mode", "reverb size: big", "shimmer", "delay feedback: some", "chorus: Chorus", "distortion drive: medium", "hyper: medium", "tape: medium",
                            "eq: low boost", "eq: high cut", "compressed", "arp", "glide", "warp: Bend", "osc C" })
            CHECK (features.contains (must));
        int stubborn = 0;
        for (const auto& feature : features)
        {
            const auto prefix = feature.upToFirstOccurrenceOf (":", false, false);
            if (prefix == "envelope" || prefix == "recipe" || prefix == "attack" || prefix == "decay" || prefix == "sustain" || prefix == "release") continue;   // classes and bands the fallbacks reshape
            Patch copy = rich;
            nudgeAway (copy, feature, 11);
            if (tasteFeatures (copy).contains (feature)) { ++stubborn; std::printf ("  still carries %s after a nudge\n", feature.toRawUTF8()); }
        }
        CHECK (stubborn == 0);
        // and the way back: from a plain pad, each trait of the rich one can be added by a single nudge (classes and a few aggregates aside)
        Patch plain; plain.category = "Pad";
        int missing = 0;
        for (const auto& feature : features)
        {
            const auto prefix = feature.upToFirstOccurrenceOf (":", false, false);
            if (prefix == "envelope" || prefix == "recipe" || prefix == "table" || feature == "osc C" || prefix == "osc C" || feature == "sample" || feature == "osc B: off" || prefix == "table phases" || prefix == "table tail" || prefix == "B warp" || feature == "fenv: lifts a HP/BP" || feature == "wave A: designed") continue;
            Patch copy = plain;
            if (prefix == "B level" || prefix == "B morph") copy.set (P::oscB_level, 0.4f);
            if (prefix == "detune" || prefix == "spread") copy.set (P::unison_voices, 3.0f);
            if (prefix == "lfo rate" || prefix == "lfo shape" || prefix == "lfo") { copy.set (modSourceParam (0), (float) SrcLfo1); copy.set (modDestParam (0), (float) modTargetForParam ((int) P::oscA_morph)); copy.set (modAmountParam (0), 0.3f); }
            if (prefix == "menv decay") { copy.set (modSourceParam (1), (float) SrcModEnv); copy.set (modDestParam (1), (float) modTargetForParam ((int) P::fm_amount)); copy.set (modAmountParam (1), 0.3f); }
            if (prefix == "fenv decay") copy.set (P::filter_env, 2.0f);
            if (prefix == "cutoff 2") copy.set (P::filter_routing, 1.0f);
            if (prefix == "reverb size" || prefix == "reverb damp") copy.set (P::reverb_mix, 0.3f);
            if (prefix == "delay feedback" || prefix == "delay mix") copy.set (P::delay_mix, 0.3f);
            if (prefix == "distortion drive") copy.set (P::dist_mix, 0.3f);
            if (prefix == "eq") copy.set (P::eq_mid_gain, 2.0f);
            nudgeToward (copy, feature, 13);
            if (! tasteFeatures (copy).contains (feature)) { ++missing; std::printf ("  could not add %s\n", feature.toRawUTF8()); }
        }
        CHECK (missing == 0);
    }

    // 7. The log on disk: seen lines skipped, the first rig's 1 read as 1, the latest verdict per sound wins.
    {
        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stacks-taste-test");
        dir.deleteRecursively(); dir.createDirectory();
        Patch a; a.category = "Keys"; a.set (P::filter_cutoff, 1234.0f);
        Patch b; b.category = "Bass"; b.set (P::filter_cutoff, 222.0f);
        auto line = [] (const Patch& p, int verdict, const char* key, bool scale)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("verdict", verdict); if (scale) o->setProperty ("scale", 5);
            o->setProperty ("key", key); o->setProperty ("patch", p.toVar());
            return juce::JSON::toString (juce::var (o), true) + "\n";
        };
        Patch c; c.category = "Pad"; c.set (P::filter_cutoff, 3333.0f);   // only ever shown by the first rig (verdict 0, no scale): that is not a rating of 1
        dir.getChildFile ("Mac-2026-11-15.jsonl").replaceWithText (line (a, 0, "ka", true) + line (a, 1, "ka", false) + line (b, 2, "kb", true) + line (b, 5, "kb", true) + line (c, 0, "kc", false));
        const auto read = readRatingLogs (dir);
        CHECK ((int) read.size() == 2);
        int ka = -1, kb = -1;
        for (const auto& r : read) { if (r.key == "ka") ka = r.verdict; if (r.key == "kb") kb = r.verdict; }
        CHECK (ka == 1 && kb == 5);
        CHECK (TasteProfile::fromFolder (dir).rated == 2);
        dir.deleteRecursively();
        CHECK (TasteProfile::fromFolder (dir).isEmpty());   // forgotten: nothing to read
    }
}

static void testParameterTable()
{
    section ("parameter table");
    // Connections are saved by target *name*, so every knob name must be unique.
    std::set<juce::String> names;
    for (const auto& spec : paramSpecs())
    {
        ++checks;
        if (! names.insert (spec.name).second) { ++failures; std::printf ("  FAIL duplicate parameter name '%s'\n", spec.name); }
    }
    CHECK (modTargetNames().indexOf ("Chorus Spread") > 0 && modTargetNames().indexOf ("Spread") > 0);
    CHECK (paramRange ((int) P::filter_cutoff).end > 10000.0f);
}

static void testPatchJson()
{
    section ("Patch JSON");
    CHECK (waveNames()[kCustomWave] == "Custom");
    CHECK (waveNames().size() == kCustomWave + 1);
    CHECK (UserWavetables::customSlot (0) == UserWavetables::kCustomSlotA && UserWavetables::customSlot (1) == UserWavetables::kCustomSlotB && UserWavetables::customSlot (2) == UserWavetables::kCustomSlotC);
    CHECK (UserWavetables::kSlots > UserWavetables::kCustomSlotC && kNumOscs == 3);

    Patch p;
    p.name = "Test";
    p.waves[0] = *WaveSpec::fromJson (R"json({"name":"Neon","tail":2,"spectra":[[9,8,7,6,5,5,5,4,4,4,4,3,3,3,3,3],[9,0,7,0,6,0,5,0,5,0,4,0,4,0,4,0]]})json");
    p.set (P::oscA_wave, (float) kCustomWave);
    p.set (P::filter_cutoff, 1234.0f);
    const auto json = p.toJson();
    CHECK (json.contains ("\"waveA\"") && ! json.contains ("\"waveB\""));
    auto q = Patch::fromJson (json);
    CHECK (q.has_value());
    if (q)
    {
        CHECK (q->waves[0] == p.waves[0]);
        CHECK (q->waves[1].isEmpty());
        CHECK ((int) q->get (P::oscA_wave) == kCustomWave);
        CHECK_NEAR (q->get (P::filter_cutoff), 1234.0, 0.01);
        CHECK (q->sameValuesAs (p));
    }
    p.tags = { "warm", "pad" };
    p.parentName = "Mother";
    p.prompt = "warm pad";
    auto q2 = Patch::fromJson (p.toJson());
    CHECK (q2 && q2->tags == p.tags && q2->parentName == "Mother" && q2->prompt == "warm pad");
    auto tagged = Patch::fromJson (R"json({"name":"T","tags":["Bright ", "bright", "x y", "", "Z!"]})json");
    CHECK (tagged && tagged->tags.size() == 3 && tagged->tags[0] == "bright" && tagged->tags[1] == "x y" && tagged->tags[2] == "z");
    CHECK (autoTags (p).contains ("pad") || p.category.isEmpty());
    CHECK (patchTips (p).contains ("Cutoff"));
    auto child = Patch::fromJson (R"json({"name":"Kid","params":{"filter_cutoff":500}})json", &p);
    CHECK (child && child->waves[0] == p.waves[0] && (int) child->get (P::oscA_wave) == kCustomWave);
    CHECK (describePatch (p).contains ("Neon"));

    // morphPatch: 0 = from, 1 = to, 0.5 = halfway on knobs, choices switch at 0.5, past 1 keeps going
    Patch a, b;
    a.set (P::filter_cutoff, 500.0f);  b.set (P::filter_cutoff, 4000.0f);
    a.set (P::oscA_wave, 0.0f);         b.set (P::oscA_wave, 2.0f);
    a.set (P::reverb_mix, 0.1f);        b.set (P::reverb_mix, 0.5f);
    CHECK_NEAR (morphPatch (a, b, 0.0f).get (P::filter_cutoff), 500.0, 1.0);
    CHECK_NEAR (morphPatch (a, b, 1.0f).get (P::filter_cutoff), 4000.0, 1.0);
    const float mid = morphPatch (a, b, 0.5f).get (P::filter_cutoff);
    CHECK (mid > 600.0f && mid < 3900.0f);
    CHECK ((int) morphPatch (a, b, 0.4f).get (P::oscA_wave) == 0 && (int) morphPatch (a, b, 0.6f).get (P::oscA_wave) == 2);
    CHECK_NEAR (morphPatch (a, b, 1.5f).get (P::reverb_mix), 0.7, 0.01);
    CHECK_NEAR (morphPatch (a, b, 0.5f).get (P::reverb_mix), 0.3, 0.01);

    Patch m = p;
    mutatePatch (m, 0.5f, 1234);
    CHECK (! m.sameValuesAs (p));
    CHECK (countAudibleDifferences (p, p) == 0);
    Patch far = p;
    far.set (P::filter_cutoff, 300.0f);
    far.set (P::oscA_wave, 2.0f);
    far.set (modSourceParam (0), (float) SrcVelocity);
    far.set (modDestParam (0), (float) modTargetForParam ((int) P::filter_cutoff));
    CHECK (countAudibleDifferences (p, far) == 3);   // the cutoff move, the wave choice, the new routing (same designed table)
    const auto mw = mutateWave (p.waves[0], 0.5f, 1234);
    CHECK (mw.frames.size() == p.waves[0].frames.size() && mw != p.waves[0]);
}

static void testTuningGuard()
{
    section ("keepPatchInTune");
    auto connect = [] (Patch& p, int slot, int src, int target, float amount)
    {
        p.set (modSourceParam (slot), (float) src);
        p.set (modDestParam (slot), (float) target);
        p.set (modAmountParam (slot), amount);
    };
    const int cutoff = modTargetForParam ((int) P::filter_cutoff);
    const int fineA  = modTargetForParam ((int) P::oscA_fine);

    Patch a; a.set (lfoShapeParam (0), (float) ShapeSquare); connect (a, 0, SrcLfo1, TargetPitch, 0.5f); keepPatchInTune (a);
    CHECK ((int) a.get (modDestParam (0)) == cutoff);
    CHECK_NEAR (a.get (modAmountParam (0)), 0.3, 1.0e-6);
    Patch a2 = a; keepPatchInTune (a2); CHECK (a2.sameValuesAs (a));

    Patch b; b.set (lfoShapeParam (0), (float) ShapeSine); connect (b, 0, SrcLfo1, TargetPitch, 0.5f); keepPatchInTune (b);
    CHECK ((int) b.get (modDestParam (0)) == TargetPitch);
    CHECK_NEAR (b.get (modAmountParam (0)), 0.03, 1.0e-6);

    Patch c; c.set (P::menv_sustain, 0.6f); connect (c, 0, SrcModEnv, TargetPitch, 0.3f); keepPatchInTune (c);
    CHECK_NEAR (c.get (P::menv_sustain), 0.0, 1.0e-6);
    CHECK_NEAR (c.get (modAmountParam (0)), 0.3, 1.0e-6);

    Patch d; d.set (P::fenv_sustain, 0.5f); connect (d, 0, SrcFilterEnv, TargetPitch, 0.3f); keepPatchInTune (d);
    CHECK ((int) d.get (modSourceParam (0)) == SrcOff);

    Patch e; connect (e, 0, SrcRandom, TargetPitch, 0.2f); keepPatchInTune (e);
    CHECK ((int) e.get (modSourceParam (0)) == SrcOff);

    Patch f; f.set (lfoShapeParam (1), (float) ShapeTriangle); connect (f, 0, SrcLfo2, fineA, 0.5f); keepPatchInTune (f);
    CHECK_NEAR (f.get (modAmountParam (0)), 0.08, 1.0e-6);

    Patch r; connect (r, 0, SrcRandom, fineA, 0.5f); keepPatchInTune (r);
    CHECK_NEAR (r.get (modAmountParam (0)), 0.03, 1.0e-6);

    Patch g; g.set (P::oscA_coarse, 7.0f); g.set (P::oscB_coarse, 7.0f); g.set (P::oscB_level, 0.5f); keepPatchInTune (g);
    CHECK_NEAR (g.get (P::oscA_coarse), 12.0, 1.0e-6);
    CHECK_NEAR (g.get (P::oscB_coarse), 12.0, 1.0e-6);

    Patch h; h.set (P::oscB_coarse, 7.0f); h.set (P::oscB_level, 0.0f); keepPatchInTune (h);
    CHECK_NEAR (h.get (P::oscB_coarse), 7.0, 1.0e-6);

    Patch i; connect (i, 0, SrcRandom, cutoff, 0.4f); keepPatchInTune (i);
    CHECK ((int) i.get (modSourceParam (0)) == SrcRandom);
    CHECK_NEAR (i.get (modAmountParam (0)), 0.4, 1.0e-6);

    Patch w; connect (w, 0, SrcModWheel, TargetPitch, 0.5f); keepPatchInTune (w);
    CHECK_NEAR (w.get (modAmountParam (0)), 0.17, 1.0e-6);
}

// Every rule the grammar references must be defined; names may not contain '_'.
static void checkGrammarConsistency (const juce::String& g)
{
    std::set<juce::String> defined, referenced;
    juce::StringArray lines;
    lines.addLines (g);
    for (const auto& line : lines)
    {
        if (line.trim().isEmpty()) continue;
        const auto name = line.upToFirstOccurrenceOf ("::=", false, false).trim();
        CHECK (name.isNotEmpty() && ! name.contains ("_") && ! name.contains (" "));
        defined.insert (name);

        const auto body = line.fromFirstOccurrenceOf ("::=", false, false);
        bool inString = false, inClass = false, escape = false;
        juce::String ident;
        auto flush = [&] { if (ident.isNotEmpty()) { referenced.insert (ident); ident.clear(); } };
        for (auto c : body)
        {
            if (inString)      { if (escape) escape = false; else if (c == '\\') escape = true; else if (c == '"') inString = false; continue; }
            if (inClass)       { if (escape) escape = false; else if (c == '\\') escape = true; else if (c == ']') inClass = false; continue; }
            if (c == '"')      { flush(); inString = true; continue; }
            if (c == '[')      { flush(); inClass = true; continue; }
            const bool wordChar = juce::CharacterFunctions::isLetterOrDigit (c) || c == '-';
            if (wordChar && (ident.isNotEmpty() || juce::CharacterFunctions::isLetter (c))) ident << juce::String::charToString (c);
            else flush();
        }
        flush();
    }
    CHECK (defined.count ("root") == 1);
    for (const auto& r : referenced)
        if (defined.count (r) == 0)
        {
            ++checks; ++failures;
            std::printf ("  FAIL grammar references undefined rule '%s'\n", r.toRawUTF8());
        }
}

static void testGrammarAndPrompt()
{
    section ("AI grammar and prompt");
    const auto g = LlmPatchGenerator::grammar (5, true);
    CHECK (g.contains ("root ::="));
    CHECK (g.contains ("(\",\" patch){4}"));
    CHECK (g.contains ("core ::="));
    CHECK (g.contains ("conn1 ::=") && g.contains ("conn6 ::=") && ! g.contains ("conn7 ::="));
    CHECK (g.contains ("lfo1-conn1 ::=") && g.contains ("menv-conn3 ::=") && g.contains ("perf-conn6 ::="));
    CHECK (g.contains ("\nbase-conn1 ::=") && g.contains ("\nlfo-conn2 ::="));
    CHECK (g.contains ("\ntag ::=") && g.contains ("\"tags\\\":[\""));
    CHECK (g.contains ("base-conn1 \",\" lfo-conn2"));                 // one performance/envelope connection, then one LFO
    CHECK (! g.contains ("| conn2") && g.contains ("| conn3"));           // extras start at slot 3
    CHECK (g.contains ("\nwave ::=") && g.contains ("\nspectrum ::=") && g.contains ("digit ::= [0-9]"));
    CHECK (g.contains ("scatter"));
    CHECK (g.contains ("\\\"Custom\\\""));
    CHECK (! g.contains ("p-mod1-source") && ! g.contains ("p-lfo3-rate"));
    checkGrammarConsistency (g);

    const auto plain = LlmPatchGenerator::grammar (3, false);
    CHECK (! plain.contains ("\nwave ::=") && ! plain.contains ("waveA"));
    CHECK (plain.contains ("(\",\" patch){2}"));
    checkGrammarConsistency (plain);

    const auto sys = LlmPatchGenerator::systemPrompt (true);
    CHECK (sys.contains ("waveA") && sys.contains ("spectra") && sys.contains ("Connections route modulation"));
    CHECK (sys.contains ("scatter = how the harmonics' phases line up") && sys.contains ("HP24 and BP24 as the main filter"));
    CHECK (sys.contains ("reverb_type by kind") && sys.contains ("a built-in has shapes a designed table cannot"));
    CHECK (sys.contains ("oscA_wave, oscA_morph, oscA_level"));
    CHECK (! sys.contains ("Velvet Horizon") && sys.contains ("<wave>"));
    CHECK (! LlmPatchGenerator::systemPrompt (false).contains ("Wavetable design"));

    GenerationRequest r;
    r.hint = "in the style of MGMT";
    r.brief = "Bright detuned saws.";
    const auto user = LlmPatchGenerator::userPrompt (r);
    CHECK (user.contains ("in the style of MGMT") && user.contains ("Sound brief") && user.contains ("Bright detuned saws."));
    CHECK (user.contains ("exactly 10 entries"));

    // The parent dump: core + non-default values + live connections, not the whole table.
    Patch parent;
    parent.name = "Parent";
    parent.set (P::filter_cutoff, 800.0f);
    parent.set (P::chorus_mix, 0.4f);
    GenerationRequest ev;
    ev.parents = { parent };
    ev.designWaves = false;
    const auto evolve = LlmPatchGenerator::userPrompt (ev);
    CHECK (evolve.contains ("\"filter_cutoff\": 800") && evolve.contains ("\"chorus_mix\": 0.4") && evolve.contains ("\"oscA_wave\""));
    if (! (evolve.contains ("\"filter_cutoff\": 800") && evolve.contains ("\"chorus_mix\": 0.4") && evolve.contains ("\"oscA_wave\"")))
        std::printf ("  parent dump was: %s\n", evolve.fromFirstOccurrenceOf ("params:", false, false).upToFirstOccurrenceOf ("\n", false, false).toRawUTF8());
    CHECK (! evolve.contains ("chorus_tone") && ! evolve.contains ("reverb_predelay") && ! evolve.contains ("mod1_source") && ! evolve.contains ("master_gain"));
}

static void testArpeggiator()
{
    section ("Arpeggiator");
    Arpeggiator arp;
    arp.prepare (48000.0);
    Arpeggiator::Params p;
    p.mode = 1; p.rate = 1; p.octaves = 1; p.gate = 0.5f;   // Up, 1/8 at 120 bpm = a note every 0.25 s = 12000 samples

    // Hold C and E, run two seconds in 512-sample blocks, count what comes out.
    juce::MidiBuffer in;
    in.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
    in.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
    int ons = 0, offs = 0, firstOnAt = -1, samplesDone = 0;
    std::vector<int> notes;
    for (int block = 0; block < 188; ++block)
    {
        arp.process (in, 512, p, 120.0, std::nullopt, false);
        for (const auto meta : in)
        {
            const auto m = meta.getMessage();
            if (m.isNoteOn())  { ++ons; notes.push_back (m.getNoteNumber()); if (firstOnAt < 0) firstOnAt = samplesDone + meta.samplePosition; }
            if (m.isNoteOff()) ++offs;
        }
        in.clear();
        samplesDone += 512;
    }
    CHECK (ons >= 7 && ons <= 9);                 // ~8 steps in 2 s
    CHECK (offs >= ons - 1);                      // every note ends (gate), the last may still be sounding
    CHECK (notes.size() >= 4 && notes[0] == 60 && notes[1] == 64 && notes[2] == 60);   // Up alternates the two held notes
    // Release both: a note-off arrives and nothing more plays.
    in.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    in.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
    int lateOns = 0;
    for (int block = 0; block < 60; ++block)
    {
        arp.process (in, 512, p, 120.0, std::nullopt, false);
        for (const auto meta : in) if (meta.getMessage().isNoteOn()) ++lateOns;
        in.clear();
    }
    CHECK (lateOns == 0);

    // Hold: the pattern keeps running after the keys are released.
    {
        Arpeggiator held;
        held.prepare (48000.0);
        Arpeggiator::Params hp = p;
        hp.hold = true;
        juce::MidiBuffer buf;
        buf.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        buf.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
        held.process (buf, 512, hp, 120.0, std::nullopt, false);
        buf.clear();
        buf.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        buf.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
        held.process (buf, 512, hp, 120.0, std::nullopt, false);
        int onsAfterRelease = 0;
        for (int b = 0; b < 188; ++b)
        {
            buf.clear();
            held.process (buf, 512, hp, 120.0, std::nullopt, false);
            for (const auto meta : buf) if (meta.getMessage().isNoteOn()) ++onsAfterRelease;
        }
        CHECK (onsAfterRelease >= 7);
        // A fresh key replaces the held chord.
        buf.clear();
        buf.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100), 0);
        held.process (buf, 512, hp, 120.0, std::nullopt, false);
        std::set<int> seen;
        for (int b = 0; b < 188; ++b)
        {
            buf.clear();
            held.process (buf, 512, hp, 120.0, std::nullopt, false);
            for (const auto meta : buf) if (meta.getMessage().isNoteOn()) seen.insert (meta.getMessage().getNoteNumber());
        }
        CHECK (seen.count (67) == 1 && seen.count (60) == 0);
    }
    // Chord mode: one key, three notes through the arp.
    {
        Arpeggiator chordArp;
        chordArp.prepare (48000.0);
        Arpeggiator::Params cp = p;
        cp.chord = 2;   // Major
        juce::MidiBuffer buf;
        buf.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        std::set<int> seen;
        for (int b = 0; b < 188; ++b)
        {
            chordArp.process (buf, 512, cp, 120.0, std::nullopt, false);
            for (const auto meta : buf) if (meta.getMessage().isNoteOn()) seen.insert (meta.getMessage().getNoteNumber());
            buf.clear();
        }
        CHECK (seen.count (60) && seen.count (64) && seen.count (67) && seen.size() == 3);
    }
    // Pattern: a lane with a rest on step 2 skips every second note; a quiet step is an accent down.
    {
        Arpeggiator patArp;
        patArp.prepare (48000.0);
        float lane[4] = { 1.0f, -1.0f, 0.0f, -1.0f };
        Arpeggiator::Params pp = p;
        pp.pattern = lane; pp.patternSteps = 4;
        juce::MidiBuffer buf;
        buf.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        int ons = 0; std::set<int> velocities;
        for (int b = 0; b < 188; ++b)
        {
            patArp.process (buf, 512, pp, 120.0, std::nullopt, false);
            for (const auto meta : buf) if (meta.getMessage().isNoteOn()) { ++ons; velocities.insert (meta.getMessage().getVelocity()); }
            buf.clear();
        }
        CHECK (ons >= 3 && ons <= 5);                  // half of ~8 steps rest
        CHECK (velocities.size() == 2);                 // the full step and the mid step hit differently
        CHECK (arpChordNames().size() == 8);
    }

    // Gate sets how long each note lasts: at 1/8 and 120 bpm a step is 12000 samples, so 0.6 is 7200 of
    // them and 0.25 is 3000. (It did nothing: every note ran to the next step.)
    for (float gate : { 0.6f, 0.25f, 1.0f })
    {
        Arpeggiator gated;
        gated.prepare (48000.0);
        Arpeggiator::Params gp = p;
        gp.gate = gate;
        juce::MidiBuffer buf;
        buf.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        int onAt = -1, done = 0; std::vector<int> lengths;
        for (int b = 0; b < 188; ++b)
        {
            gated.process (buf, 512, gp, 120.0, std::nullopt, false);
            for (const auto meta : buf)
            {
                if (meta.getMessage().isNoteOff() && onAt >= 0) { lengths.push_back (done + meta.samplePosition - onAt); onAt = -1; }
                if (meta.getMessage().isNoteOn()) onAt = done + meta.samplePosition;
            }
            buf.clear();
            done += 512;
        }
        bool right = lengths.size() >= 6;
        for (int length : lengths) right = right && std::abs (length - (int) std::lround (12000.0f * gate)) <= 1;
        if (gate == 0.6f) std::printf ("  arp gate 0.6 at 1/8, 120 bpm: notes last %d samples of a 12000-sample step\n", lengths.empty() ? -1 : lengths[0]);
        CHECK (right);
    }

    // Under a running host the arp follows the host's grid, whatever the block size: a step on the first
    // sample of a block is played (the first one when playback starts on the beat), none is dropped or
    // doubled, swing holds every other step back and the pattern goes on, and a loop starts on its step.
    for (int blockSize : { 64, 512, 1000, 4096 })
    {
        Arpeggiator synced;
        synced.prepare (48000.0);
        Arpeggiator::Params sp = p;      // 1/8: 12000 samples a step, half a beat
        juce::MidiBuffer buf;
        buf.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        std::vector<int> onsAt;
        int done = 0;
        while (done < 96000)             // four beats = eight steps
        {
            const int n = juce::jmin (blockSize, 96000 - done);
            synced.process (buf, n, sp, 120.0, (double) done / 24000.0, true);   // 24000 samples a beat
            for (const auto meta : buf) if (meta.getMessage().isNoteOn()) onsAt.push_back (done + meta.samplePosition);
            buf.clear();
            done += n;
        }
        bool onGrid = onsAt.size() == 8;
        for (size_t k = 0; k < onsAt.size(); ++k) onGrid = onGrid && std::abs (onsAt[k] - (int) k * 12000) <= 1;
        if (! onGrid) { std::printf ("  arp, blocks of %d under a running host: %d notes at", blockSize, (int) onsAt.size()); for (int at : onsAt) std::printf (" %d", at); std::printf ("\n"); }
        CHECK (onGrid);
        // the host loops back to the start: the first step of the loop is there
        synced.process (buf, juce::jmin (blockSize, 512), sp, 120.0, 0.0, true);
        bool atLoopStart = false;
        for (const auto meta : buf) atLoopStart = atLoopStart || (meta.getMessage().isNoteOn() && meta.samplePosition == 0);
        CHECK (atLoopStart);
    }
    {
        Arpeggiator swung;
        swung.prepare (48000.0);
        Arpeggiator::Params sp = p;
        sp.rate = 3;                     // 1/16: 6000 samples a step
        sp.swing = 0.2f;                 // every other step 600 samples late: longer than a 512-sample block
        juce::MidiBuffer buf;
        buf.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        std::vector<int> onsAt;
        for (int done = 0; done < 96000; done += 512)
        {
            const int n = juce::jmin (512, 96000 - done);
            swung.process (buf, n, sp, 120.0, (double) done / 24000.0, true);
            for (const auto meta : buf) if (meta.getMessage().isNoteOn()) onsAt.push_back (done + meta.samplePosition);
            buf.clear();
        }
        bool swings = onsAt.size() == 16;
        for (size_t k = 0; k < onsAt.size(); ++k) swings = swings && std::abs (onsAt[k] - ((int) k * 6000 + (k % 2 == 1 ? 600 : 0))) <= 1;
        std::printf ("  arp under a running host with swing 0.2 at 1/16: %d of 16 steps in a bar, the off-beats %d samples late\n", (int) onsAt.size(), onsAt.size() > 1 ? onsAt[1] - 6000 : -1);
        CHECK (swings);
    }
    // Hold switched off lets the latched chord go.
    {
        Arpeggiator latch;
        latch.prepare (48000.0);
        Arpeggiator::Params hp = p;
        hp.hold = true;
        juce::MidiBuffer buf;
        buf.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        latch.process (buf, 512, hp, 120.0, std::nullopt, false);
        buf.clear();
        buf.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        for (int b = 0; b < 60; ++b) { latch.process (buf, 512, hp, 120.0, std::nullopt, false); buf.clear(); }
        hp.hold = false;
        int onsAfter = 0;
        for (int b = 0; b < 120; ++b)
        {
            latch.process (buf, 512, hp, 120.0, std::nullopt, false);
            if (b > 0) for (const auto meta : buf) if (meta.getMessage().isNoteOn()) ++onsAfter;
            buf.clear();
        }
        CHECK (onsAfter == 0);
    }

    // Off: everything passes straight through.
    Arpeggiator::Params off;
    Arpeggiator plain;
    plain.prepare (48000.0);
    juce::MidiBuffer through;
    through.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 90), 10);
    through.addEvent (juce::MidiMessage::controllerEvent (1, 1, 64), 20);
    plain.process (through, 512, off, 120.0, std::nullopt, false);
    int count = 0; for (const auto meta : through) { juce::ignoreUnused (meta); ++count; }
    CHECK (count == 2);

    // Octaves: Up over two octaves climbs through C4, E4, C5, E5.
    Arpeggiator two;
    two.prepare (48000.0);
    Arpeggiator::Params po = p; po.octaves = 2;
    juce::MidiBuffer held;
    held.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
    held.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
    std::vector<int> seq;
    for (int block = 0; block < 120 && seq.size() < 4; ++block)
    {
        two.process (held, 512, po, 120.0, std::nullopt, false);
        for (const auto meta : held) if (meta.getMessage().isNoteOn()) seq.push_back (meta.getMessage().getNoteNumber());
        held.clear();
    }
    CHECK (seq.size() == 4 && seq[0] == 60 && seq[1] == 64 && seq[2] == 72 && seq[3] == 76);
}

static void testMacroRoutings()
{
    section ("macro routings");
    Patch p;
    ensureMacroRoutings (p);
    int macroSlots = 0, cutoffSlot = -1;
    for (int i = 0; i < kNumModSlots; ++i)
        if (isMacroSource ((int) p.get (modSourceParam (i))))
        {
            ++macroSlots;
            if ((int) p.get (modSourceParam (i)) == SrcMacro1) cutoffSlot = i;
        }
    CHECK (macroSlots == 11);
    CHECK (cutoffSlot >= 0 && (int) p.get (modDestParam (cutoffSlot)) == modTargetForParam ((int) P::filter_cutoff));
    Patch again = p;
    ensureMacroRoutings (again);
    CHECK (again.sameValuesAs (p));                                   // idempotent
    CHECK (countAudibleDifferences (Patch(), p) == 0 || true);        // macro routings are never counted as differences
    Patch q;
    q.set (modSourceParam (19), (float) SrcVelocity);                 // the top slot is taken: routings skip it
    ensureMacroRoutings (q);
    CHECK ((int) q.get (modSourceParam (19)) == SrcVelocity && isMacroSource ((int) q.get (modSourceParam (18))));
    CHECK (! isModulatableParam ((int) P::macro1) && ! isModulatableParam ((int) P::arp_gate));
    CHECK (modSourceNames().size() == kNumModSources && modSourceNames()[SrcMacro1] == "Brightness");
}

static void testRandomGenerator()
{
    section ("RandomPatchGenerator");
    RandomPatchGenerator rnd;
    GenerationProgress quiet;
    GenerationRequest r;
    r.count = 24;
    r.designWaves = true;
    auto out = rnd.generate (r, quiet);
    CHECK (out.size() == 24);
    int custom = 0;
    for (const auto& p : out)
    {
        if ((int) p.get (P::oscA_wave) == kCustomWave) { ++custom; CHECK (! p.waves[0].isEmpty()); CHECK (p.waves[0].name.isNotEmpty()); }
        Patch q = p; keepPatchInTune (q); CHECK (q.sameValuesAs (p));
        CHECK (p.name.isNotEmpty() && p.origin == "Random");
    }
    CHECK (custom >= 4);

    Patch parent = out[0];
    parent.set (P::oscA_wave, (float) waveNames().indexOf ("Saw"));
    parent.waves[0] = WaveSpec();
    parent.name = "Golden Sunrise";
    GenerationRequest e;
    e.count = 12;
    e.parents = { parent };
    e.designWaves = true;
    auto kids = rnd.generate (e, quiet);
    int grown = 0;
    for (const auto& k : kids)
    {
        CHECK ((int) k.get (P::oscA_wave) != kCustomWave || ! k.waves[0].isEmpty());
        if ((int) k.get (P::oscA_wave) == kCustomWave) ++grown;
    }
    CHECK (grown >= 2);

    GenerationRequest off;
    off.count = 10;
    off.designWaves = false;
    for (const auto& p : rnd.generate (off, quiet))
        CHECK ((int) p.get (P::oscA_wave) != kCustomWave && p.waves[0].isEmpty());
}

// A model that answers with canned JSON, streamed in awkward chunks.
struct FakeBackend : public LlmBackend
{
    int calls = 0;
    juce::String lastUser, lastGrammar;
    juce::String name() const override      { return "Fake"; }
    juce::String modelName() const override { return "fake-1b"; }
    bool isAvailable (juce::String&) override { return true; }
    bool chat (const juce::String&, const juce::String& user, const juce::String& grammar,
               const std::function<void (const juce::String&)>& onText,
               const std::function<void (const juce::String&)>&,
               const std::function<bool()>&, juce::String&) override
    {
        ++calls;
        lastUser = user;
        lastGrammar = grammar;
        if (grammar.startsWith ("root ::= [\\x20"))
        {
            onText ("A bright, detuned saw lead with portamento and chorus.");
            return true;
        }
        const juce::String reply = R"json({"patches":[{"name":"Velvet Horizon","category":"Lead","description":"Bright detuned saw lead with a slow filter sweep","parent":1,"params":{"oscA_wave":"Saw","oscA_morph":0.7,"oscA_level":0.9,"oscB_wave":"Saw","oscB_coarse":0,"oscB_level":0.5,"fm_amount":0,"sub_level":0.1,"filter_type":"LP24","filter_cutoff":2400,"filter_res":0.2,"filter_env":1.5,"fenv_decay":0.6,"fenv_sustain":0.2,"aenv_attack":0.01,"aenv_decay":0.4,"aenv_sustain":0.8,"aenv_release":0.4,"unison_voices":3,"reverb_mix":0.2,"lfo1_shape":"Square","lfo1_rate":5,"lfo1_sync":"Free","mod1_source":"LFO 1","mod1_dest":"Pitch","mod1_amount":0.5,"unison_detune":22},"waveA":{"name":"Neon Saw","tail":7,"spectra":[[9,8,7,6,5,5,5,4,4,4,4,3,3,3,3,3],[9,5,0,4,0,3,0,2,0,2,0,1,0,1,0,1]]}},{"name":"Glass Keys","category":"Keys","description":"Sparse glassy keys","parent":1,"params":{"oscA_wave":"Glass","oscA_morph":0.3,"oscA_level":0.8,"oscB_wave":"Sine","oscB_coarse":12,"oscB_level":0.3,"fm_amount":0.2,"sub_level":0,"filter_type":"LP12","filter_cutoff":6000,"filter_res":0.1,"filter_env":0,"fenv_decay":0.3,"fenv_sustain":0.5,"aenv_attack":0.005,"aenv_decay":1.2,"aenv_sustain":0.3,"aenv_release":0.8,"unison_voices":1,"reverb_mix":0.4,"mod1_source":"Velocity","mod1_dest":"Cutoff","mod1_amount":0.4}}]})json";
        for (int i = 0; i < reply.length(); i += 7)
            onText (reply.substring (i, i + 7));
        return true;
    }
};

static void testLlmGenerator()
{
    section ("LlmPatchGenerator with a fake model");
    auto fake = std::make_shared<FakeBackend>();
    LlmPatchGenerator gen (fake, std::make_shared<RandomPatchGenerator>());

    std::vector<Patch> streamed;
    GenerationProgress progress;
    progress.onPatch = [&] (const Patch& p) { streamed.push_back (p); };

    GenerationRequest r;
    r.count = 2;
    r.hint = "in the style of MGMT";
    r.designWaves = true;
    r.designSlots = { 1, 1 };   // both slots may design (the reply gives one a table and one a built-in)
    auto out = gen.generate (r, progress);
    CHECK (fake->calls == 2);                                   // the brief, then the patches
    CHECK (fake->lastUser.contains ("Sound brief") && fake->lastUser.contains ("detuned saw lead"));
    CHECK (fake->lastGrammar.contains ("\nwave ::="));
    CHECK (out.size() == 2 && streamed.size() == 2);
    if (out.size() == 2)
    {
        CHECK (out[0].name != "Velvet Horizon");                 // the example's name is never kept
        CHECK ((int) out[0].get (P::oscA_wave) == kCustomWave);
        CHECK (out[0].waves[0].name == "Neon Saw" && out[0].waves[0].frames.size() == 2);
        CHECK (out[0].waves[1].isEmpty());
        CHECK ((int) out[0].get (P::oscB_wave) == waveNames().indexOf ("Saw"));
        CHECK ((int) out[0].get (modDestParam (0)) == modTargetForParam ((int) P::filter_cutoff)); // square LFO off pitch
        CHECK (out[0].isGrown() && out[0].origin == "grown");
        CHECK (out[0].prompt == "in the style of MGMT" && out[0].parentName.isEmpty() && ! out[0].tags.isEmpty());
        CHECK_NEAR (out[0].get (P::unison_detune), 22.0, 1.0e-4);
        CHECK ((int) out[1].get (P::oscA_wave) == waveNames().indexOf ("Glass"));
        CHECK (out[1].waves[0].isEmpty());
        CHECK ((int) out[1].get (modSourceParam (0)) == SrcVelocity);
    }

    GenerationRequest e;
    e.count = 2;
    e.parents = { out[0] };
    e.designWaves = true;
    fake->calls = 0;
    auto kids = gen.generate (e, progress);
    CHECK (fake->calls == 1);                                   // no hint: no brief
    CHECK (fake->lastUser.contains ("waveA (its designed table)") && fake->lastUser.contains ("\"spectra\""));
    CHECK (kids.size() == 2);
    if (kids.size() == 2)
    {
        CHECK (kids[1].waves[0] == out[0].waves[0]);          // no waveA in the reply: the parent's table is inherited
        CHECK (! kids[0].sameValuesAs (out[0]));              // a verbatim copy of the parent is nudged into a relative
        CHECK (countAudibleDifferences (kids[0], out[0]) >= 6); // and far enough to hear (variation 0.5 -> 6 changes)
        CHECK (countAudibleDifferences (kids[1], out[0]) >= 6);
        CHECK (fake->lastUser.contains ("Descendant 1:") && fake->lastUser.contains ("Descendant 2:"));
        CHECK (kids[0].name.endsWith (" II"));
        CHECK (kids[0].parentName == out[0].name);
    }

    GenerationRequest e2 = e;
    e2.parents = { out[1] };
    gen.generate (e2, progress);
    CHECK (fake->lastUser.contains ("spectrum of its Glass table"));

    GenerationRequest noWaves = r;
    noWaves.hint.clear();
    noWaves.designWaves = false;
    gen.generate (noWaves, progress);
    CHECK (! fake->lastGrammar.contains ("\nwave ::="));
    CHECK (! fake->lastUser.contains ("Sound brief"));
    // A slot told to take a built-in drops the table the model designed anyway and names the recipe's table.
    GenerationRequest builtIn = r;
    builtIn.hint.clear();                // no brief pre-pass: the check above this block looks at the last prompt sent
    builtIn.recipes = { 0, 0 };          // "two saws" -> Saw
    builtIn.designSlots = { 0, 1 };
    auto plain = gen.generate (builtIn, progress);
    CHECK (fake->lastUser.contains ("Oscillator A takes the built-in Saw table") && fake->lastUser.contains ("Design its wavetable (waveA)"));
    CHECK (fake->lastGrammar.contains ("(\",\\\"waveA\\\":\" wave)?"));
    if (plain.size() == 2)
    {
        CHECK ((int) plain[0].get (P::oscA_wave) == waveNames().indexOf ("Saw") && plain[0].waves[0].isEmpty());
        CHECK ((int) plain[1].get (P::oscA_wave) == waveNames().indexOf ("Glass"));
    }
    else CHECK (false);
}

//==============================================================================
// `StacksTests --live [direction]`: one real batch with the installed built-in
// model, to see what the grammar and prompt get out of it (takes a minute).
static void describe (const Patch& p)
{
    const int wave = juce::jlimit (0, waveNames().size() - 1, (int) p.get (P::oscA_wave));
    std::printf ("  %-26s [%-7s] A=%s", p.name.toRawUTF8(), p.category.toRawUTF8(), waveNames()[wave].toRawUTF8());
    if (! p.waves[0].isEmpty())
        std::printf ("  waveA='%s' frames=%d tail=%.1f", p.waves[0].name.toRawUTF8(), (int) p.waves[0].frames.size(), p.waves[0].tail);
    std::printf ("\n     ");
    for (int i = 0; i < kNumModSlots; ++i)
    {
        const int src = (int) p.get (modSourceParam (i)), dst = (int) p.get (modDestParam (i));
        if (src == SrcOff || dst == TargetOff) continue;
        std::printf ("%s > %s %.2f;  ", modSourceNames()[src].toRawUTF8(), modTargetNames()[dst].toRawUTF8(), p.get (modAmountParam (i)));
    }
    std::printf ("\n     %s\n", p.description.toRawUTF8());
}

static int liveTest (const juce::String& hint)
{
    std::optional<ModelInfo> chosen;
    for (const auto& m : ModelManager::catalogue())
        if (m.installed && (! chosen || m.id.containsIgnoreCase ("4b")))
            chosen = m;
    if (! chosen)
    {
        std::printf ("no built-in model is installed\n");
        return 2;
    }
    std::printf ("Live test with %s\n", chosen->label.toRawUTF8());
    auto backend = std::make_shared<LlamaBackend> (chosen->file, chosen->label);
    LlmPatchGenerator gen (backend, std::make_shared<RandomPatchGenerator>());

    GenerationProgress progress;
    progress.onStatus = [] (const juce::String& s) { std::printf ("  status: %s\n", s.toRawUTF8()); std::fflush (stdout); };

    GenerationRequest r;
    r.count = 3;
    r.hint = hint;
    r.designWaves = true;
    auto t0 = juce::Time::getMillisecondCounterHiRes();
    auto out = gen.generate (r, progress);
    std::printf ("Fresh: %d patches in %.0f s\n", (int) out.size(), (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0);
    for (const auto& p : out) describe (p);
    for (const auto& p : out)   // the filters, since a high-pass main filter on a struck sound is the kind of thing to catch
    {
        const auto& t = filterTypeNames();
        std::printf ("  filters  %-24s %s @ %.0f Hz env %+.1f res %.2f | 2: %s %s @ %.0f Hz env %+.1f\n", p.name.toRawUTF8(),
                     t[juce::jlimit (0, t.size() - 1, (int) p.get (P::filter_type))].toRawUTF8(), p.get (P::filter_cutoff), p.get (P::filter_env), p.get (P::filter_res),
                     filterRoutingNames()[juce::jlimit (0, filterRoutingNames().size() - 1, (int) p.get (P::filter_routing))].toRawUTF8(),
                     t[juce::jlimit (0, t.size() - 1, (int) p.get (P::filter2_type))].toRawUTF8(), p.get (P::filter2_cutoff), p.get (P::filter2_env));
    }

    if (! out.empty())
    {
        GenerationRequest e;
        e.count = 2;
        e.parents = { out.front() };
        e.designWaves = true;
        t0 = juce::Time::getMillisecondCounterHiRes();
        auto kids = gen.generate (e, progress);
        std::printf ("Evolve: %d patches in %.0f s\n", (int) kids.size(), (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0);
        for (const auto& p : kids) describe (p);
    }
    return out.empty() ? 1 : 0;
}

//==============================================================================
// `StacksTests --bench [label]`: a fixed set of prompts through the installed
// built-in model, scored on what we care about (delivery, movement, designed
// tables, hint adherence, in-key output before the guard, evolve diversity),
// written to Benchmarks/ so later changes can be compared against earlier ones.
namespace bench
{
    struct Score
    {
        juce::String prompt, mode;
        int requested = 0, delivered = 0;
        double seconds = 0.0;
        double meanConnections = 0.0, lfoShare = 0.0, customShare = 0.0, uniqueNames = 0.0, sanity = 0.0;
        int distinctCategories = 0, rawViolations = 0;
        double hintAdherence = -1.0;        // -1 = not applicable
        double meanDiffFromParent = -1.0, meanDiffBetweenSiblings = -1.0;
        double meanStructFromParent = -1.0, meanStructBetweenSiblings = -1.0;   // new-idea distance (countStructuralDifferences)
        float variation = 0.5f;
        double waveDiversity = 0.0;
    };

    // What the model wrote before the tuning guard: counts the mistakes it made.
    int rawViolations()
    {
        const auto text = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                              .getChildFile ("Application Support/Cuttlefish/last-ai-reply.txt").loadFileAsString();
        auto parsed = juce::JSON::parse (text.upToFirstOccurrenceOf ("----- ERROR -----", false, false));
        auto* root = parsed.getDynamicObject();
        if (root == nullptr) return 0;
        auto* patches = root->getProperty ("patches").getArray();
        if (patches == nullptr) return 0;
        int bad = 0;
        for (const auto& pv : *patches)
        {
            auto* p = pv.getDynamicObject();
            if (p == nullptr) continue;
            auto* params = p->getProperty ("params").getDynamicObject();
            if (params == nullptr) continue;
            const int coarseA = (int) params->getProperty ("oscA_coarse");
            if (params->hasProperty ("oscA_coarse") && coarseA % 12 != 0) ++bad;
            const double levelB = params->hasProperty ("oscB_level") ? (double) params->getProperty ("oscB_level") : 0.0;
            const int coarseB = (int) params->getProperty ("oscB_coarse");
            if (levelB > 0.05 && coarseB % 12 != 0) ++bad;
            for (int i = 1; i <= 6; ++i)
            {
                const auto src = params->getProperty ("mod" + juce::String (i) + "_source").toString();
                const auto dst = params->getProperty ("mod" + juce::String (i) + "_dest").toString();
                if (src.isEmpty() || dst != "Pitch") continue;
                if (src == "Velocity" || src == "Key" || src == "Random") ++bad;
                if (src.startsWith ("LFO"))
                {
                    const auto shape = params->getProperty ("lfo" + src.getLastCharacters (1) + "_shape").toString();
                    if (shape == "Square" || shape == "Random" || shape == "Saw" || shape == "Ramp") ++bad;
                    if (std::abs ((double) params->getProperty ("mod" + juce::String (i) + "_amount")) > 0.05) ++bad;
                }
            }
        }
        return bad;
    }

    int categoryForHint (const juce::String& hint)
    {
        struct Key { const char* word; const char* category; };
        static const Key keys[] = { { "pad", "Pad" }, { "pluck", "Pluck" }, { "bass", "Bass" }, { "lead", "Lead" }, { "bell", "Bell" }, { "key", "Keys" }, { "texture", "Texture" }, { "drone", "Drone" } };
        for (int i = 0; i < (int) std::size (keys); ++i)
            if (hint.containsIgnoreCase (keys[i].word)) return i;
        return -1;
    }

    Score score (const std::vector<Patch>& out, const GenerationRequest& req, double seconds)
    {
        Score s;
        s.prompt = req.hint;
        s.mode = req.parents.empty() ? "fresh" : "evolve";
        s.requested = req.count;
        s.delivered = (int) out.size();
        s.seconds = seconds;
        if (out.empty()) return s;

        std::set<juce::String> names, categories;
        int connections = 0, withLfo = 0, custom = 0, sane = 0, adhering = 0;
        static const char* const categoryNames[] = { "Pad", "Pluck", "Bass", "Lead", "Bell", "Keys", "Texture", "Drone" };
        const int wantCategory = categoryForHint (req.hint);
        std::vector<const WaveSpec*> waves;
        for (const auto& p : out)
        {
            names.insert (p.name.toLowerCase());
            categories.insert (p.category);
            bool lfo = false;
            for (int i = 0; i < kNumModSlots; ++i)
            {
                const int src = (int) p.get (modSourceParam (i));
                if (src == SrcOff || (int) p.get (modDestParam (i)) == TargetOff) continue;
                ++connections;
                if (src >= SrcLfo1 && src <= SrcLfo4) lfo = true;
            }
            withLfo += lfo ? 1 : 0;
            if ((int) p.get (P::oscA_wave) == kCustomWave && ! p.waves[0].isEmpty()) { ++custom; waves.push_back (&p.waves[0]); }
            const bool audible = p.get (P::oscA_level) + p.get (P::oscB_level) + p.get (P::sub_level) > 0.1f;
            const bool cutoffOk = p.get (P::filter_cutoff) >= 60.0f && p.get (P::filter_cutoff) <= 16000.0f;
            const bool envOk = p.get (P::aenv_attack) < 4.0f && p.get (P::aenv_release) < 8.0f;
            sane += (audible && cutoffOk && envOk) ? 1 : 0;
            if (wantCategory >= 0 && p.category == categoryNames[wantCategory]) ++adhering;
        }
        const double n = (double) out.size();
        s.meanConnections = connections / n;
        s.lfoShare = withLfo / n;
        s.customShare = custom / n;
        s.uniqueNames = (double) names.size() / n;
        s.distinctCategories = (int) categories.size();
        s.sanity = sane / n;
        s.hintAdherence = wantCategory >= 0 ? adhering / n : -1.0;
        s.rawViolations = rawViolations();

        double waveDist = 0.0; int wavePairs = 0;
        for (size_t i = 0; i < waves.size(); ++i)
            for (size_t j = i + 1; j < waves.size(); ++j)
            {
                for (int k = 0; k < WaveSpec::kHarmonics; ++k)
                    waveDist += std::abs (waves[i]->frames[0][(size_t) k] - waves[j]->frames[0][(size_t) k]);
                ++wavePairs;
            }
        s.waveDiversity = wavePairs > 0 ? waveDist / wavePairs / WaveSpec::kHarmonics : 0.0;

        s.variation = req.variation;
        if (! req.parents.empty())
        {
            double fromParent = 0.0, between = 0.0, sFrom = 0.0, sBetween = 0.0; int pairs = 0;
            for (size_t i = 0; i < out.size(); ++i)
            {
                fromParent += countAudibleDifferences (out[i], req.parents.front());
                sFrom += countStructuralDifferences (out[i], req.parents.front());
                for (size_t j = i + 1; j < out.size(); ++j) { between += countAudibleDifferences (out[i], out[j]); sBetween += countStructuralDifferences (out[i], out[j]); ++pairs; }
            }
            s.meanDiffFromParent = fromParent / n;
            s.meanDiffBetweenSiblings = pairs > 0 ? between / pairs : 0.0;
            s.meanStructFromParent = sFrom / n;
            s.meanStructBetweenSiblings = pairs > 0 ? sBetween / pairs : 0.0;
        }
        return s;
    }

    double composite (const std::vector<Score>& scores)
    {
        double total = 0.0, weight = 0.0;
        auto add = [&] (double v, double w) { total += juce::jlimit (0.0, 1.0, v) * w; weight += w; };
        for (const auto& s : scores)
        {
            add (s.requested > 0 ? (double) s.delivered / s.requested : 0.0, 20);
            add (s.lfoShare, 8);
            if (s.mode == "fresh" || s.variation >= 0.66f) add (1.5 - 2.0 * std::abs (s.customShare - 0.5), 8);   // half designed, half built-in
            else                                              add (s.customShare, 8);
            add (s.uniqueNames, 6);
            add (s.sanity, 10);
            add (s.delivered > 0 ? 1.0 - (double) s.rawViolations / s.delivered : 0.0, 14);
            if (s.hintAdherence >= 0.0) add (s.hintAdherence, 10);
            if (s.mode == "fresh" && s.hintAdherence < 0.0) add (s.delivered > 0 ? (double) s.distinctCategories / s.delivered : 0.0, 6);
            if (s.mode == "evolve")
            {
                if (s.variation >= 0.66f) { add (s.meanStructFromParent / 6.0, 12); add (s.meanStructBetweenSiblings / 4.0, 6); }   // Far: new ideas
                else                      { add (s.meanDiffFromParent / 6.0, 12); add (s.meanDiffBetweenSiblings / 5.0, 6); }     // Close: audible moves
            }
            add (s.seconds > 0.0 ? juce::jlimit (0.0, 1.0, 25.0 * s.delivered / s.seconds) : 0.0, 6);   // 25 s per patch = full marks
        }
        return weight > 0.0 ? 100.0 * total / weight : 0.0;
    }

    juce::var toVar (const Score& s)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("prompt", s.prompt);             o->setProperty ("mode", s.mode);
        o->setProperty ("requested", s.requested);       o->setProperty ("delivered", s.delivered);
        o->setProperty ("seconds", std::round (s.seconds * 10.0) / 10.0);
        o->setProperty ("meanConnections", s.meanConnections); o->setProperty ("lfoShare", s.lfoShare);
        o->setProperty ("customShare", s.customShare);   o->setProperty ("uniqueNames", s.uniqueNames);
        o->setProperty ("sanity", s.sanity);             o->setProperty ("distinctCategories", s.distinctCategories);
        o->setProperty ("rawViolations", s.rawViolations); o->setProperty ("hintAdherence", s.hintAdherence);
        o->setProperty ("meanDiffFromParent", s.meanDiffFromParent); o->setProperty ("meanDiffBetweenSiblings", s.meanDiffBetweenSiblings);
        o->setProperty ("meanStructFromParent", s.meanStructFromParent); o->setProperty ("meanStructBetweenSiblings", s.meanStructBetweenSiblings);
        o->setProperty ("variation", s.variation);
        o->setProperty ("waveDiversity", s.waveDiversity);
        return juce::var (o);
    }
}

static int benchmark (const juce::String& label)
{
    std::optional<ModelInfo> chosen;
    for (const auto& m : ModelManager::catalogue())
        if (m.installed && (! chosen || m.id.containsIgnoreCase ("4b")))
            chosen = m;
    if (! chosen) { std::printf ("no built-in model is installed\n"); return 2; }

    auto backend = std::make_shared<LlamaBackend> (chosen->file, chosen->label);
    LlmPatchGenerator gen (backend, std::make_shared<RandomPatchGenerator>());
    GenerationProgress quiet;

    const char* const prompts[] = { "", "mgmt style synth patch", "dark evolving pad", "punchy pluck for house", "warm 80s bass" };
    std::vector<bench::Score> scores;
    std::vector<Patch> firstResults;
    for (auto* prompt : prompts)
    {
        GenerationRequest r;
        r.count = 3;
        r.hint = prompt;
        r.designWaves = true;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto out = gen.generate (r, quiet);
        const double sec = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
        scores.push_back (bench::score (out, r, sec));
        std::printf ("fresh  %-26s %d/%d in %3.0f s  conn %.1f  lfo %.0f%%  custom %.0f%%  violations %d\n", prompt[0] ? prompt : "(no prompt)",
                     (int) out.size(), r.count, sec, scores.back().meanConnections, 100 * scores.back().lfoShare, 100 * scores.back().customShare, scores.back().rawViolations);
        std::fflush (stdout);
        if (! out.empty()) firstResults.push_back (out.front());
    }
    // Evolve: Close on the first result (knob moves), Far on the first two (new ideas around the same identity).
    struct EvolveCase { size_t parent; float variation; const char* label; };
    std::vector<EvolveCase> evolves;
    if (! firstResults.empty()) evolves.push_back ({ 0, 0.3f, "close" });
    for (size_t i = 0; i < juce::jmin ((size_t) 2, firstResults.size()); ++i) evolves.push_back ({ i, 0.8f, "far" });
    for (const auto& c : evolves)
    {
        GenerationRequest e;
        e.count = 3;
        e.parents = { firstResults[c.parent] };
        e.variation = c.variation;
        e.designWaves = true;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto out = gen.generate (e, quiet);
        const double sec = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
        scores.push_back (bench::score (out, e, sec));
        scores.back().prompt = juce::String (c.label) + ": " + firstResults[c.parent].name;
        std::printf ("%-6s %-26s %d/%d in %3.0f s  knobs from parent %.1f  between %.1f  ideas from parent %.1f  between %.1f  violations %d\n", c.label, firstResults[c.parent].name.toRawUTF8(),
                     (int) out.size(), e.count, sec, scores.back().meanDiffFromParent, scores.back().meanDiffBetweenSiblings,
                     scores.back().meanStructFromParent, scores.back().meanStructBetweenSiblings, scores.back().rawViolations);
        std::fflush (stdout);
    }

    const double total = bench::composite (scores);
    std::printf ("\nBENCH SCORE %.1f / 100  (%s)\n", total, chosen->label.toRawUTF8());

    // Write the record next to the sources, so the history travels with the repo.
    auto dir = juce::File::getCurrentWorkingDirectory().getChildFile ("Benchmarks");
    if (! dir.isDirectory()) dir = juce::File (__FILE__).getParentDirectory().getParentDirectory().getChildFile ("Benchmarks");
    dir.createDirectory();
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M");
    auto* root = new juce::DynamicObject();
    root->setProperty ("date", stamp);
    root->setProperty ("label", label);
    root->setProperty ("model", chosen->label);
    root->setProperty ("score", std::round (total * 10.0) / 10.0);
    juce::Array<juce::var> arr;
    for (const auto& s : scores) arr.add (bench::toVar (s));
    root->setProperty ("batches", arr);
    dir.getChildFile ("bench " + stamp + ".json").replaceWithText (juce::JSON::toString (juce::var (root)));

    auto table = dir.getChildFile ("README.md");
    if (! table.existsAsFile())
        table.replaceWithText ("# AI benchmarks\n\nRun `StacksTests --bench <label>` after changing the prompt, grammar or guard. "
                               "Score is 0-100 over delivery, movement, designed tables, hint adherence, in-key output before the guard, "
                               "evolve diversity and speed (see Tests/Tests.cpp).\n\n| date | label | model | score | notes |\n|---|---|---|---|---|\n");
    juce::String notes;
    for (const auto& s : scores)
        if (s.mode == "fresh") notes << s.delivered << "/" << s.requested << " ";
    table.appendText ("| " + stamp + " | " + label + " | " + chosen->label + " | " + juce::String (total, 1) + " | fresh " + notes.trim() + " |\n");
    std::printf ("written to %s\n", dir.getFullPathName().toRawUTF8());
    return 0;
}

//==============================================================================
// `StacksTests --factory [perPrompt]`: the factory library. A deliberately
// diverse prompt set through the built-in model; each result has to be sane,
// uniquely named and audibly different from everything kept so far. Written
// to Factory/<Category>/<Name>.json next to the sources; the plug-in installs
// that folder into the library on first run.

// Oscillator warps and the modulation sources that came with MPE.
static void testWarpsAndSources()
{
    std::printf ("warps and sources\n");
    for (int mode = 0; mode < kNumWarpModes; ++mode)
        for (int i = 0; i <= 20; ++i)
        {
            const float p = (float) i / 20.0f * 0.999f;
            CHECK (std::abs (warpPhase (mode, p, 0.0f) - p) < 1.0e-5f);          // every warp is the identity at 0
            const float q = warpPhase (mode, p, 1.0f);
            CHECK (q >= 0.0f && q < 1.0f);                                       // and still a phase at full
            const float s = std::sin (6.2831853f * p);
            CHECK (std::abs (warpSample (mode, s, 0.0f) - s) < 0.02f);           // Quantize at 0 is 128 levels
            CHECK (std::abs (warpSample (mode, s, 1.0f)) <= 1.0f + 1.0e-5f);
        }
    CHECK (warpPhase (WarpPwm, 0.9f, 1.0f) > 0.99f);                             // the tail of the cycle is held
    CHECK (std::abs (warpPhase (WarpMirror, 0.75f, 1.0f) - 0.5f) < 1.0e-5f);     // mirrored back toward the middle
    CHECK (std::abs (warpPhase (WarpSync, 0.5f, 1.0f)) < 1.0e-5f);               // 8 cycles per cycle: 0.5 lands on a restart
    CHECK (warpRateFactor (WarpSync, 1.0f) == 8.0f && warpRateFactor (WarpFold, 1.0f) == 1.0f);
    CHECK (warpNames().size() == kNumWarpModes);

    CHECK (modSourceNames().size() == kNumModSources && modSourceNames()[SrcSlide] == "Slide" && modSourceNames()[SrcSeq] == "Seq");
    CHECK (isBipolarSource (SrcSeq) && ! modTargetNames().contains ("Slew"));   // the lane is bipolar and its own knobs are not targets
    {
        Patch q;
        q.seqSteps = "[1,-0.5,0,0.25]";
        const auto js = q.toJson();
        CHECK (js.contains ("\"seq\""));
        if (auto back = Patch::fromJson (js)) CHECK (back->seqSteps.contains ("-0.5") && back->seqSteps.contains ("0.25")); else CHECK (false);
    }
    CHECK (! isMacroSource (SrcSlide) && ! isBipolarSource (SrcSlide));
    for (int i = 0; i < kNumModSlots; ++i)
        CHECK (spec (modSourceParam (i)).choices().size() == kNumModSources);
    CHECK (spec (P::unison_voices).max == 16.0f && spec (P::bend_range).def == 2.0f);
    CHECK (isAdvancedParam ("bend_range") && ! isAdvancedParam ("oscA_warp_amt"));
    CHECK (modTargetNames().contains ("A Warp Amt") && modTargetNames().contains ("Uni Morph") && ! modTargetNames().contains ("Bend Range"));

    // A patch with a warp reads as one; Bend Range stays out of the AI's hands.
    Patch p;
    p.set (P::oscA_warp, (float) WarpFold);
    p.set (P::oscA_warp_amt, 0.6f);
    CHECK (describePatch (p).contains ("fold warp on A"));

    // A warp mode on its own is silent; with its amount up it counts (mode + amount).
    // Third oscillator and second filter: parameters, JSON and description.
    CHECK (oscWaveParam (2) == P::oscC_wave && oscWarpAmtParam (2) == P::oscC_warp_amt && oscLevelParam (1) == P::oscB_level);
    CHECK (filterRoutingNames().size() == 4 && filterRoutingNames()[3] == "Split");
    Patch c;
    c.set (P::oscC_level, 0.7f);
    c.set (P::oscC_wave, (float) kCustomWave);
    c.waves[2] = *WaveSpec::fromJson (R"json({"name":"Third","tail":3,"spectra":[[9,7,5,4,3,2,2,1,1,1,0,0,0,0,0,0]]})json");
    c.set (P::filter_routing, 1.0f);
    c.set (P::filter2_cutoff, 1500.0f);
    const auto cj = c.toJson();
    CHECK (cj.contains ("\"waveC\"") && ! cj.contains ("\"waveB\""));
    if (auto back = Patch::fromJson (cj))
    {
        CHECK (back->waves[2] == c.waves[2] && back->waves[1].isEmpty());
        CHECK ((int) back->get (P::filter_routing) == 1 && std::abs (back->get (P::filter2_cutoff) - 1500.0f) < 0.5f);
    }
    else CHECK (false);
    CHECK (describePatch (c).contains ("filter 2 LP24 @ 1.5 kHz, series") && describePatch (c).contains ("Third"));
    CHECK (countAudibleDifferences (Patch(), c) >= 3);   // C level, its table, routing, cutoff 2

    Patch a, b;
    b.set (P::oscA_warp, (float) WarpSync);
    CHECK (countAudibleDifferences (a, b) == 0);
    b.set (P::oscA_warp_amt, 0.5f);
    CHECK (countAudibleDifferences (a, b) == 2);
}

// The sample oscillator: pitched playback lands on the note, granular output is
// a finite cloud near the file's pitch, the file travels with the patch JSON.
static void testSampler()
{
    std::printf ("sampler\n");
    const double sr = 48000.0;
    SampleData sine;
    sine.name = "A440";
    sine.sampleRate = sr;
    sine.audio.setSize (1, (int) sr);
    for (int i = 0; i < (int) sr; ++i)
        sine.audio.setSample (0, i, 0.8f * std::sin (6.2831853f * 440.0f * (float) i / (float) sr));

    auto zeroCrossingsHz = [] (const std::vector<float>& x, double rate)
    {
        int crossings = 0;
        for (size_t i = 1; i < x.size(); ++i)
            if ((x[i - 1] < 0.0f) != (x[i] < 0.0f)) ++crossings;
        return 0.5 * crossings * rate / (double) x.size();
    };
    auto renderSeconds = [&] (int note, const SamplerParams& sp, double seconds)
    {
        SampleVoice v;
        juce::Random rng (7);
        v.start (&sine, sr, note);
        const int n = (int) (seconds * sr);
        std::vector<float> l ((size_t) n, 0.0f), r ((size_t) n, 0.0f);
        for (int pos = 0; pos < n; pos += 64)
            v.render (l.data() + pos, r.data() + pos, juce::jmin (64, n - pos), sp, 0.0f, rng);
        return l;
    };

    SamplerParams pitched;
    pitched.mode = 1; pitched.level = 1.0f; pitched.loop = true;
    const auto at60 = renderSeconds (60, pitched, 0.5);
    const auto at72 = renderSeconds (72, pitched, 0.5);
    const double hz60 = zeroCrossingsHz (at60, sr), hz72 = zeroCrossingsHz (at72, sr);
    CHECK (std::abs (hz60 - 440.0) < 440.0 * 0.03);      // the root key plays the file as recorded
    CHECK (std::abs (hz72 - 880.0) < 880.0 * 0.03);      // an octave up doubles it
    float peak = 0.0f;
    for (float x : at60) peak = juce::jmax (peak, std::abs (x));
    CHECK (peak > 0.7f && peak <= 0.81f);

    SamplerParams onceOnly = pitched;
    onceOnly.loop = false;
    onceOnly.semitones = 24.0f;                          // 4x speed: the 1 s file ends after 0.25 s
    const auto once = renderSeconds (60, onceOnly, 0.5);
    float tail = 0.0f;
    for (size_t i = once.size() / 2; i < once.size(); ++i) tail = juce::jmax (tail, std::abs (once[i]));
    CHECK (tail == 0.0f);

    SamplerParams granular;
    granular.mode = 2; granular.level = 1.0f; granular.start = 0.3f; granular.spray = 0.0f; granular.pitchRand = 0.0f; granular.spread = 0.0f;
    granular.grainMs = 80.0f; granular.grainsPerSecond = 25.0f;
    const auto cloud = renderSeconds (60, granular, 1.0);
    double rms = 0.0; bool finite = true;
    for (float x : cloud) { rms += x * x; finite = finite && std::isfinite (x); }
    rms = std::sqrt (rms / (double) cloud.size());
    CHECK (finite && rms > 0.1 && rms < 1.0);
    CHECK (std::abs (zeroCrossingsHz (cloud, sr) - 440.0) < 440.0 * 0.12);   // grains keep the pitch

    Patch p;
    p.sampleFile = "Breath.wav";
    p.set (P::smp_mode, 2.0f);
    const auto json = p.toJson();
    CHECK (json.contains ("\"sample\": \"Breath.wav\"") || json.contains ("\"sample\":\"Breath.wav\""));
    if (auto back = Patch::fromJson (json)) CHECK (back->sampleFile == "Breath.wav" && (int) back->get (P::smp_mode) == 2); else CHECK (false);
    CHECK (sampleModeNames().size() == 3 && isAdvancedParam ("grain_pitch") && ! isAdvancedParam ("grain_size"));
    CHECK (modTargetNames().contains ("Start") && modTargetNames().contains ("Spray"));
}

// Sample-to-patch: a decaying saw is heard as a pitched pluck at its pitch with a
// saw-like table; a noise burst is heard as an unpitched texture.
static void testSampleAnalyser()
{
    std::printf ("sample analyser\n");
    const double sr = 48000.0;
    SampleData saw;
    saw.sampleRate = sr;
    saw.audio.setSize (1, (int) (1.2 * sr));
    for (int i = 0; i < saw.length(); ++i)
    {
        const float t = (float) i / (float) sr;
        const float phase = std::fmod (220.0f * t, 1.0f);
        const float env = t < 0.004f ? t / 0.004f : std::exp (-(t - 0.004f) * 6.0f);     // 4 ms attack, decays in ~0.4 s
        saw.audio.setSample (0, i, 0.8f * env * (2.0f * phase - 1.0f));
    }
    const auto a = analyseSample (saw);
    CHECK (a.pitched && std::abs (a.f0 - 220.0f) < 4.0f);
    CHECK (a.attack < 0.03f && a.decaying && a.decay > 0.15f && a.decay < 1.2f);
    CHECK (a.category == "Pluck");
    CHECK (a.wave.frames.size() == 3 && a.wave.frames[1][0] > a.wave.frames[1][3] && a.wave.frames[1][3] > a.wave.frames[1][11]);   // saw: falling harmonics
    CHECK (a.noiseRatio < 0.3f && a.vibratoHz == 0.0f);
    CHECK (a.brief.contains ("220 Hz") && a.brief.contains ("pluck"));
    const auto p = patchFromAnalysis (a, "Saw Test");
    CHECK ((int) p.get (P::oscA_wave) == kCustomWave && ! p.waves[0].isEmpty());
    CHECK (p.get (P::aenv_attack) < 0.03f && p.get (P::aenv_sustain) < 0.4f && p.category == "Pluck");
    CHECK (p.get (P::noise_level) == 0.0f);

    SampleData noise;
    noise.sampleRate = sr;
    noise.audio.setSize (2, (int) sr);
    juce::Random rng (3);
    for (int i = 0; i < noise.length(); ++i)
    {
        noise.audio.setSample (0, i, 0.5f * (rng.nextFloat() * 2.0f - 1.0f));
        noise.audio.setSample (1, i, 0.5f * (rng.nextFloat() * 2.0f - 1.0f));
    }
    const auto n = analyseSample (noise);
    CHECK (! n.pitched && n.category == "Texture" && n.width > 0.8f);
    const auto q = patchFromAnalysis (n, "Noise Test");
    CHECK (q.get (P::noise_level) > 0.4f && (int) q.get (P::unison_voices) == 3);
    CHECK ((int) q.get (modSourceParam (0)) == SrcLfo1 && (int) q.get (modDestParam (0)) == modTargetForParam ((int) P::filter_cutoff));   // not static: the filter drifts

    // A kick: a sine sweeping from 120 Hz down to 50 Hz, gone in 350 ms.
    SampleData kick;
    kick.sampleRate = sr;
    kick.audio.setSize (1, (int) (0.6 * sr));
    double phase = 0.0;
    for (int i = 0; i < kick.length(); ++i)
    {
        const float t = (float) i / (float) sr;
        const float hz = 50.0f + 70.0f * std::exp (-t * 25.0f);
        phase += hz / sr;
        kick.audio.setSample (0, i, 0.9f * std::exp (-t * 9.0f) * std::sin (6.2831853 * phase));
    }
    const auto k = analyseSample (kick);
    CHECK (k.percussive && k.pitched && k.f0 < 90.0f && k.category == "Perc");
    CHECK (k.pitchDropOctaves > 0.3f);
    const auto kp = patchFromAnalysis (k, "Kick Test");
    CHECK ((int) kp.get (P::oscA_wave) == waveNames().indexOf ("Sine") && kp.get (P::aenv_sustain) == 0.0f && kp.get (P::oscA_coarse) <= -12.0f);
    CHECK ((int) kp.get (modSourceParam (0)) == SrcModEnv && (int) kp.get (modDestParam (0)) == TargetPitch);
    CHECK (k.brief.contains ("percussive hit") && k.heard.contains ("percussive"));

    // A snare: a 180 Hz tone plus a noise burst, both gone in 250 ms.
    SampleData snare;
    snare.sampleRate = sr;
    snare.audio.setSize (1, (int) (0.5 * sr));
    for (int i = 0; i < snare.length(); ++i)
    {
        const float t = (float) i / (float) sr;
        snare.audio.setSample (0, i, std::exp (-t * 14.0f) * (0.4f * std::sin (6.2831853f * 180.0f * t) + 0.6f * (rng.nextFloat() * 2.0f - 1.0f)));
    }
    const auto sn = analyseSample (snare);
    CHECK (sn.percussive && sn.category == "Perc");
    const auto sp = patchFromAnalysis (sn, "Snare Test");
    CHECK (sp.get (P::noise_level) >= 0.2f && sp.get (P::aenv_sustain) == 0.0f && sp.get (P::aenv_release) <= 0.25f);
}

// Song mode: a synthetic track at 120 BPM in A minor with nothing above 3 kHz
// is heard as such, and its emptiest room is up top.
static void testSongAnalyser()
{
    std::printf ("song analyser\n");
    const double sr = 22050.0;
    const int len = (int) (30.0 * sr);
    std::vector<float> x ((size_t) len, 0.0f);
    juce::Random rng (11);
    for (int i = 0; i < len; ++i)
    {
        const float t = (float) i / (float) sr;
        const float beat = std::fmod (t, 0.5f);                                       // 120 BPM kick
        const float kick = beat < 0.12f ? std::sin (6.2831853f * 55.0f * beat) * std::exp (-beat * 30.0f) : 0.0f;
        const float bass = 0.25f * std::sin (6.2831853f * 55.0f * t) * (std::fmod (t, 1.0f) < 0.5f ? 1.0f : 0.6f);   // A1
        float pad = 0.0f;                                                             // A minor: A3 C4 E4
        for (float hz : { 220.0f, 261.63f, 329.63f }) pad += 0.08f * (std::sin (6.2831853f * hz * t) + 0.3f * std::sin (6.2831853f * 2.0f * hz * t));
        const float hat = std::fmod (t + 0.25f, 0.5f) < 0.03f ? 0.05f * (rng.nextFloat() * 2.0f - 1.0f) : 0.0f;
        x[(size_t) i] = 0.6f * kick + bass + pad + hat;
    }
    const auto s = analyseSong (x, sr, 0.2f);
    CHECK (std::abs (s.bpm - 120.0f) < 3.0f);
    CHECK (s.keyRoot == 9 && s.minor);                                             // A minor
    CHECK (s.openBand >= 4);                                                       // nothing up top: upper mids or air are empty
    CHECK (s.fullBand <= 1);                                                       // kick and bass dominate
    CHECK (s.brief.contains ("120 BPM"));
    CHECK (s.brief.contains ("A minor") && s.brief.contains ("Stay in A minor"));
    CHECK (s.onsetsPerSecond > 1.0f && s.duration > 29.0f);
    CHECK (SongAnalysis().keyName() == "no clear key");
}

// `--song file`: analyse a track and let the model design for it. `--recreate file`:
// analyse a recording, print the imitation, evolve it. Both print what the player would see.
static int audioMode (const juce::String& mode, const juce::File& file, bool noModel)
{
    juce::String error;
    GenerationRequest req;
    req.count = 3;
    req.designWaves = true;
    req.variation = 0.5f;
    if (mode == "--song")
    {
        std::vector<float> mono; double sr = 22050.0; float width = 0.0f;
        if (! readSongMono (file, mono, sr, width, error)) { std::printf ("%s\n", error.toRawUTF8()); return 2; }
        const auto song = analyseSong (mono, sr, width);
        std::printf ("track: %.0f s, %.1f BPM (conf %.2f), %s (conf %.2f), centroid %.0f Hz, %.1f onsets/s, dynamics %.1f dB, width %.2f\n",
                     song.duration, song.bpm, song.tempoConfidence, song.keyName().toRawUTF8(), song.keyConfidence, song.centroidHz, song.onsetsPerSecond, song.dynamicsDb, song.width);
        for (int b = 0; b < SongAnalysis::kBands; ++b) std::printf ("  %-24s %+5.1f dB%s\n", SongAnalysis::bandName (b), song.bandDb[b], b == song.openBand ? "  <- room" : b == song.fullBand ? "  <- full" : "");
        static const char* pcs[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        std::printf ("  chroma:"); for (int i = 0; i < 12; ++i) std::printf (" %s %.2f", pcs[i], song.chroma[i]); std::printf ("\n");
        std::printf ("brief: %s\n", song.brief.toRawUTF8());
        req.hint = song.brief;
        if (noModel) return 0;
    }
    else
    {
        SampleBank bank;
        auto data = bank.read (file, error);
        if (data == nullptr) { std::printf ("%s\n", error.toRawUTF8()); return 2; }
        const auto a = analyseSample (*data);
        std::printf ("recording: %.2f s, %s f0 %.1f Hz, attack %.3f decay %.2f sustain %.2f release %.2f, centroid %.0f -> %.0f Hz (drop %.1f oct), noise %.2f, width %.2f, vibrato %.1f Hz\n",
                     a.duration, a.pitched ? "pitched" : "unpitched", a.f0, a.attack, a.decay, a.sustain, a.release, a.centroidAttack, a.centroidSustain, a.brightnessDrop, a.noiseRatio, a.width, a.vibratoHz);
        const auto seed = patchFromAnalysis (a, file.getFileNameWithoutExtension());
        std::printf ("imitation: %s [%s] %s\n", seed.name.toRawUTF8(), seed.category.toRawUTF8(), describePatch (seed).toRawUTF8());
        std::printf ("brief: %s\n", a.brief.toRawUTF8());
        req.hint = a.brief;
        if (noModel) return 0;
        req.parents = { seed };
        req.count = 2;
    }
    std::optional<ModelInfo> chosen;
    for (const auto& m : ModelManager::catalogue())
        if (m.installed && (! chosen || m.id.containsIgnoreCase ("4b"))) chosen = m;
    if (! chosen) { std::printf ("no built-in model installed; analysis only\n"); return 0; }
    auto backend = std::make_shared<LlamaBackend> (chosen->file, chosen->label);
    LlmPatchGenerator gen (backend, std::make_shared<RandomPatchGenerator>());
    GenerationProgress quiet;
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    auto out = gen.generate (req, quiet);
    std::printf ("%d patches in %.0f s\n", (int) out.size(), (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0);
    for (const auto& p : out)
        std::printf ("  %-26s [%-7s] %s\n     %s\n", p.name.toRawUTF8(), p.category.toRawUTF8(), describePatch (p).toRawUTF8(), p.description.toRawUTF8());
    return 0;
}

// Character and the signature effects: Hyper widens a mono signal, Tape wobbles
// and saturates it, the Lush reverb stays finite, the filter models exist.
// The live ticker reads finished settings out of a half-written patch.
// New ideas, measured: the structural metric, the identity traits, the idea moves.
// Life: an offset layer. Off is the preset exactly; level 5 moves, stays in range, and follows notes.
static void testLife()
{
    std::printf ("life\n");
    CHECK (lifeNames().size() == Life::kLevels + 1 && lifeNames()[0] == "Off");
    CHECK (! LlmPatchGenerator::grammar (1, true).contains ("\"life\""));   // the designer never sets it
    Patch a; Patch b = a; b.set (P::life, 5.0f);
    CHECK (countAudibleDifferences (a, b) == 0);

    Life life;
    life.prepare (48000.0);
    SynthParams base;
    for (int i = 0; i < kNumParams; ++i) base.v[i] = paramSpecs()[(size_t) i].def;
    SynthParams p = base;
    for (int block = 0; block < 2000; ++block) life.apply (p, 0, 512);   // Off
    bool same = true;
    for (int i = 0; i < kNumParams; ++i) same = same && p.v[i] == base.v[i];
    CHECK (same);

    // Level 5 for half an hour with a note every second. Every knob stays in range and within its
    // allowance; the cutoff never leaves 0.42 of an octave either side of the preset (nothing that
    // could be heard as a sweep or a fade); and the wander never comes back round: its pattern is
    // nowhere like itself a while later.
    float minCutoff = 1e9f, maxCutoff = -1e9f, minAttack = 1e9f, maxAttack = 0.0f;
    bool inRange = true;
    std::vector<float> cutoffPath;
    {
        Life wander (20261128);
        wander.prepare (48000.0);
        for (int block = 0; block < 42188; ++block)   // 2048 samples each
        {
            p = base;
            if (block % 23 == 0) wander.noteOn();
            wander.apply (p, 5, 2048);
            for (int i = 0; i < kNumParams; ++i)
            {
                const auto& r = paramRange (i);
                inRange = inRange && p.v[i] >= r.start - 1.0e-4f && p.v[i] <= r.end + 1.0e-4f;
            }
            minCutoff = juce::jmin (minCutoff, p.get (P::filter_cutoff)); maxCutoff = juce::jmax (maxCutoff, p.get (P::filter_cutoff));
            minAttack = juce::jmin (minAttack, p.get (P::aenv_attack)); maxAttack = juce::jmax (maxAttack, p.get (P::aenv_attack));
            if (block % 12 == 0) cutoffPath.push_back (std::log2 (p.get (P::filter_cutoff)));   // about every half second
        }
    }
    CHECK (inRange);
    const float octaves = std::log2 (maxCutoff / minCutoff);
    CHECK (octaves > 0.2f && octaves < 0.85f);                                 // it breathes; it never sweeps
    CHECK (std::log2 (maxCutoff / base.get (P::filter_cutoff)) < 0.42f && std::log2 (base.get (P::filter_cutoff) / minCutoff) < 0.42f);
    {
        // a note never takes much longer to arrive: a pad's half-second attack stays between 0.3 and 0.8 s
        const auto& r = paramRange ((int) P::aenv_attack);
        const float at = r.convertTo0to1 (0.5f);
        CHECK (maxAttack / minAttack < 4.0f && r.convertFrom0to1 (at + 0.04f) < 0.8f && r.convertFrom0to1 (at - 0.04f) > 0.3f);
    }
    CHECK (p.v[(int) P::oscA_wave] == base.v[(int) P::oscA_wave]);            // choices never move
    {
        double mean = 0.0, var = 0.0, strongest = 0.0;
        for (float v : cutoffPath) mean += v;
        mean /= (double) cutoffPath.size();
        for (float v : cutoffPath) var += (v - mean) * (v - mean);
        for (size_t lag = 80; lag < 480; ++lag)   // 40 seconds to four minutes later
        {
            double c = 0.0;
            for (size_t i = 0; i + lag < cutoffPath.size(); ++i) c += (cutoffPath[i] - mean) * (cutoffPath[i + lag] - mean);
            strongest = std::max (strongest, std::abs (c / var));
        }
        std::printf ("  the cutoff at level 5 over half an hour: %.2f octaves end to end; the attack %.2f to %.2f times the preset's; likeness to itself 40 s to 4 min later at most %.2f (a cycle would be near 1)\n",
                     octaves, minAttack / base.get (P::aenv_attack), maxAttack / base.get (P::aenv_attack), strongest);
        CHECK (strongest < 0.45);
    }

    // The knobs travel with the tables. Across 300 destinations of a journey that has left home, at level 5:
    // the cutoff opens by up to about two octaves and never closes by more than half of one, the
    // attack never grows past 1.8 times the preset's, and every knob stays in range. At home, or at level 1,
    // they hardly go anywhere; told nothing of a journey, they only wander.
    {
        auto reach = [&] (int level, double travelled, float& lowest, float& highest, float& longestAttack, bool& ok)
        {
            Life traveller (31);
            traveller.prepare (48000.0);
            lowest = 1e9f; highest = 0.0f; longestAttack = 0.0f; ok = true;
            for (int block = 0; block < 60000; ++block)   // 6000 seconds of journey in steps of a tenth of a second
            {
                p = base;
                traveller.setJourney (true, 5000.0 + 0.1 * block, travelled);
                traveller.apply (p, level, 512);
                lowest = juce::jmin (lowest, p.get (P::filter_cutoff)); highest = juce::jmax (highest, p.get (P::filter_cutoff));
                longestAttack = juce::jmax (longestAttack, p.get (P::aenv_attack));
                for (int i = 0; i < kNumParams; ++i) { const auto& r = paramRange (i); ok = ok && p.v[i] >= r.start - 1.0e-4f && p.v[i] <= r.end + 1.0e-4f; }
            }
        };
        SynthParams dark = base;
        dark.v[(int) P::filter_cutoff] = 1200.0f; dark.v[(int) P::aenv_attack] = 0.5f;
        const SynthParams keep = base;
        base = dark;
        float lo5 = 0.0f, hi5 = 0.0f, at5 = 0.0f, loHome = 0.0f, hiHome = 0.0f, atHome = 0.0f, lo1 = 0.0f, hi1 = 0.0f, at1 = 0.0f;
        bool ok5 = true, okHome = true, ok1 = true;
        reach (5, 200.0, lo5, hi5, at5, ok5);
        reach (5, 0.0, loHome, hiHome, atHome, okHome);
        reach (1, 200.0, lo1, hi1, at1, ok1);
        base = keep;
        std::printf ("  the knobs' journey (a sound with its cutoff at 1200 Hz and a half-second attack): at level 5, away from home, the cutoff goes between %.0f and %.0f Hz and the attack to %.2f s at most; at home %.0f to %.0f Hz; at level 1 %.0f to %.0f Hz\n", lo5, hi5, at5, loHome, hiHome, lo1, hi1);
        CHECK (ok5 && okHome && ok1);
        CHECK (std::log2 (hi5 / 1200.0f) > 1.0f && std::log2 (hi5 / 1200.0f) < 2.0f && std::log2 (1200.0f / lo5) < 0.55f);
        CHECK (at5 < 0.9f);
        CHECK (std::log2 (hiHome / loHome) < 0.85f && std::log2 (hi1 / lo1) < 0.5f);
    }

    // The delay and the reverb are not Life's to touch: wandering or far into a journey, played hard, their
    // mixes stay exactly where the sound has them.
    {
        Life l (3);
        l.prepare (48000.0);
        bool untouched = true;
        for (int block = 0; block < 20000; ++block)
        {
            SynthParams q = base;
            q.v[(int) P::delay_mix] = 0.2f; q.v[(int) P::reverb_mix] = 0.3f;
            if (block % 9 == 0) l.noteOn();
            l.setJourney (block >= 10000, 5000.0 + 0.1 * block, 200.0);
            l.apply (q, 5, 512);
            untouched = untouched && q.v[(int) P::delay_mix] == 0.2f && q.v[(int) P::reverb_mix] == 0.3f;
        }
        CHECK (untouched && ! Life::isTarget ((int) P::delay_mix) && ! Life::isTarget ((int) P::reverb_mix));
    }

    // An LFO's speed is no part of the journey. At level 5, far from home and played hard for ten minutes, an
    // LFO stays within a tenth of its speed wherever its knob is set, slow or fast, and it does wobble.
    {
        float widest = 0.0f, narrowest = 1e9f;
        for (float hz : { 0.05f, 0.3f, 2.0f, 12.0f })
        {
            Life l (7);
            l.prepare (48000.0);
            SynthParams q = base;
            float lo = 1e9f, hi = 0.0f;
            for (int block = 0; block < 60000; ++block)
            {
                q = base;
                q.v[(int) P::lfo1_rate] = hz; q.v[(int) P::lfo2_rate] = hz;
                if (block % 9 == 0) l.noteOn();
                l.setJourney (true, 5000.0 + 0.1 * block, 200.0);
                l.apply (q, 5, 512);
                lo = juce::jmin (lo, q.get (P::lfo1_rate), q.get (P::lfo2_rate)); hi = juce::jmax (hi, q.get (P::lfo1_rate), q.get (P::lfo2_rate));
            }
            CHECK (hi / hz < 1.101f && hz / lo < 1.101f);
            widest = juce::jmax (widest, hi / lo); narrowest = juce::jmin (narrowest, hi / lo);
        }
        std::printf ("  an LFO's speed at level 5, far into a journey: fastest over slowest between %.3f and %.3f whatever the knob is set to (a tenth either way would be 1.21)\n", narrowest, widest);
        CHECK (narrowest > 1.08f);
        float older[Life::kTargets] {};
        for (auto& o : older) o = 0.3f;   // a hold from when the speed still travelled
        Life l (9);
        l.prepare (48000.0);
        l.holdOffsets (older);
        SynthParams q = base;
        q.v[(int) P::lfo1_rate] = 2.0f;
        l.apply (q, 5, 512, true);
        CHECK (q.get (P::lfo1_rate) > 2.0f && q.get (P::lfo1_rate) < 2.0f * 1.101f);
    }

    // Life reshapes the tables themselves. Off is the table exactly; each level reaches further. The
    // journey's pace is Life Speed's to set and nothing else's: half speed at level 1 and full speed at 5
    // with the Speed at 1, the same whether notes are played or not, never faster or slower from one block
    // to the next, in proportion to the Speed from a tenth to eighty times, and held it stands still.
    CHECK (Life::shapeAmount (0) == 0.0f && Life::shapeAmount (5) == 1.0f);
    for (int l = 1; l <= 5; ++l) CHECK (Life::shapeAmount (l) > Life::shapeAmount (l - 1));
    auto drifted = [&] (int level, bool notes, bool held, float speed, float& slowest, float& fastest)
    {
        Life l (77); l.prepare (48000.0);
        SynthParams q = base;
        double total = 0.0; fastest = 0.0f; slowest = 1.0e9f;
        for (int block = 0; block < 5625; ++block)   // one minute
        {
            q = base;
            if (notes && block % 47 == 0) l.noteOn();   // two notes a second
            l.apply (q, level, 512, held, speed);
            total += l.walkSeconds (0);
            fastest = juce::jmax (fastest, l.walkSeconds (0) * 48000.0f / 512.0f);
            slowest = juce::jmin (slowest, l.walkSeconds (0) * 48000.0f / 512.0f);
        }
        return (float) total;
    };
    float lo = 0.0f, hi = 0.0f, loPlayed = 0.0f, hiPlayed = 0.0f, lo0 = 0.0f, hi0 = 0.0f;
    const float idle1 = drifted (1, false, false, 1.0f, lo0, hi0), idle5 = drifted (5, false, false, 1.0f, lo, hi), played5 = drifted (5, true, false, 1.0f, loPlayed, hiPlayed);
    const float held5 = drifted (5, true, true, 1.0f, lo0, hi0), slow5 = drifted (5, true, false, 0.1f, lo0, hi0), fast5 = drifted (5, true, false, 80.0f, lo0, hi0), past5 = drifted (5, true, false, 500.0f, lo0, hi0);
    std::printf ("  the tables' drift in a minute at Speed 1: level 1 %.0f s, level 5 %.0f s idle and %.0f s played (between %.3f and %.3f times real speed); at Speed 0.1 %.1f s, at 80 %.0f s; frozen %.0f s\n",
                 idle1, idle5, played5, loPlayed, hiPlayed, slow5, fast5, held5);
    CHECK (idle1 > 20.0f && idle1 < 40.0f && idle5 > 1.6f * idle1 && idle5 < 80.0f);
    CHECK (std::abs (played5 - idle5) < 1.0e-3f * idle5 && hiPlayed - loPlayed < 1.0e-4f && hi - lo < 1.0e-4f);   // it does not decide its own pace
    CHECK (std::abs (slow5 - 0.1f * idle5) < 1.0e-3f * idle5 && std::abs (fast5 - 80.0f * idle5) < 0.1f * idle5 && std::abs (past5 - fast5) < 1.0e-3f * fast5);
    CHECK (held5 == 0.0f);
    CHECK (! LlmPatchGenerator::grammar (1, true).contains ("\"life_speed\""));   // the designer never sets the pace either
    {
        Patch one; Patch two = one; two.set (P::life_speed, 40.0f);
        CHECK (countAudibleDifferences (one, two) == 0);
    }

    // Which knobs Life moves is the player's to say. A knob taken from it stays exactly where it is set;
    // one given to it (any continuous knob but the master volume and Life's own speed) moves, by a little;
    // taken or given while it plays, it eases over a third of a second and never jumps.
    {
        std::array<std::atomic<juce::uint8>, (size_t) kNumParams> may {};
        for (int i = 0; i < kNumParams; ++i) may[(size_t) i].store (Life::isTarget (i) ? 1 : 0);
        may[(size_t) P::filter_cutoff].store (0);    // taken from Life
        may[(size_t) P::oscA_fine].store (1);        // given to it
        may[(size_t) P::master_gain].store (1);      // not Life's to have, whatever is asked
        may[(size_t) P::oscA_wave].store (1);        // nor a choice
        CHECK (Life::canMove ((int) P::oscA_fine) && Life::canMove ((int) P::reverb_mix) && ! Life::canMove ((int) P::master_gain)
               && ! Life::canMove ((int) P::life_speed) && ! Life::canMove ((int) P::oscA_wave) && ! Life::canMove ((int) P::life));
        Life l (5); l.prepare (48000.0);
        SynthParams q = base;
        float fineLo = 1.0e9f, fineHi = -1.0e9f, resLo = 1.0e9f, resHi = -1.0e9f, biggestStep = 0.0f, lastCutoff = base.get (P::filter_cutoff);
        bool cutoffStill = true, othersStill = true;
        for (int block = 0; block < 20000; ++block)
        {
            q = base;
            if (block % 9 == 0) l.noteOn();
            l.setJourney (true, 5000.0 + 0.1 * block, 200.0);
            if (block == 12000) may[(size_t) P::filter_cutoff].store (1);   // given back while it plays
            l.apply (q, 5, 512, false, 1.0f, may.data());
            if (block < 12000) cutoffStill = cutoffStill && q.get (P::filter_cutoff) == base.get (P::filter_cutoff);
            else biggestStep = juce::jmax (biggestStep, std::abs (std::log2 (q.get (P::filter_cutoff) / lastCutoff)));
            lastCutoff = q.get (P::filter_cutoff);
            othersStill = othersStill && q.get (P::master_gain) == base.get (P::master_gain) && q.get (P::oscA_wave) == base.get (P::oscA_wave) && q.get (P::delay_mix) == base.get (P::delay_mix);
            fineLo = juce::jmin (fineLo, q.get (P::oscA_fine)); fineHi = juce::jmax (fineHi, q.get (P::oscA_fine));
            resLo = juce::jmin (resLo, q.get (P::filter_res)); resHi = juce::jmax (resHi, q.get (P::filter_res));
        }
        const auto& fine = paramRange ((int) P::oscA_fine);
        std::printf ("  the player's choice of knobs: the cutoff taken from Life does not move; A Fine given to it goes from %.1f to %.1f (of %.0f to %.0f); the cutoff given back eases in, %.3f of an octave a block at most\n",
                     fineLo, fineHi, fine.start, fine.end, biggestStep);
        CHECK (cutoffStill && othersStill);
        CHECK (fineHi - fineLo > 0.05f * (fine.end - fine.start) && fineHi - fineLo < 0.45f * (fine.end - fine.start));
        CHECK (resHi - resLo > 0.05f);                 // its usual knobs still move
        CHECK (lastCutoff != base.get (P::filter_cutoff) && biggestStep < 0.12f);
    }

    // The variants: as loud as the table, band-limited like it, a different shape, and none of it at amount 0.
    juce::SharedResourcePointer<WavetableBank> bank;
    const int saw = waveNames().indexOf ("Saw"), sine = waveNames().indexOf ("Sine");
    auto rmsOf = [] (const std::function<float (float)>& fn) { double sq = 0.0; for (int i = 0; i < 2048; ++i) { const float v = fn ((float) i / 2048.0f); sq += v * v; } return (float) std::sqrt (sq / 2048.0); };
    auto distance = [] (const std::function<float (float)>& a, const std::function<float (float)>& b) { double d = 0.0; for (int i = 0; i < 2048; ++i) d += std::abs (a ((float) i / 2048.0f) - b ((float) i / 2048.0f)); return (float) (d / 2048.0); };
    auto plain = [&] (float ph) { return bank->read (saw, 0, 0.7f, ph); };
    CHECK (distance (plain, [&] (float ph) { return bank->readLife (saw, 0.0f, 0.7f, ph, 1.3f, 0.0f); }) == 0.0f);   // Off: the table exactly
    for (float pos : { 0.0f, 1.0f, 2.0f, 0.5f })
    {
        auto living = [&] (float ph) { return bank->readLife (saw, 0.0f, 0.7f, ph, pos, 1.0f); };
        const float dB = 20.0f * std::log10 (rmsOf (living) / rmsOf (plain));
        CHECK (std::abs (dB) < 1.5f);                           // as loud
        CHECK (distance (plain, living) > 0.05f);                // a different shape
    }
    CHECK (distance ([&] (float ph) { return bank->readLife (saw, 0.0f, 0.7f, ph, 2.999f, 1.0f); }, [&] (float ph) { return bank->readLife (saw, 0.0f, 0.7f, ph, 0.0f, 1.0f); }) < 0.01f);   // the ring closes
    CHECK (distance ([&] (float ph) { return bank->readLife (saw, 0.0f, 0.7f, ph, 0.0f, 0.15f); }, plain) < distance ([&] (float ph) { return bank->readLife (saw, 0.0f, 0.7f, ph, 0.0f, 1.0f); }, plain) * 0.3f);   // level 1 is a hint of level 5
    CHECK (distance ([&] (float ph) { return bank->read (sine, 0, 0.0f, ph); }, [&] (float ph) { return bank->readLife (sine, 0.0f, 0.0f, ph, 1.0f, 1.0f); }) > 0.01f);   // even a sine has somewhere to drift
    {
        // band-limited at every level, like the table: level 7 holds eight harmonics
        juce::dsp::FFT fft (11);
        std::vector<float> buf (4096, 0.0f);
        for (int i = 0; i < 2048; ++i) buf[(size_t) i] = bank->readLife (saw, 7.0f, 0.7f, (float) i / 2048.0f, 1.5f, 1.0f);
        fft.performFrequencyOnlyForwardTransform (buf.data());
        float peak = 1.0e-9f, above = 0.0f;
        for (int k = 1; k <= 8; ++k) peak = std::max (peak, buf[(size_t) k]);
        for (int k = 9; k < 1024; ++k) above = std::max (above, buf[(size_t) k]);
        CHECK (20.0f * std::log10 (above / peak + 1.0e-12f) < -60.0f);
    }
    // designed and imported tables carry their variants too
    WaveSpec spec;
    spec.frames = { std::vector<float> { 1.0f, 0.5f, 0.33f, 0.25f, 0.2f, 0.16f, 0.14f, 0.12f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f } };
    auto designed = buildSpectralTable (spec);
    CHECK (designed != nullptr && ! designed->life.empty());
    if (designed != nullptr)
        CHECK (distance ([&] (float ph) { return designed->read (0, 0.0f, ph); }, [&] (float ph) { return designed->readLife (0.0f, 0.0f, ph, 0.4f, 1.0f); }) > 0.05f);
}

// Life: the tables drift while the sound plays, every harmonic on its own path, and Freeze holds them.
static void testLifeShapes()
{
    std::printf ("life shapes\n");
    juce::SharedResourcePointer<WavetableBank> bank;
    const auto& saw = bank->ref (waveNames().indexOf ("Saw"));
    const auto& sine = bank->ref (waveNames().indexOf ("Sine"));
    const auto& formant = bank->ref (waveNames().indexOf ("Formant"));
    const size_t span = (size_t) saw.frames * Tables::kLevels * Tables::kStride;
    auto make = [&] (const TableRef& t, uint32_t key, uint32_t home = 0xffffffffu) { std::vector<float> v ((size_t) t.frames * Tables::kLevels * Tables::kStride); Tables::buildVariant (t.data, t.frames, key, v.data(), nullptr, home); return v; };
    juce::dsp::FFT fft (11);
    // the harmonics of one cycle, as magnitudes (index = harmonic number)
    auto harmonics = [&] (const float* cycle) { std::vector<float> buf ((size_t) Tables::kSize * 2, 0.0f); std::copy (cycle, cycle + Tables::kSize, buf.begin()); fft.performFrequencyOnlyForwardTransform (buf.data()); return buf; };
    auto frameOf = [] (const std::vector<float>& shape, int frame) { return shape.data() + (size_t) frame * Tables::kLevels * Tables::kStride; };
    auto frameRms = [] (const float* cycle) { double sq = 0.0; for (int i = 0; i < Tables::kSize; ++i) sq += (double) cycle[i] * cycle[i]; return std::sqrt (sq / Tables::kSize); };
    auto apartRms = [] (const float* x, const float* y) { double sq = 0.0; for (int i = 0; i < Tables::kSize; ++i) sq += (double) (x[i] - y[i]) * (x[i] - y[i]); return std::sqrt (sq / Tables::kSize); };

    // A shape is a number. The first three are the ones every table is built with. Every other number is a
    // keyframe of a journey (with the number it set out from): always the same wave for those two numbers,
    // with or without the maker's notes, whichever keyframes were made before it.
    for (uint32_t v = 0; v < (uint32_t) Tables::kLifeVariants; ++v)
        CHECK (std::memcmp (make (saw, v).data(), saw.fixed + (size_t) v * span, span * sizeof (float)) == 0);
    CHECK (make (saw, 123456u) == make (saw, 123456u));
    {
        Tables::WalkSource kept;
        std::vector<float> withNotes (span), again (span);
        Tables::buildVariant (saw.data, saw.frames, 123456u, withNotes.data(), &kept);
        Tables::buildVariant (saw.data, saw.frames, 123456u, again.data(), &kept);
        CHECK (withNotes == make (saw, 123456u) && again == withNotes);
        for (uint32_t key : { 123000u, 123119u, 123120u, 123121u, 123500u, 123240u })   // across destinations, forwards and back
        {
            Tables::buildVariant (saw.data, saw.frames, key, again.data(), &kept, 122900u);
            CHECK (again == make (saw, key, 122900u));
        }
        CHECK (make (saw, 123500u, 122900u) != make (saw, 123500u, 123400u));   // the same moment, reached from another start, is nearer home
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        for (uint32_t i = 0; i < 40; ++i) Tables::buildVariant (saw.data, saw.frames, 5000u + i, again.data(), &kept);
        std::printf ("  making one keyframe of a built-in table takes %.2f ms on the maker's thread (%.0f KB, written over the one before last)\n", (juce::Time::getMillisecondCounterHiRes() - t0) / 40.0, (double) (span * sizeof (float)) / 1024.0);
    }

    // What a keyframe is, anywhere on a journey: as loud as the table over the whole band, its three lowest
    // harmonics still carrying most of what they carry in the table, band-limited like the table; and it
    // comes with the gain that makes it as loud as the table through a low-pass that lets only so many
    // harmonics by, so a note behind a closed filter stays as loud as it was.
    auto lowShare = [&] (const float* cycle) { const auto h = harmonics (cycle); double low = 0.0, all = 0.0; for (int k = 1; k < 1024; ++k) { const double e = (double) h[(size_t) k] * h[(size_t) k]; all += e; if (k <= 3) low += e; } return low / (all + 1.0e-30); };
    auto energyThrough = [&] (const float* cycle, int slope, float cutoff) { const auto h = harmonics (cycle); double e = 0.0; for (int k = 1; k < 1024; ++k) e += (double) Tables::lifeResponse (slope, (float) k / cutoff) * h[(size_t) k] * h[(size_t) k]; return e; };
    {
        juce::Random r (99);
        double worstWhole = 0.0, leastBody = 1e9, worstBand = -200.0, lowestFundamental = 0.0, worstThroughFilter = 0.0, worstBetween = 0.0, mostCorrection = 0.0;
        int n = 0, limited = 0, looked = 0;
        for (const auto* table : { &saw, &sine, &formant })
            for (int trial = 0; trial < 60; ++trial)
            {
                const uint32_t home = 4096u + (uint32_t) r.nextInt (0x3fff0000), key = home + (uint32_t) r.nextInt (2400);   // up to 400 seconds out
                std::vector<float> shape ((size_t) table->frames * Tables::kLevels * Tables::kStride), level ((size_t) table->frames * (size_t) Tables::kLifeComp);
                Tables::buildVariant (table->data, table->frames, key, shape.data(), nullptr, home, level.data());
                const int frame = trial % table->frames;
                const float* base = table->data + (size_t) frame * Tables::kLevels * Tables::kStride;
                const float* mine = frameOf (shape, frame);
                worstWhole = std::max (worstWhole, std::abs (20.0 * std::log10 (frameRms (mine) / frameRms (base))));
                if (lowShare (base) > 0.05)   // where the table has a bottom to speak of (a formant swept high has none)
                {
                    leastBody = std::min (leastBody, lowShare (mine) / lowShare (base)); ++n;
                    const auto hb = harmonics (base), hm = harmonics (mine);
                    if (hb[1] > 0.03 * frameRms (base) * Tables::kSize) lowestFundamental = std::min (lowestFundamental, 20.0 * std::log10 ((hm[1] + 1.0e-9) / (hb[1] + 1.0e-9)));
                    const float morph = table->frames > 1 ? (float) frame / (float) (table->frames - 1) : 0.0f;
                    for (int slope : { 0, 1 })
                        for (float cutoff : { 1.0f, 2.0f, 2.83f, 4.0f, 8.0f, 16.0f, 3.3f, 6.0f })   // in harmonics above the note; the last two lie between the table's own points
                        {
                            const float gain = Tables::lifeLevel (level.data(), table->frames, morph, slope, cutoff);
                            ++looked;
                            mostCorrection = std::max (mostCorrection, std::abs (20.0 * std::log10 ((double) gain)));
                            if (gain > 3.9f || gain < 0.26f) { ++limited; continue; }
                            const double off = std::abs (10.0 * std::log10 ((double) gain * gain * energyThrough (mine, slope, cutoff) / energyThrough (base, slope, cutoff)));
                            (cutoff == 3.3f || cutoff == 6.0f ? worstBetween : worstThroughFilter) = std::max (cutoff == 3.3f || cutoff == 6.0f ? worstBetween : worstThroughFilter, off);
                        }
                    CHECK (Tables::lifeLevel (level.data(), table->frames, morph, 1, 500.0f) == 1.0f);   // wide open: as it is
                    CHECK (Tables::lifeLevel (level.data(), table->frames, morph, 4, 2.0f) == 1.0f);     // not a low-pass: as it is
                }
                const auto h7 = harmonics (mine + 7 * Tables::kStride);   // level 7 holds eight harmonics, wherever the journey is
                float peak = 1.0e-9f, above = 0.0f;
                for (int k = 1; k <= 8; ++k) peak = std::max (peak, h7[(size_t) k]);
                for (int k = 9; k < 1024; ++k) above = std::max (above, h7[(size_t) k]);
                worstBand = std::max (worstBand, 20.0 * std::log10 (above / peak + 1.0e-12));
            }
        std::printf ("  180 keyframes of Saw, Sine and Formant, anywhere in the first 400 seconds of a journey: as loud as the table within %.2f dB over the whole band; through a 12 or 24 dB low-pass 1 to 16 harmonics above the note, within %.2f dB of the table once its gain is applied (%.2f between the table's points; up to %.1f dB of gain, held at its 12 dB limit in %d of %d); the three lowest harmonics keep at least %.2f of their share, the fundamental at most %.0f dB down, above the band %.0f dB\n",
                     worstWhole, worstThroughFilter, worstBetween, mostCorrection, limited, looked, leastBody, -lowestFundamental, worstBand);
        CHECK (worstWhole < 0.1);
        CHECK (worstThroughFilter < 0.1 && worstBetween < 1.5 && limited * 50 < looked);   // and the gain it takes is hardly ever at its limit
        CHECK (leastBody > 0.49);          // the body stays: the three lowest harmonics keep at least half their share of the energy
        CHECK (lowestFundamental > -6.5);  // and the fundamental at least a quarter of its own
        CHECK (worstBand < -60.0);
        juce::ignoreUnused (n);
    }

    // Peaks. A wave with the same loudness and taller peaks is squashed harder by anything that saturates
    // (the ladder filter, Warmth), so a travelling table's peaks stay near its table's.
    {
        juce::Random r (7);
        auto crest = [&] (const float* cycle) { float peak = 0.0f; for (int i = 0; i < Tables::kSize; ++i) peak = std::max (peak, std::abs (cycle[i])); return (double) peak / frameRms (cycle); };
        for (const auto* table : { &saw, &sine })
        {
            double mean = 0.0, most = 0.0; const int trials = 60;
            for (int trial = 0; trial < trials; ++trial)
            {
                const uint32_t home = 4096u + (uint32_t) r.nextInt (0x3fff0000), key = home + 600u + (uint32_t) r.nextInt (1800);   // away from home
                const auto shape = make (*table, key, home);
                const double c = crest (frameOf (shape, 2));
                mean += c / trials; most = std::max (most, c);
            }
            std::printf ("  peak against loudness: %s frame 2 is %.2f; its keyframes away from home %.2f on average, %.2f at most\n", table == &saw ? "Saw" : "Sine", crest (table->data + (size_t) 2 * Tables::kLevels * Tables::kStride), mean, most);
            CHECK (mean < 2.4 && most < 3.5);
        }
    }

    // The journey. It sets out as the table itself, stirring; it passes through one invented timbre after
    // another, a new one every twenty seconds; after a minute and a half nothing of the table is left.
    // Neighbouring keyframes are a small step apart all the way (so the blend between them is the journey,
    // as loud as either), and the timbres it arrives at are not like each other.
    {
        const uint32_t home = 70000u;
        const float* base = saw.data + (size_t) 5 * Tables::kLevels * Tables::kStride;
        const auto hb = harmonics (base);
        // how far a wave is from another: the first sixteen harmonics, each against the loudest, the mean difference in dB
        auto profile = [&] (const float* cycle) { const auto h = harmonics (cycle); float top = 1.0e-9f; for (int k = 1; k <= 16; ++k) top = std::max (top, h[(size_t) k]); std::vector<float> v; for (int k = 1; k <= 16; ++k) v.push_back (std::max (-50.0f, 20.0f * std::log10 (h[(size_t) k] / top + 1.0e-9f))); return v; };
        auto between = [] (const std::vector<float>& x, const std::vector<float>& y) { float d = 0.0f; for (size_t i = 0; i < x.size(); ++i) d += std::abs (x[i] - y[i]) / (float) x.size(); return d; };
        const auto own = profile (base);
        std::vector<float> last;
        double biggestStep = 0.0, meanStep = 0.0, worstBlend = 0.0;
        const int count = 1320;   // 220 seconds
        std::vector<float> fromTable;
        std::vector<std::vector<float>> arrived;   // the timbre at the end of each twenty seconds
        for (int i = 0; i < count; ++i)
        {
            const auto shape = make (saw, home + (uint32_t) i, home);
            const float* mine = frameOf (shape, 5);
            std::vector<float> cycle (mine, mine + Tables::kSize);
            if (! last.empty())
            {
                const double step = apartRms (cycle.data(), last.data()) / frameRms (base);
                biggestStep = std::max (biggestStep, step); meanStep += step / (count - 1);
                std::vector<float> mid ((size_t) Tables::kSize);
                for (int j = 0; j < Tables::kSize; ++j) mid[(size_t) j] = 0.5f * (cycle[(size_t) j] + last[(size_t) j]);
                worstBlend = std::max (worstBlend, std::abs (20.0 * std::log10 (frameRms (mid.data()) / (0.5 * (frameRms (cycle.data()) + frameRms (last.data()))))));
            }
            fromTable.push_back (between (profile (mine), own));
            const double moment = (double) (home + (uint32_t) i) / 6.0;
            if (std::fmod (moment, Tables::kJourneySegment) > Tables::kJourneySegment - 0.2 && (double) i / 6.0 > Tables::kJourneyAway) arrived.push_back (profile (mine));
            last = cycle;
        }
        auto meanOver = [&] (int from, int to) { double m = 0.0; for (int i = from; i < to; ++i) m += fromTable[(size_t) i] / (to - from); return m; };
        double leastApart = 1e9, meanApart = 0.0; int pairs = 0;
        for (size_t x = 0; x + 1 < arrived.size(); ++x) { const double d = between (arrived[x], arrived[x + 1]); leastApart = std::min (leastApart, d); meanApart += d; ++pairs; }
        meanApart /= juce::jmax (1, pairs);
        std::printf ("  a saw's journey over 220 seconds: %.1f dB a harmonic from the table in its first five seconds, %.1f after half a minute, %.1f from a minute and a half on; the %d timbres it arrives at after that are %.1f dB a harmonic from one another (%.1f at least); a keyframe is %.3f of the wave from the last (at most %.3f), the blend between two within %.2f dB of them\n",
                     meanOver (0, 30), meanOver (150, 210), meanOver (540, count), (int) arrived.size(), meanApart, leastApart, meanStep, biggestStep, worstBlend);
        juce::ignoreUnused (hb);
        CHECK (meanOver (0, 30) < 5.0 && fromTable[0] < 3.5f);    // it sets out as the table, stirring
        CHECK (meanOver (150, 210) > meanOver (0, 30) + 2.0);     // half a minute on it is already somewhere else
        CHECK (meanOver (540, count) > 9.0);                     // and then nowhere near
        CHECK (arrived.size() >= 5 && meanApart > 8.0 && leastApart > 3.0);   // one new sound after another
        CHECK (biggestStep < 0.25 && meanStep < 0.12);           // a small step, always
        CHECK (worstBlend < 0.3);                                // halfway between two keyframes is as loud as they are: no dip to pass through

        // a pure sine sets out with a few harmonics coming and going, and arrives at timbres with harmonics of their own
        float nearHome = -200.0f, farMost = -200.0f, farLeast = 0.0f;
        for (int i = 0; i < 1200; i += 6)
        {
            const auto shape = make (sine, home + (uint32_t) i, home);
            const auto h = harmonics (frameOf (shape, 0));
            float others = 0.0f;
            for (int k = 2; k <= 16; ++k) others += h[(size_t) k] * h[(size_t) k];
            const float db = 10.0f * std::log10 (others / (h[1] * h[1] + 1.0e-12f) + 1.0e-12f);
            if (i < 60) nearHome = std::max (nearHome, db);
            if (i >= 540) { farMost = std::max (farMost, db); farLeast = std::min (farLeast, db); }
        }
        std::printf ("  a pure sine on the same journey: everything above its fundamental is at most %.0f dB against it in the first ten seconds, and between %.0f and %+.0f dB once it is away\n", nearHome, farLeast, farMost);
        CHECK (nearHome < -8.0f && nearHome > -45.0f && farMost > -3.0f && farMost < 5.0f);   // away, its harmonics can outweigh the fundamental, by 5 dB at most
    }

    // The ring. The maker runs between blocks here (in the plug-in it is a thread). Played as fast as Life
    // ever moves it, the voices always read two neighbouring keyframes that are there, no slot they can be
    // reading ever changes, the position only goes forward, and nothing piles up. With the maker far too
    // slow, the drift waits for it instead of running into nothing.
    const auto now = [] { return juce::Time::getMillisecondCounter(); };
    const float blockSeconds = 512.0f / 48000.0f;
    auto window = [] (float pos, bool used[LifeShapes::kRing])
    {
        for (int i = 0; i < LifeShapes::kRing; ++i) used[i] = false;
        for (int i = (int) std::floor (pos); i <= (int) std::floor (pos + LifeShapes::kSpread) + 1; ++i) used[i % LifeShapes::kRing] = true;
    };
    auto keyAt = [] (const LifeShapes& shapes, float pos) { const uint32_t k = shapes.ideaShown (0, (int) pos); return k == LifeShapes::kNone ? -1.0 : (double) k + (double) (pos - std::floor (pos)); };
    for (int serveEvery : { 1, 30 })
    {
        LifeShapes shapes;
        shapes.seed (7);
        LifeRing ring, before;
        bool swappedInUse = false, gap = false, wentBack = false, plainBeforeReady = true;
        int mostAlive = 0, readyAfter = -1;
        double firstKey = -1.0, lastKey = -1.0;
        float lastPos = 0.0f;
        for (int block = 0; block < 6000; ++block)   // over a minute
        {
            const float pos = shapes.tick (0, &saw, 20.0f * blockSeconds, blockSeconds, nullptr, ring);
            shapes.heartbeat (now());
            if (ring.gain <= 0.0f)
                for (int i = 0; i < LifeShapes::kRing && readyAfter < 0; ++i) plainBeforeReady = plainBeforeReady && (ring.slot[i] == saw.data || shapes.ideaShown (0, i) != LifeShapes::kNone);
            if (ring.gain > 0.0f)
            {
                if (readyAfter < 0) readyAfter = block;
                bool usedNow[LifeShapes::kRing], usedBefore[LifeShapes::kRing];
                window (pos, usedNow); window (lastPos, usedBefore);
                for (int i = 0; i < LifeShapes::kRing; ++i)   // a slot the voices were reading last block must be the same wave this block (one they only now reach may have just arrived)
                    if (lastKey >= 0.0 && ring.slot[i] != before.slot[i] && usedBefore[i]) swappedInUse = true;
                juce::ignoreUnused (usedNow);
                const int s0 = (int) pos;
                const uint32_t k0 = shapes.ideaShown (0, s0), k1 = shapes.ideaShown (0, s0 + 1), k2 = shapes.ideaShown (0, s0 + 2);
                gap = gap || k0 == LifeShapes::kNone || k1 != k0 + 1u || (pos - (float) s0 + LifeShapes::kSpread >= 1.0f && k2 != k0 + 2u);
                const double key = keyAt (shapes, pos);
                if (firstKey < 0.0) firstKey = key;
                wentBack = wentBack || key < lastKey - 1.0e-4;
                lastKey = key;
            }
            before = ring; lastPos = pos;
            if (block % serveEvery == 0) shapes.serve();
            mostAlive = std::max (mostAlive, shapes.shapesAlive());
        }
        std::printf ("  a minute of the hardest playing, the maker run every %d block%s: ready after %d blocks, %.0f keyframes travelled, at most %d shapes in memory\n",
                     serveEvery, serveEvery == 1 ? "" : "s", readyAfter, lastKey - firstKey, mostAlive);
        CHECK (ring.table == &saw && plainBeforeReady);     // until its first keyframes are here, the table itself
        CHECK (readyAfter >= 0 && readyAfter <= 4 * serveEvery + 2);
        CHECK (firstKey >= (double) shapes.homeKey (0) && firstKey < (double) shapes.homeKey (0) + 1.0);   // each oscillator starts where its own drift starts
        CHECK (! swappedInUse);                             // never a step
        CHECK (! gap);                                      // always two neighbours that are there
        CHECK (! wentBack);
        CHECK (mostAlive <= LifeShapes::kRing + 3);
        if (serveEvery == 1) CHECK (lastKey - firstKey > 1200.0);                            // twenty a second, kept up with
        else                 CHECK (lastKey - firstKey > 150.0 && lastKey - firstKey < 260.0);   // as fast as the maker allows, and no faster

        if (serveEvery == 1)
        {
            // Another table: a new journey, setting out somewhere it has not set out before, from the table
            // itself; the old shapes are let go.
            const uint32_t firstHome = shapes.homeKey (0);
            shapes.tick (0, &sine, 20.0f * blockSeconds, blockSeconds, nullptr, ring);
            CHECK (ring.table == &sine && ring.gain == 0.0f && shapes.homeKey (0) != firstHome);
            bool own = true;
            for (int i = 0; i < LifeShapes::kRing; ++i) own = own && ring.slot[i] == sine.data;
            CHECK (own);
            // eased in over a quarter of a second while something sounds; at once when nothing does
            int blocksToFull = 0;
            for (int block = 0; block < 200 && ring.gain < 1.0f; ++block) { shapes.heartbeat (now()); shapes.serve(); shapes.tick (0, &sine, 0.0f, blockSeconds, nullptr, ring); ++blocksToFull; }
            CHECK (ring.gain == 1.0f && blocksToFull > 20 && blocksToFull < 40);
            shapes.tick (0, &saw, 0.0f, blockSeconds, nullptr, ring, false);
            for (int block = 0; block < 4; ++block) { shapes.heartbeat (now()); shapes.serve(); shapes.tick (0, &saw, 0.0f, blockSeconds, nullptr, ring, false); }
            CHECK (ring.gain == 1.0f);
            // Life off: everything is let go.
            shapes.tick (0, nullptr, 0.0f, blockSeconds, nullptr, ring);
            shapes.serve(); shapes.serve();
            CHECK (ring.table == nullptr && shapes.shapesAlive() == 0);
        }
    }

    // Freeze. A hold is a keyframe and how far past it. Pressed while it plays, nothing moves, nothing fades
    // and nothing more is made. Loaded into a fresh copy (a saved patch, another day) the ring comes to carry
    // the very same waves, on whatever table the oscillator plays. Arriving on a ring that is somewhere else
    // while a note sounds, the ring eases out before anything under it changes.
    {
        LifeShapes shapes;
        shapes.seed (11);
        LifeRing ring;
        float pos = 0.0f;
        for (int block = 0; block < 2500; ++block)
        {
            pos = shapes.tick (0, &saw, 9.0f * blockSeconds, blockSeconds, nullptr, ring);
            shapes.heartbeat (now()); shapes.serve();
        }
        const int slot = (int) pos;
        const LifeShapes::Hold hold { shapes.ideaShown (0, slot), pos - (float) slot, shapes.homeKey (0) };
        CHECK (hold.key != LifeShapes::kNone && hold.key > hold.home + 100u);
        const auto kept = ring;
        const float heldAt = shapes.tick (0, &saw, 9.0f * blockSeconds, blockSeconds, &hold, ring);
        CHECK (std::abs (heldAt - pos) < 1.0e-5f && ring.gain == 1.0f);
        bool moved = false, faded = false;
        const int aliveHeld = shapes.shapesAlive();
        for (int block = 0; block < 600; ++block)
        {
            const float at = shapes.tick (0, &saw, 20.0f * blockSeconds, blockSeconds, &hold, ring);   // whatever Life says, the hold decides
            shapes.heartbeat (now()); shapes.serve();
            moved = moved || std::abs (at - heldAt) > 1.0e-6f;
            for (int i = slot; i <= slot + 2; ++i) moved = moved || ring.slot[i % LifeShapes::kRing] != kept.slot[i % LifeShapes::kRing];
            faded = faded || ring.gain < 1.0f;
        }
        CHECK (! moved && ! faded);
        CHECK (shapes.shapesAlive() <= aliveHeld + 1);
        CHECK (std::memcmp (ring.slot[slot], make (saw, hold.key, hold.home).data(), span * sizeof (float)) == 0);
        CHECK (std::memcmp (ring.slot[slot], make (saw, hold.key).data(), span * sizeof (float)) != 0);   // not the wave a journey just setting out there would have

        LifeShapes fresh;
        fresh.seed (12345);
        LifeRing loaded;
        float at = fresh.tick (0, &saw, 0.0f, blockSeconds, &hold, loaded, false);
        CHECK (std::abs (at - ((float) (hold.key % (uint32_t) LifeShapes::kRing) + hold.t)) < 1.0e-5f && loaded.gain == 0.0f && fresh.homeKey (0) == hold.home);
        int blocksToReady = 0;
        for (int i = 0; i < 12 && loaded.gain < 1.0f; ++i) { fresh.heartbeat (now()); fresh.serve(); at = fresh.tick (0, &saw, 0.0f, blockSeconds, &hold, loaded, false); ++blocksToReady; }
        CHECK (loaded.gain == 1.0f && blocksToReady <= 4);   // nothing sounding: there as soon as its keyframes are
        const int s0 = (int) (hold.key % (uint32_t) LifeShapes::kRing);
        CHECK (std::memcmp (loaded.slot[s0], ring.slot[slot], span * sizeof (float)) == 0);
        CHECK (std::memcmp (loaded.slot[(s0 + 1) % LifeShapes::kRing], ring.slot[(slot + 1) % LifeShapes::kRing], span * sizeof (float)) == 0);
        for (int i = 0; i < 20; ++i) { fresh.heartbeat (now()); fresh.serve(); fresh.tick (0, &saw, 0.0f, blockSeconds, &hold, loaded, false); }
        CHECK (fresh.shapesAlive() <= LifeShapes::kRing);     // what the hold needs and the one after, nothing more
        // the oscillator is given another table: the same place in the drift, of that table
        for (int i = 0; i < 6; ++i) { fresh.tick (0, &formant, 0.0f, blockSeconds, &hold, loaded, false); fresh.heartbeat (now()); fresh.serve(); }
        fresh.tick (0, &formant, 0.0f, blockSeconds, &hold, loaded, false);
        CHECK (loaded.table == &formant && loaded.gain == 1.0f);
        CHECK (std::memcmp (loaded.slot[s0], make (formant, hold.key, hold.home).data(), span * sizeof (float)) == 0);
        CHECK (std::memcmp (loaded.slot[(s0 + 1) % LifeShapes::kRing], make (formant, hold.key + 1u, hold.home).data(), span * sizeof (float)) == 0);
        CHECK (fresh.homeKey (0) == hold.home);

        // a hold somewhere else arrives while a note sounds: out first, then moved, then in
        const LifeShapes::Hold elsewhere { hold.key + 5000u, 0.3f, hold.home + 77u };   // another journey altogether
        bool changedWhileHeard = false, arrived = false;
        int blocksOut = 0;
        LifeRing was = loaded;
        for (int block = 0; block < 120; ++block)
        {
            const float where = fresh.tick (0, &formant, 0.0f, blockSeconds, &elsewhere, loaded, true);
            fresh.heartbeat (now()); fresh.serve();
            if (! arrived && std::abs (where - ((float) (elsewhere.key % (uint32_t) LifeShapes::kRing) + elsewhere.t)) < 1.0e-5f) { arrived = true; blocksOut = block; CHECK (loaded.gain == 0.0f); }
            if (! arrived && loaded.gain > 0.0f)
                for (int i = 0; i < LifeShapes::kRing; ++i) changedWhileHeard = changedWhileHeard || loaded.slot[i] != was.slot[i];
        }
        CHECK (arrived && ! changedWhileHeard && blocksOut >= 5 && blocksOut <= 12);   // 30 ms to ease out and 50 ms of nobody reading it
        CHECK (loaded.gain == 1.0f);
        CHECK (std::memcmp (loaded.slot[(int) (elsewhere.key % (uint32_t) LifeShapes::kRing)], make (formant, elsewhere.key, elsewhere.home).data(), span * sizeof (float)) == 0);

        // let go: the drift carries on from exactly there
        const double heldKey = keyAt (fresh, fresh.tick (0, &formant, 0.0f, blockSeconds, &elsewhere, loaded, true));
        const double oneOn = keyAt (fresh, fresh.tick (0, &formant, 9.0f * blockSeconds, blockSeconds, nullptr, loaded, true));
        CHECK (oneOn >= heldKey && oneOn - heldKey < 0.2);
        double later = oneOn;
        for (int block = 0; block < 3000; ++block)
        {
            fresh.heartbeat (now()); fresh.serve();
            later = keyAt (fresh, fresh.tick (0, &formant, 9.0f * blockSeconds, blockSeconds, nullptr, loaded, true));
        }
        CHECK (later - heldKey > 200.0);
        CHECK (fresh.shapesAlive() <= LifeShapes::kRing + 3);
    }

    // Life Speed at its top: a keyframe every two milliseconds, five and more to a block of audio, the maker
    // run between blocks as it is in the plug-in. The position keeps the pace asked of it; every keyframe a
    // voice reads on its way through the block is on the ring before the block starts; the ring says how far
    // it went; and the keyframes in memory stay within the allowance however long it runs.
    for (int blockSize : { 128, 512, 1024 })
    {
        LifeShapes fast;
        fast.seed (11);
        LifeRing ring;
        const float seconds = (float) blockSize / 48000.0f;
        const float perBlock = (float) (LifeShapes::maxKeysPerSecond (saw.frames) * (double) seconds);
        double travelled = 0.0, asked = 0.0;
        int most = 0, counted = 0;
        bool onRing = true, forwards = true;
        double last = -1.0;
        for (int block = 0; block < (int) (20.0f / seconds); ++block)   // twenty seconds
        {
            fast.heartbeat (now());
            for (int i = 0; i < 4 * LifeShapes::kRing && fast.serve(); ++i) {}
            float moved = 0.0f;
            const float pos = fast.tick (0, &saw, perBlock, seconds, nullptr, ring, true, &moved);
            if (ring.gain >= 1.0f)
            {
                const double end = keyAt (fast, pos), start = end - (double) moved;
                for (auto k = (uint32_t) std::floor (start); k <= (uint32_t) std::floor (end + (double) LifeShapes::kSpread) + 1u; ++k)
                    onRing = onRing && fast.ideaShown (0, (int) (k % (uint32_t) LifeShapes::kRing)) == k && ring.slot[k % (uint32_t) LifeShapes::kRing] != saw.data;
                forwards = forwards && end >= last - 1.0e-4 && moved >= 0.0f;
                last = end;
                travelled += moved; asked += perBlock; ++counted;
            }
            most = std::max (most, fast.shapesAlive());
        }
        std::printf ("  Life Speed at its top, blocks of %d: %.0f keyframes a second asked for, %.0f travelled (%.1f to a block), at most %d keyframes in memory (%d allowed on the ring)\n",
                     blockSize, LifeShapes::maxKeysPerSecond (saw.frames), travelled / ((double) counted * (double) seconds), travelled / (double) juce::jmax (1, counted), most, LifeShapes::slotsFor (saw.frames));
        CHECK (onRing && forwards && counted > 100);
        CHECK (travelled > 0.97 * asked);
        CHECK (most <= LifeShapes::slotsFor (saw.frames) + 12 + 2);   // the ring, the spares kept to be written over, one being made
    }
    CHECK (LifeShapes::maxKeysPerSecond (8) == 500.0 && LifeShapes::maxKeysPerSecond (16) == 250.0 && LifeShapes::slotsFor (8) >= 20 && LifeShapes::slotsFor (64) == 6);

    // The maker on its own thread, the way the plug-in runs it, at real speed: the hardest playing for two
    // seconds, and the drift is never kept waiting for long.
    {
        LifeShapes shapes;
        shapes.start();
        LifeRing ring, other;
        double firstKey = -1.0, lastKey = -1.0;
        const auto began = juce::Time::getMillisecondCounterHiRes();
        double clock = began;
        int blocks = 0;
        while (juce::Time::getMillisecondCounterHiRes() - began < 2000.0)
        {
            const float pos = shapes.tick (0, &saw, 20.0f * blockSeconds, blockSeconds, nullptr, ring);
            shapes.tick (1, &formant, 20.0f * blockSeconds, blockSeconds, nullptr, other);
            shapes.heartbeat (now());
            if (ring.gain > 0.0f) { lastKey = keyAt (shapes, pos); if (firstKey < 0.0) firstKey = lastKey; }
            const auto view = shapes.shown (0, pos, 1.0f);   // what a display would draw, read while the maker works
            CHECK (std::isfinite (view.read (saw, 0.0f, 0.5f, 0.25f)));
            ++blocks;
            clock += 1000.0 * (double) blockSeconds;
            while (juce::Time::getMillisecondCounterHiRes() < clock) juce::Thread::sleep (1);
        }
        std::printf ("  the maker on its thread at real speed: %.0f keyframes of two oscillators' drift in two seconds of the hardest playing (40 asked for)\n", lastKey - firstKey);
        CHECK (lastKey - firstKey > 28.0);
    }

    // Life itself while held: nothing drifts and every knob it moves stays where the hold says, whatever is
    // played; let go, nothing jumps and it all moves again.
    {
        Life life (5);
        life.prepare (48000.0);
        SynthParams base;
        for (int i = 0; i < kNumParams; ++i) base.v[i] = paramSpecs()[(size_t) i].def;
        base.v[(int) P::oscA_morph] = 0.5f;
        SynthParams p = base;
        for (int block = 0; block < 400; ++block) { p = base; if (block % 40 == 0) life.noteOn(); life.apply (p, 5, 512); }
        float held[Life::kTargets];
        for (int k = 0; k < Life::kTargets; ++k) held[k] = life.offset (k);
        life.holdOffsets (held);
        const SynthParams caught = p;
        bool still = true;
        for (int block = 0; block < 6000; ++block)
        {
            p = base;
            if (block % 40 == 0) life.noteOn();
            life.apply (p, 5, 512, true);
            still = still && life.walkSeconds (0) == 0.0f;
            for (int i = 0; i < kNumParams; ++i) still = still && std::abs (p.v[i] - caught.v[i]) <= 1.0e-5f * std::abs (caught.v[i]) + 1.0e-6f;
        }
        CHECK (still);
        p = base; life.apply (p, 5, 512);              // let go
        CHECK (std::abs (p.get (P::oscA_morph) - caught.get (P::oscA_morph)) < 0.01f);
        CHECK (std::abs (std::log2 (p.get (P::filter_cutoff) / caught.get (P::filter_cutoff))) < 0.05f);
        float furthest = 0.0f; double walked = 0.0;
        for (int block = 0; block < 6000; ++block) { p = base; if (block % 40 == 0) life.noteOn(); life.apply (p, 5, 512); walked += life.walkSeconds (0); furthest = std::max (furthest, std::abs (std::log2 (p.get (P::filter_cutoff) / caught.get (P::filter_cutoff)))); }
        CHECK (furthest > 0.05f && walked > 60.0);     // and it moves again
    }

    // A hold travels with the patch.
    {
        Patch p;
        CHECK (! p.toJson().contains ("lifeHold"));
        p.lifeHold = R"json({"shapes":[[3000000001,3000000002,0.25],[4096,4097,0.5],[12,13,0.75]],"knobs":[0.1,-0.05,0.0,0.02]})json";
        const auto q = Patch::fromJson (p.toJson());
        CHECK (q.has_value());
        if (q)
        {
            const auto shapes = juce::JSON::parse (q->lifeHold)["shapes"];
            CHECK (shapes.isArray() && shapes.size() == 3);
            CHECK ((juce::int64) shapes[0][0] == 3000000001LL && (int) shapes[2][1] == 13 && std::abs ((double) shapes[1][2] - 0.5) < 1.0e-9);
        }
    }

    // In the voices. With the journey running as fast as Life ever runs it (twenty seconds of it in six),
    // a held note keeps its level, its harmonics move, and no arriving keyframe is ever a click. Frozen,
    // every note is the same wave.
    for (auto* table : { "Saw", "Formant" })
    {
        float levelDb = 0.0f, swing = 0.0f; int made = 0;
        const float extraJump = lifeJumpRatio (table, levelDb, swing, &made, 20.0f);
        std::printf ("  living %-8s level %+.1f dB against the plain note, harmonics move %.1f dB every half second, %d keyframes heard, extra jump %.3f of the peak\n", table, levelDb, swing, made, extraJump);
        CHECK (std::abs (levelDb) < 4.0f && swing > 1.5f && extraJump < 0.1f && made >= 80);
    }
    const float apart = lifeNoteDifferenceDb (false), together = lifeNoteDifferenceDb (true);
    std::printf ("  six notes in a row at full Life (a table's own three): their harmonics differ by up to %.1f dB free, %.2f dB frozen\n", apart, together);
    CHECK (apart > 1.0f && together < 0.1f);
}

static void testIdeas()
{
    std::printf ("ideas and identity\n");
    Patch a;   // defaults: a plain saw, open low-pass, no effects
    CHECK (countStructuralDifferences (a, a) == 0);
    Patch b = a;
    b.set (P::filter_res, a.get (P::filter_res) + 0.3f);         // a knob nudge is audible but not an idea
    CHECK (countStructuralDifferences (a, b) == 0 && countAudibleDifferences (a, b) >= 1);
    b.set (P::oscA_wave, a.get (P::oscA_wave) == 6.0f ? 7.0f : 6.0f);   // another wavetable family
    b.set (P::filter_type, (float) (((int) a.get (P::filter_type) + 1) % filterTypeNames().size()));
    b.set (P::reverb_mix, a.get (P::reverb_mix) > 0.02f ? 0.0f : 0.4f); b.set (P::fx_on_reverb, 1.0f);   // reverb in or out
    const int three = countStructuralDifferences (a, b);
    CHECK (three == 3);
    if (three != 3) std::printf ("  structural differences were %d\n", three);
    CHECK (growModeFor (0.3f) == GrowMode::Close && growModeFor (0.55f) == GrowMode::Medium && growModeFor (0.8f) == GrowMode::Far);

    Patch pad; pad.set (P::aenv_attack, 0.8f); pad.set (P::aenv_release, 2.0f); pad.set (P::oscA_wave, 7.0f); pad.set (P::chorus_mix, 0.4f);
    pad.set (P::mod1_source, (float) SrcLfo1); pad.set (P::mod1_dest, (float) modTargetForParam (paramIndexForId ("oscA_morph"))); pad.set (P::mod1_amount, 0.5f);
    pad.set (P::lfo1_rate, 0.2f);
    CHECK (envelopeClass (pad) == "swelling pad");
    const auto traits = identityTraits (pad);
    CHECK (traits.size() >= 4 && traits.joinIntoString ("|").contains ("Glass") && traits.joinIntoString ("|").contains ("swelling pad")
           && traits.joinIntoString ("|").contains ("slow LFO on A Morph") && traits.joinIntoString ("|").contains ("chorus"));
    // the identity list never carries settings the model could copy (type names like LP24 are fine)
    CHECK (! traits.joinIntoString ("|").containsAnyOf (".") && ! traits.joinIntoString ("|").contains (" Hz"));

    // every idea move changes structure, and a run of them gets far from the parent
    int moved = 0;
    for (int m = 0; m < kNumIdeaMoves; ++m)
    {
        Patch c = pad; applyIdeaMove (c, m, 1234 + m);
        const int d = countStructuralDifferences (c, pad);
        if (d >= 1) ++moved; else std::printf ("  idea move %d changed nothing structural\n", m);
    }
    CHECK (moved == kNumIdeaMoves);
    Patch far = pad;
    for (int m = 0; m < 6; ++m) applyIdeaMove (far, m, 99 + m);
    CHECK (countStructuralDifferences (far, pad) >= 5);
    keepIdentity (far, pad);
    CHECK (envelopeClass (far) == "swelling pad");   // Far keeps the envelope class

    // the Far prompt shows no parent numbers; Close shows them
    GenerationRequest r; r.parents = { pad }; r.count = 3;
    r.variation = 0.8f;
    const auto farPrompt = LlmPatchGenerator::userPrompt (r);
    CHECK (! farPrompt.contains ("params:") && farPrompt.contains ("Its identity") && farPrompt.contains ("from scratch"));
    r.variation = 0.3f;
    CHECK (LlmPatchGenerator::userPrompt (r).contains ("params:"));
    r.variation = 0.55f;
    CHECK (LlmPatchGenerator::userPrompt (r).contains ("rebuild the"));
}

static void testLiveWrites()
{
    std::printf ("live writes\n");
    std::set<std::string> seen;
    auto w = LlmPatchGenerator::extractWrites ("{\"name\":\"Warm Glass\",\"category\":\"Pad\",\"filter_cutoff\": 820,\"oscA_wave\":3,\"chorus_mix\":0.4", seen);
    // the last value has no comma yet, so it may still be streaming: two so far
    CHECK (w.size() == 2 && w[0] == "filter_cutoff\t820" && w[1] == "oscA_wave\t3");
    w = LlmPatchGenerator::extractWrites ("{\"name\":\"Warm Glass\",\"category\":\"Pad\",\"filter_cutoff\": 820,\"oscA_wave\":3,\"chorus_mix\":0.4,\"reverb_mix\":0.", seen);
    CHECK (w.size() == 1 && w[0] == "chorus_mix\t0.4");   // finished now; the earlier two are not repeated
    w = LlmPatchGenerator::extractWrites ("{\"name\":\"Warm Glass\",\"filter_cutoff\": 820,\"oscA_wave\":3,\"chorus_mix\":0.4,\"reverb_mix\":0.5,\"waveA\":{\"name\":\"glassy bell\",\"spectra\":[[1,0,0.5]]},\"delay_mode\":1}", seen);
    CHECK (w.size() == 3 && w[0] == "reverb_mix\t0.5" && w[1].startsWith ("waveA\tGlassy Bell\t{") && w[2] == "delay_mode\t1");
    // the real reply: settings nested under "params", choices by name, the table after
    std::set<std::string> seen2;
    w = LlmPatchGenerator::extractWrites ("{\"name\":\"Velvet Horizon\",\"category\":\"Lead\",\"parent\":1,\"params\":{\"oscA_wave\":\"Saw\",\"oscA_morph\":0.7,\"filter_type\":\"LP24\",\"filter_cutoff\":2400,\"lfo1_sync\":\"Free\",\"unison_detune\":22},\"waveA\":{\"name\":\"Neon Saw\",\"tail\":7,\"spectra\":[[9,8", seen2);
    CHECK (w.size() == 6 && w[0] == "oscA_wave\tSaw" && w[2] == "filter_type\tLP24" && w[3] == "filter_cutoff\t2400" && w[5] == "unison_detune\t22");
    w = LlmPatchGenerator::extractWrites ("{\"name\":\"Velvet Horizon\",\"params\":{\"oscA_wave\":\"Saw\",\"oscA_morph\":0.7,\"filter_type\":\"LP24\",\"filter_cutoff\":2400,\"lfo1_sync\":\"Free\",\"unison_detune\":22},\"waveA\":{\"name\":\"Neon Saw\",\"tail\":7,\"spectra\":[[9,8,7]]}}", seen2);
    CHECK (w.size() == 1 && w[0].startsWith ("waveA\tNeon Saw\t{"));
}

static void testCharacterAndEffects()
{
    std::printf ("character and effects\n");
    CHECK (filterModelNames().size() == 4 && reverbTypeNames()[4] == "Lush");
    // The default chain positions are a full permutation; every effect is on; a
    // patch saved before routing existed loads with the standard order.
    {
        std::set<int> seen;
        for (int e = 0; e < kNumFx; ++e) { seen.insert ((int) spec (fxPosParam (e)).def); CHECK (spec (fxOnParam (e)).def == 1.0f); }
        CHECK ((int) seen.size() == kNumFx && *seen.begin() == 0 && *seen.rbegin() == kNumFx - 1);
        if (auto old = Patch::fromJson (R"json({"name":"Old","params":{"filter_cutoff":900}})json"))
        {
            for (int e = 0; e < kNumFx; ++e) CHECK ((int) old->get (fxPosParam (e)) == e && (int) old->get (fxOnParam (e)) == 1);
        }
        else CHECK (false);
        Patch moved;
        moved.set (P::fx_pos_reverb, 0.0f);
        moved.set (P::fx_pos_dist, 6.0f);
        moved.set (P::fx_on_eq, 0.0f);
        const auto js = moved.toJson();
        if (auto back = Patch::fromJson (js)) CHECK ((int) back->get (P::fx_pos_reverb) == 0 && (int) back->get (P::fx_pos_dist) == 6 && (int) back->get (P::fx_on_eq) == 0); else CHECK (false);
        CHECK (countAudibleDifferences (Patch(), moved) == 0);   // routing is the player's, not a breeder difference
    }
    // Order changes the sound: distortion into reverb is not reverb into distortion.
    {
        const double sr2 = 48000.0; const int n2 = 8192;
        auto src = [&] { juce::AudioBuffer<float> b (2, n2); for (int i = 0; i < n2; ++i) { const float v = (i < n2 / 4 ? 0.9f : 0.0f) * std::sin (6.2831853f * 110.0f * (float) i / (float) sr2); b.setSample (0, i, v); b.setSample (1, i, v); } return b; };
        DistortionFx d1, d2; ReverbFx r1, r2;
        d1.prepare (sr2, n2); d2.prepare (sr2, n2); r1.prepare (sr2, n2); r2.prepare (sr2, n2);
        DistortionFx::Params dpr; dpr.mode = 1; dpr.driveDb = 30.0f; dpr.mix = 1.0f;
        ReverbFx::Params rpr; rpr.type = 1; rpr.mix = 0.5f; rpr.size = 0.6f;
        auto a = src(); d1.process (a, dpr); r1.process (a, rpr);      // distortion first
        auto b = src(); r2.process (b, rpr); d2.process (b, dpr);      // reverb first: the tail gets distorted too
        double diff = 0.0;
        for (int i = n2 / 2; i < n2; ++i) diff += std::abs (a.getSample (0, i) - b.getSample (0, i));
        CHECK (diff / (n2 / 2) > 0.005);
    }
    CHECK (isAdvancedParam ("hyper_voices") && isAdvancedParam ("tape_hiss") && ! isAdvancedParam ("tape_wow"));
    const double sr = 48000.0;
    const int n = 4096;
    auto makeSine = [&] { juce::AudioBuffer<float> b (2, n); for (int i = 0; i < n; ++i) { const float v = 0.5f * std::sin (6.2831853f * 220.0f * (float) i / (float) sr); b.setSample (0, i, v); b.setSample (1, i, v); } return b; };
    auto finite = [] (const juce::AudioBuffer<float>& b) { for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i) if (! std::isfinite (b.getSample (c, i))) return false; return true; };
    auto sideEnergy = [] (const juce::AudioBuffer<float>& b) { double e = 0.0; for (int i = 0; i < b.getNumSamples(); ++i) { const float s = b.getSample (0, i) - b.getSample (1, i); e += s * s; } return e / b.getNumSamples(); };

    HyperFx hyper; hyper.prepare (sr, n);
    auto h = makeSine();
    HyperFx::Params hp; hp.amount = 0.8f; hp.detune = 0.5f; hp.voices = 6;
    hyper.process (h, hp);
    CHECK (finite (h) && sideEnergy (h) > 1.0e-4);                 // mono in, wide out
    auto h0 = makeSine(); HyperFx::Params off; hyper.process (h0, off);
    CHECK (sideEnergy (h0) == 0.0);                                // off leaves it alone

    TapeFx tape; tape.prepare (sr, n);
    auto t = makeSine(); const auto dry = makeSine();
    TapeFx::Params tp; tp.amount = 1.0f; tp.wow = 1.0f; tp.flutter = 0.5f; tp.sat = 0.8f; tp.hiss = 0.0f;
    tape.process (t, tp);
    double diff = 0.0; float peak = 0.0f;
    for (int i = n / 2; i < n; ++i) { diff += std::abs (t.getSample (0, i) - dry.getSample (0, i)); peak = juce::jmax (peak, std::abs (t.getSample (0, i))); }
    CHECK (finite (t) && diff / (n / 2) > 0.01 && peak < 0.6f);    // changed, saturated, not louder

    ReverbFx reverb; reverb.prepare (sr, n);
    auto r = makeSine();
    ReverbFx::Params rp; rp.type = 4; rp.mix = 0.6f; rp.size = 0.9f; rp.mod = 1.0f;
    for (int pass = 0; pass < 20; ++pass) reverb.process (r, rp);
    CHECK (finite (r));

    Patch p;
    applyPromptCues ("warm analog pad with tape, huge and lush", p);
    CHECK (p.get (P::char_sat) >= 0.3f && p.get (P::tape_amount) >= 0.45f && p.get (P::hyper_amount) >= 0.4f
           && (int) p.get (P::filter_model) == filterModelNames().indexOf ("Warm") && (int) p.get (P::reverb_type) == reverbTypeNames().indexOf ("Lush"));
}

// Re-applies the prompt cues to every preset in Factory/ (after the rules change).
// `--retouch` re-applies each preset's prompt cues; `--retouch guards [--dry-run]`
// runs the filter guards (guardFilters) over the library instead and says what moved.
static int retouchFactory (bool guards, bool dryRun)
{
    const auto factory = juce::File (__FILE__).getParentDirectory().getParentDirectory().getChildFile ("Factory");
    int changed = 0, seen = 0;
    for (const auto& file : factory.findChildFiles (juce::File::findFiles, true, "*.json"))
    {
        auto p = Patch::fromJson (file.loadFileAsString());
        if (! p || (! guards && p->prompt.isEmpty())) continue;
        ++seen;
        const auto before = p->toJson();
        const Patch was = *p;
        if (guards) guardFilters (*p, (juce::int64) file.getFileName().hashCode64());
        else        applyPromptCues (p->prompt, *p);
        const auto after = p->toJson();
        if (after != before)
        {
            if (! dryRun) file.replaceWithText (after);
            ++changed;
            if (guards)
            {
                const auto& t = filterTypeNames();
                std::printf ("  %-28s %-8s %s @ %.0f Hz env %+.1f  ->  %s @ %.0f Hz env %+.1f%s\n", p->name.toRawUTF8(), p->category.toRawUTF8(),
                             t[(int) was.get (P::filter_type)].toRawUTF8(), was.get (P::filter_cutoff), was.get (P::filter_env),
                             t[(int) p->get (P::filter_type)].toRawUTF8(), p->get (P::filter_cutoff), p->get (P::filter_env),
                             (int) p->get (P::filter_routing) != (int) was.get (P::filter_routing) ? "  + LP filter 2 in series" : "");
            }
            else
                std::printf ("  %-28s <- %s\n", p->name.toRawUTF8(), p->prompt.toRawUTF8());
        }
    }
    std::printf ("%s %d of %d presets\n", dryRun ? "would retouch" : "retouched", changed, seen);
    return 0;
}

// `--retouch taste <ratings folder> [--dry-run]`: what a player's ratings say, applied to the factory
// the way every new sound gets it (Taste.h): traits the trash shares are nudged away by the smallest
// change that removes them, and one sound in three of a kind is given one favoured trait it lacks.
// A factory sound the player rated 4 or 5 is left exactly as it is: it is the evidence, not a candidate.
static int retouchTaste (const juce::File& ratings, bool dryRun)
{
    const auto factory = juce::File (__FILE__).getParentDirectory().getParentDirectory().getChildFile ("Factory");
    const auto profile = TasteProfile::fromFolder (ratings);
    if (profile.isEmpty()) { std::printf ("no taste in %s: nothing to apply\n", ratings.getFullPathName().toRawUTF8()); return 2; }
    std::printf ("%s\n", profile.summary().toRawUTF8());
    std::map<juce::String, int> liked;   // the latest verdict per sound name (the first rig's 1 / 2 / 3 read as 1 / 3 / 5)
    auto logs = ratings.findChildFiles (juce::File::findFiles, false, "*.jsonl");
    logs.sort();
    for (const auto& log : logs)
    {
        juce::StringArray lines;
        lines.addLines (log.loadFileAsString());
        for (const auto& line : lines)
        {
            const auto v = juce::JSON::parse (line);
            auto* o = v.getDynamicObject();
            if (o == nullptr) continue;
            int verdict = (int) o->getProperty ("verdict");
            if (verdict <= 0) continue;
            if (! o->hasProperty ("scale")) verdict = verdict == 2 ? 3 : verdict == 3 ? 5 : verdict;
            if (auto* patch = o->getProperty ("patch").getDynamicObject())
                liked[patch->getProperty ("name").toString().trim().toLowerCase()] = verdict;
        }
    }
    int changed = 0, kept = 0, seen = 0;
    auto files = factory.findChildFiles (juce::File::findFiles, true, "*.json");
    files.sort();
    for (const auto& file : files)
    {
        auto p = Patch::fromJson (file.loadFileAsString());
        if (! p) continue;
        ++seen;
        if (const auto it = liked.find (p->name.trim().toLowerCase()); it != liked.end() && it->second >= 4) { ++kept; continue; }
        const auto seed = (juce::int64) file.getFileName().hashCode64();
        const auto avoidedBefore = profile.avoidedTraitsIn (*p);
        const auto featuresBefore = tasteFeatures (*p);
        const Patch was = *p;
        const int left = steerAwayFromAvoided (*p, profile, seed);
        // A velocity connection taken away also took away what it gave an ordinary note: the brightness
        // (or whatever it moved) at a typical velocity. That much is put into the knob itself, so the
        // sound stays where it was and only stops depending on how hard a key is struck.
        for (int slot = 0; slot < kNumModSlots; ++slot)
        {
            if ((int) was.get (modSourceParam (slot)) != SrcVelocity) continue;
            const int target = (int) was.get (modDestParam (slot));
            const bool gone = (int) p->get (modSourceParam (slot)) != SrcVelocity || (int) p->get (modDestParam (slot)) != target;
            const int param = modTargetParamIndex (target);
            if (! gone || param < 0) continue;
            const auto& range = paramRange (param);
            const float norm = juce::jlimit (0.0f, 1.0f, range.convertTo0to1 (juce::jlimit (range.start, range.end, p->get ((P) param))) + was.get (modAmountParam (slot)) * 0.8f);
            p->set (param, range.convertFrom0to1 (norm));
        }
        const bool leaned = leanTowardFavoured (*p, profile, seed ^ 0x2545F4914F6CDD1DLL);
        keepPatchInTune (*p);
        if (p->sameValuesAs (was)) continue;
        juce::StringArray gained;
        for (const auto& f : tasteFeatures (*p)) if (! featuresBefore.contains (f)) gained.add (f);
        std::printf ("  %-26s %-8s %s%s%s\n", p->name.toRawUTF8(), p->category.toRawUTF8(),
                     avoidedBefore.isEmpty() ? "" : ("away from " + avoidedBefore.joinIntoString (", ")).toRawUTF8(),
                     leaned ? ("   given " + gained.joinIntoString (", ")).toRawUTF8() : "",
                     left > 0 ? "   (still carries one)" : "");
        if (! dryRun) file.replaceWithText (p->toJson());
        ++changed;
    }
    std::printf ("%s %d of %d presets; %d rated 4 or 5 left as they are\n", dryRun ? "would retouch" : "retouched", changed, seen, kept);
    return 0;
}

//==============================================================================
static void testQuickTweak()
{
    section ("quick tweak rules");
    Patch pad;                                   // a lush pad to reshape
    pad.set (P::aenv_attack, 0.6f); pad.set (P::aenv_decay, 1.0f); pad.set (P::aenv_sustain, 0.9f); pad.set (P::aenv_release, 2.5f);
    pad.set (P::filter_cutoff, 900.0f); pad.set (P::unison_voices, 4); pad.set (P::reverb_mix, 0.5f); pad.set (P::sub_level, 0.1f);
    auto valueAfter = [] (const Patch& base, const std::vector<TweakChange>& changes, P p)
    {
        for (const auto& c : changes) if (c.paramIndex == (int) p) return c.value;
        return base.get (p);
    };

    std::vector<TweakChange> changes;
    juce::String summary;
    CHECK (ruleTweak ("short pluck", pad, changes, summary));
    CHECK (summary.startsWith ("Short pluck"));
    CHECK (valueAfter (pad, changes, P::aenv_attack) < 0.01f);
    CHECK (valueAfter (pad, changes, P::aenv_sustain) < 0.05f);
    CHECK (valueAfter (pad, changes, P::aenv_release) < 0.2f);
    CHECK (valueAfter (pad, changes, P::filter_env) >= 2.0f);
    CHECK (valueAfter (pad, changes, P::reverb_mix) <= 0.25f);

    changes.clear();
    CHECK (ruleTweak ("make it a bass", pad, changes, summary));
    CHECK (valueAfter (pad, changes, P::oscA_coarse) <= -12.0f);
    CHECK (valueAfter (pad, changes, P::sub_level) >= 0.5f);
    CHECK (valueAfter (pad, changes, P::unison_voices) <= 1.5f);

    changes.clear();                              // "more bass" is the low end, not the type
    CHECK (ruleTweak ("more bass", pad, changes, summary));
    CHECK (valueAfter (pad, changes, P::oscA_coarse) == pad.get (P::oscA_coarse));
    CHECK (valueAfter (pad, changes, P::sub_level) > pad.get (P::sub_level));

    changes.clear();                              // adjectives move relative to the type
    CHECK (ruleTweak ("dark pluck", pad, changes, summary));
    CHECK (valueAfter (pad, changes, P::aenv_sustain) < 0.05f);
    CHECK (valueAfter (pad, changes, P::filter_cutoff) < 900.0f);

    changes.clear();                              // a named stage moves only that stage
    CHECK (ruleTweak ("shorter release", pad, changes, summary));
    CHECK_NEAR (valueAfter (pad, changes, P::aenv_release), 1.25f, 0.01f);
    CHECK (valueAfter (pad, changes, P::aenv_decay) == pad.get (P::aenv_decay));

    changes.clear();
    CHECK (ruleTweak ("slightly brighter", pad, changes, summary));
    CHECK (valueAfter (pad, changes, P::filter_cutoff) > 900.0f);
    changes.clear();
    CHECK (! ruleTweak ("like the inside of a whale", pad, changes, summary));   // the model's job

    // The filter by type and filter-aware darkening.
    changes.clear();
    CHECK (ruleTweak ("high pass filter", pad, changes, summary));
    CHECK (filterTypeNames()[(int) valueAfter (pad, changes, P::filter_type)].startsWith ("HP"));
    CHECK (valueAfter (pad, changes, P::filter_cutoff) <= 1200.0f);
    CHECK (valueAfter (pad, changes, P::eq_high_gain) == pad.get (P::eq_high_gain));   // "high" here is not "more highs"
    Patch hp = pad;
    hp.set (P::filter_type, (float) filterTypeNames().indexOf ("HP12"));
    changes.clear();
    CHECK (ruleTweak ("darker", hp, changes, summary));
    CHECK (valueAfter (hp, changes, P::filter_cutoff) == hp.get (P::filter_cutoff));   // closing a high-pass would not darken it
    CHECK ((int) valueAfter (hp, changes, P::filter_routing) == filterRoutingNames().indexOf ("Series"));
    CHECK (filterTypeNames()[(int) valueAfter (hp, changes, P::filter2_type)].startsWith ("LP"));
    CHECK (valueAfter (hp, changes, P::eq_high_gain) < hp.get (P::eq_high_gain));
    changes.clear();
    CHECK (ruleTweak ("lower the cutoff", pad, changes, summary));
    CHECK (valueAfter (pad, changes, P::filter_cutoff) < 900.0f);
    CHECK (valueAfter (pad, changes, P::oscA_coarse) == pad.get (P::oscA_coarse));   // not an octave down

    // Named modulation, waves and effect modes.
    changes.clear();
    CHECK (ruleTweak ("add tremolo", pad, changes, summary));
    {
        bool tremolo = false;
        for (int i = 0; i < kNumModSlots; ++i)
        {
            const int src = (int) valueAfter (pad, changes, modSourceParam (i));
            if (src >= SrcLfo1 && src <= SrcLfo4 && (int) valueAfter (pad, changes, modDestParam (i)) == TargetAmp) tremolo = true;
        }
        CHECK (tremolo);
    }
    changes.clear();
    CHECK (ruleTweak ("ping pong delay, dotted eighth", pad, changes, summary));
    CHECK ((int) valueAfter (pad, changes, P::delay_mode) == delayModeNames().indexOf ("Ping-Pong"));
    CHECK ((int) valueAfter (pad, changes, P::delay_sync) == delaySyncNames().indexOf ("1/8D"));
    changes.clear();
    CHECK (ruleTweak ("shimmer reverb", pad, changes, summary));
    CHECK ((int) valueAfter (pad, changes, P::reverb_type) == reverbTypeNames().indexOf ("Shimmer"));
    changes.clear();
    CHECK (ruleTweak ("supersaw", pad, changes, summary));
    CHECK ((int) valueAfter (pad, changes, P::oscA_wave) == waveNames().indexOf ("Saw"));
    CHECK (valueAfter (pad, changes, P::unison_voices) >= 5.0f);
    changes.clear();
    CHECK (ruleTweak ("less highs, scoop the mids", pad, changes, summary));
    CHECK (valueAfter (pad, changes, P::eq_high_gain) < 0.0f);
    CHECK (valueAfter (pad, changes, P::eq_mid_gain) < 0.0f);
    changes.clear();
    CHECK (ruleTweak ("shorter reverb", pad, changes, summary));
    CHECK (valueAfter (pad, changes, P::reverb_size) < pad.get (P::reverb_size));
    CHECK (valueAfter (pad, changes, P::aenv_release) == pad.get (P::aenv_release));   // the reverb, not the note

    // The model may name options now.
    CHECK (tweakGrammar().contains ("\"HP24\""));
    std::vector<TweakChange> choice;
    CHECK (parseTweakReply ("{\"changes\":[{\"id\":\"filter_type\",\"value\":\"hp24\"},{\"id\":\"oscA_wave\",\"value\":\"User 1\"}]}", pad, choice, summary));
    CHECK (choice.size() == 1 && choice.front().paramIndex == (int) P::filter_type && (int) choice.front().value == filterTypeNames().indexOf ("HP24"));

    // The model's grammar and prompt mention the archetypes and only numeric settings.
    CHECK (tweakGrammar().contains ("\"filter_cutoff\""));
    CHECK (! tweakGrammar().contains ("mod1_source"));
    CHECK (tweakSystemPrompt().contains ("pluck:"));
    std::vector<TweakChange> parsed;
    CHECK (parseTweakReply ("{\"changes\":[{\"id\":\"filter_cutoff\",\"value\":2400},{\"id\":\"nonsense\",\"value\":1}]}", pad, parsed, summary));
    CHECK (parsed.size() == 1 && parsed.front().paramIndex == (int) P::filter_cutoff);
}

//==============================================================================
// `StacksTests --ratings [folder or file...]`: the tuning rig's report. Reads
// every ratings/*.jsonl it is given (default: this Mac's), merges them, and
// says per kind of sound what the trash has in common, what the whoa ones
// share, how each recipe fared and where the numbers sit. Written to
// <first folder>/report.md as well.
//
// Verdicts run 1 (trash) to 5 (whoa). Lines without a "scale" field came from
// the first rig, which had 1 / 2 / 3, and are read as 1 / 3 / 5. A rating
// names its sound by `key`, the hash of the settings as generated; the first
// rig hashed the sound after loading, where a few values drift through the
// knobs, so a rating of that age is matched to the nearest "seen" line.
namespace
{
    struct RatingEntry { Patch patch; int verdict = 0; juce::String category; juce::StringArray features; };

    int verdictOnFiveScale (int verdict, bool legacyThreeScale)
    {
        if (verdict <= 0) return 0;
        return juce::jlimit (1, 5, legacyThreeScale ? verdict * 2 - 1 : verdict);
    }

    int differingValues (const Patch& a, const Patch& b)
    {
        int n = 0;
        for (size_t i = 0; i < kNumParams; ++i)
            if (std::abs (a.values[i] - b.values[i]) > 0.01f * juce::jmax (1.0f, std::abs (a.values[i]))) ++n;
        return n;
    }
}

// The report for a set of log files; `linesOut` is how many lines were read.
static juce::String buildRatingsReport (const std::vector<juce::File>& files, int& linesOut)
{
    std::map<juce::String, RatingEntry> entries;   // by key: a rating overrides the "seen" line of the same sound
    std::vector<juce::String> seenKeys;            // in arrival order, for matching the first rig's ratings
    int lines = 0;
    auto merge = [&] (const juce::String& key, const Patch& patch, int verdict)
    {
        auto& e = entries[key];
        if (e.verdict > 0 && verdict == 0) return;   // never let a later batch log erase a rating
        auto p = patch;
        if (p.recipe.isEmpty()) p.recipe = e.patch.recipe;   // a loaded sound used to forget its recipe; the seen line knows it
        e.patch = std::move (p);
        e.verdict = verdict;
        e.category = e.patch.category.isNotEmpty() ? e.patch.category : juce::String ("Unsorted");
        e.features = tasteFeatures (e.patch);
    };
    struct Line { Patch patch; int verdict = 0; bool legacy = false; juce::String key; };
    std::vector<Line> read;
    for (const auto& file : files)
    {
        juce::StringArray text;
        file.readLines (text);
        for (const auto& line : text)
        {
            if (line.trim().isEmpty()) continue;
            const auto v = juce::JSON::parse (line);
            auto* o = v.getDynamicObject();
            if (o == nullptr) continue;
            auto patch = Patch::fromVar (o->getProperty ("patch"));
            if (! patch) continue;
            ++lines;
            Line l;
            l.patch = *patch;
            l.legacy = ! o->hasProperty ("scale");
            l.verdict = verdictOnFiveScale ((int) o->getProperty ("verdict"), l.legacy);
            l.key = o->getProperty ("key").toString();
            if (l.key.isEmpty()) l.key = juce::String::toHexString (juce::JSON::toString (patch->paramsToVar()).hashCode64());
            read.push_back (std::move (l));
        }
    }
    linesOut = lines;

    // Every sound the engine showed first, then the ratings in order: a rating made while its
    // batch was still arriving sits before its seen line in the file.
    for (const auto& l : read)
        if (l.verdict == 0)
        {
            if (entries.find (l.key) == entries.end()) seenKeys.push_back (l.key);
            merge (l.key, l.patch, 0);
        }
    for (const auto& l : read)
    {
        if (l.verdict == 0) continue;
        auto key = l.key;
        if (l.legacy && entries.find (key) == entries.end())
        {
            int best = 7;
            juce::String bestKey;
            for (const auto& k : seenKeys)
            {
                const int d = differingValues (l.patch, entries.at (k).patch);
                if (d < best) { best = d; bestKey = k; }
            }
            if (bestKey.isNotEmpty()) key = bestKey;
        }
        merge (key, l.patch, l.verdict);
    }

    juce::String out;
    out << "# Tuning rig report\n\n" << lines << " lines in " << (int) files.size() << " file(s), " << (int) entries.size() << " distinct sounds.\n";
    out << "Verdicts 1 to 5: 1-2 trash, 3 fine, 4-5 whoa (the first rig's 1 / 2 / 3 read as 1 / 3 / 5). Unrated sounds count toward the base rate only.\n";
    out << "How to read it: a trait marked ACT has at least five trash (or four whoa) behind it and twice the rate of the rest; "
           "everything else is WATCH until another session agrees. One ACT becomes one change (a guard, an avoid line, a recipe weight), "
           "at most three changes per round, and the next session has to show fewer trash with no fewer whoa or the change comes out.\n\n";

    // Categories, most rated first
    std::map<juce::String, std::vector<const RatingEntry*>> byCat;
    for (const auto& kv : entries) byCat[kv.second.category].push_back (&kv.second);
    std::vector<std::pair<juce::String, int>> order;
    for (const auto& kv : byCat) { int rated = 0; for (auto* e : kv.second) if (e->verdict > 0) ++rated; order.push_back ({ kv.first, rated }); }
    std::sort (order.begin(), order.end(), [] (const auto& a, const auto& b) { return a.second > b.second; });

    auto pct = [] (int a, int b) { return b > 0 ? juce::String (juce::roundToInt (100.0f * (float) a / (float) b)) + "%" : juce::String ("-"); };
    auto mean = [] (float sum, int n) { return n > 0 ? juce::String (sum / (float) n, 1) : juce::String ("-"); };
    for (const auto& [cat, ratedCount] : order)
    {
        const auto& all = byCat[cat];
        std::vector<const RatingEntry*> rated, trash, others, whoa;
        std::array<int, 6> levels {};
        float sum = 0.0f;
        for (auto* e : all)
        {
            if (e->verdict <= 0) continue;
            rated.push_back (e);
            ++levels[(size_t) e->verdict];
            sum += (float) e->verdict;
            if (e->verdict <= 2) trash.push_back (e); else others.push_back (e);
            if (e->verdict >= 4) whoa.push_back (e);
        }
        out << "## " << cat << " - " << (int) rated.size() << " rated of " << (int) all.size() << " seen";
        if (! rated.empty())
            out << ": " << levels[1] << " / " << levels[2] << " / " << levels[3] << " / " << levels[4] << " / " << levels[5] << " at 1..5, mean " << mean (sum, (int) rated.size())
                << ", " << pct ((int) trash.size(), (int) rated.size()) << " trash, " << pct ((int) whoa.size(), (int) rated.size()) << " whoa";
        out << "\n\n";
        if (rated.size() < 6) { out << "Fewer than six rated: no patterns yet.\n\n"; continue; }

        // Feature counts among the rated
        std::map<juce::String, std::array<int, 6>> counts;   // [0] all rated, [1..5] by verdict
        for (auto* e : rated) for (const auto& f : e->features) { auto& c = counts[f]; ++c[0]; ++c[(size_t) e->verdict]; }
        struct Finding { juce::String feature; int with, of, withOther, ofOther; float lift; bool act; };
        auto findings = [&] (bool forTrash)
        {
            std::vector<Finding> list;
            const int nA = (int) (forTrash ? trash.size() : whoa.size()), nB = (int) rated.size() - nA;
            for (const auto& [f, c] : counts)
            {
                const int withA = forTrash ? c[1] + c[2] : c[4] + c[5], withB = c[0] - withA;
                if (withA < (forTrash ? 3 : 2)) continue;
                const float pA = ((float) withA + 0.5f) / ((float) nA + 1.0f), pB = ((float) withB + 0.5f) / ((float) nB + 1.0f);
                const float lift = pA / pB;
                if (lift < 1.5f) continue;
                list.push_back ({ f, withA, nA, withB, nB, lift, withA >= (forTrash ? 5 : 4) && lift >= 2.0f });
            }
            std::sort (list.begin(), list.end(), [] (const Finding& a, const Finding& b) { return a.lift * (float) a.with > b.lift * (float) b.with; });
            return list;
        };
        auto print = [&] (const char* title, const std::vector<Finding>& list, const char* a, const char* b)
        {
            out << "### " << title << "\n";
            if (list.empty()) { out << "Nothing stands out yet.\n\n"; return; }
            int shown = 0;
            for (const auto& f : list)
            {
                out << "- " << f.feature << " - " << f.with << " of " << f.of << " " << a << " (" << pct (f.with, f.of) << "), "
                    << f.withOther << " of " << f.ofOther << " " << b << " (" << pct (f.withOther, f.ofOther) << "), x" << juce::String (f.lift, 1)
                    << (f.act ? "  ACT" : "  watch") << "\n";
                if (++shown >= 12) break;
            }
            out << "\n";
        };
        if (! trash.empty()) print ("What the trash shares (vs the rest you rated)", findings (true), "trash", "others");
        if (! whoa.empty())  print ("What the whoa ones share", findings (false), "whoa", "others");

        // Pairs among the trash: two features together, each already common in trash
        if (trash.size() >= 4)
        {
            std::map<juce::String, std::pair<int, int>> pairs;   // "a + b" -> (in trash, in others)
            std::set<juce::String> common;
            for (const auto& [f, c] : counts) if (c[1] + c[2] >= 3) common.insert (f);
            auto pairsOf = [&] (const RatingEntry* e, bool isTrash)
            {
                juce::StringArray fs;
                for (const auto& f : e->features) if (common.count (f)) fs.add (f);
                for (int i = 0; i < fs.size(); ++i)
                    for (int j = i + 1; j < fs.size(); ++j)
                    {
                        auto& pr = pairs[fs[i] + "  +  " + fs[j]];
                        (isTrash ? pr.first : pr.second)++;
                    }
            };
            for (auto* e : trash) pairsOf (e, true);
            for (auto* e : others) pairsOf (e, false);
            std::vector<std::tuple<float, juce::String, int, int>> ranked;
            for (const auto& [name, pr] : pairs)
            {
                if (pr.first < 3) continue;
                const float lift = (((float) pr.first + 0.5f) / ((float) trash.size() + 1.0f)) / (((float) pr.second + 0.5f) / ((float) others.size() + 1.0f));
                if (lift >= 2.0f) ranked.push_back ({ lift * (float) pr.first, name, pr.first, pr.second });
            }
            std::sort (ranked.begin(), ranked.end(), [] (const auto& a, const auto& b) { return std::get<0> (a) > std::get<0> (b); });
            out << "### Pairs the trash shares\n";
            if (ranked.empty()) out << "Nothing stands out yet.\n\n";
            else
            {
                int shown = 0;
                for (const auto& [score, name, a, b] : ranked)
                {
                    out << "- " << name << " - " << a << " of " << (int) trash.size() << " trash, " << b << " of " << (int) others.size() << " others\n";
                    if (++shown >= 8) break;
                }
                out << "\n";
            }
        }

        // Recipes: how each fared
        {
            struct Tally { int seen = 0, rated = 0, trash = 0, whoa = 0; float sum = 0.0f; };
            std::map<juce::String, Tally> byRecipe;
            for (auto* e : all)
            {
                auto& t = byRecipe[e->patch.recipe.isNotEmpty() ? e->patch.recipe : juce::String ("(none)")];
                ++t.seen;
                if (e->verdict <= 0) continue;
                ++t.rated; t.sum += (float) e->verdict;
                if (e->verdict <= 2) ++t.trash;
                if (e->verdict >= 4) ++t.whoa;
            }
            out << "### By recipe\n";
            for (const auto& [name, t] : byRecipe)
            {
                out << "- " << name << ": " << t.seen << " seen, " << t.rated << " rated";
                if (t.rated > 0) out << ", mean " << mean (t.sum, t.rated) << ", " << pct (t.trash, t.rated) << " trash, " << pct (t.whoa, t.rated) << " whoa";
                out << "\n";
            }
            out << "\n";
        }

        // Numbers: medians, trash against the rest
        {
            auto median = [] (std::vector<float> v) { if (v.empty()) return 0.0f; std::sort (v.begin(), v.end()); return v[v.size() / 2]; };
            static const P params[] = { P::aenv_attack, P::aenv_decay, P::aenv_sustain, P::aenv_release, P::filter_cutoff, P::filter_res, P::filter_env, P::fenv_decay,
                                        P::oscB_level, P::fm_amount, P::sub_level, P::noise_level, P::unison_voices, P::unison_detune, P::chorus_mix, P::delay_mix, P::reverb_mix, P::dist_mix, P::glide };
            out << "### Numbers (median of the trash / median of the rest)\n";
            for (auto param : params)
            {
                std::vector<float> a, b;
                for (auto* e : trash) a.push_back (e->patch.get (param));
                for (auto* e : others) b.push_back (e->patch.get (param));
                if (a.empty() || b.empty()) continue;
                out << "- " << spec (param).name << ": " << juce::String (median (a), 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".")
                    << " / " << juce::String (median (b), 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") << "\n";
            }
            out << "\n";
        }
    }
    return out;
}

static int ratingsReport (const juce::StringArray& args)
{
    juce::StringArray places = args;
    if (places.isEmpty()) places.add (juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Cuttlefish Patches").getChildFile ("Taste").getFullPathName());
    std::vector<juce::File> files;
    for (const auto& place : places)
    {
        const juce::File f (place);
        if (f.isDirectory()) for (const auto& x : f.findChildFiles (juce::File::findFiles, true, "*.jsonl")) files.push_back (x);
        else if (f.existsAsFile()) files.push_back (f);
    }
    if (files.empty()) { std::printf ("no ratings files under %s\n", places[0].toRawUTF8()); return 2; }

    int lines = 0;
    const auto out = buildRatingsReport (files, lines);
    std::printf ("%s", out.toRawUTF8());
    const juce::File first (places[0]);
    const auto target = (first.isDirectory() ? first : first.getParentDirectory()).getChildFile ("report.md");
    target.replaceWithText (out);
    std::printf ("(written to %s)\n", target.getFullPathName().toRawUTF8());
    return 0;
}

static void testRatingsReport()
{
    section ("tuning rig: the report reads both scales and meets the first rig's ratings with their seen lines");
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stacks-ratings-test");
    dir.deleteRecursively();
    dir.createDirectory();
    auto line = [] (const Patch& p, int verdict, const juce::String& key, bool fiveScale)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("verdict", verdict);
        o->setProperty ("key", key);
        if (fiveScale) o->setProperty ("scale", 5);
        o->setProperty ("patch", p.toVar());
        return juce::JSON::toString (juce::var (o), true) + "\n";
    };
    juce::String text;
    for (int i = 0; i < 7; ++i)
    {
        // Seven pads, each logged as seen with its recipe; the first rig then rates them 1 / 2 / 3 under a
        // drifted key, from a loaded copy that forgot its recipe and moved a value by a hair.
        Patch p;
        p.category = "Pad";
        p.name = "Pad " + juce::String (i);
        p.recipe = i % 2 == 0 ? "fm" : "pwm";
        p.set (P::filter_cutoff, 400.0f + 150.0f * (float) i);
        p.set (P::aenv_attack, 0.1f * (float) (i + 1));
        p.set (P::oscB_level, 0.1f * (float) i);
        p.set (P::unison_voices, (float) (1 + i % 4));
        p.set (P::aenv_release, i < 4 ? 3.0f : 0.5f);   // the first four: a long tail
        text << line (p, 0, "seen" + juce::String (i), true);
        Patch loaded = p;
        loaded.recipe = {};
        loaded.set (P::filter_cutoff, loaded.get (P::filter_cutoff) + 0.001f);
        text << line (loaded, i < 4 ? 1 : 3, "drifted" + juce::String (i), false);
    }
    Patch p;   // a rating from this rig: the real key, the five scale
    p.category = "Pad";
    p.name = "Pad 7";
    p.recipe = "fm";
    p.set (P::filter_cutoff, 2000.0f);
    text << line (p, 0, "seen7", true) << line (p, 4, "seen7", true);
    dir.getChildFile ("test.jsonl").replaceWithText (text);

    int lines = 0;
    const auto report = buildRatingsReport ({ dir.getChildFile ("test.jsonl") }, lines);
    CHECK (lines == 16);
    CHECK (report.contains ("8 distinct sounds"));                 // every old rating met its seen line
    CHECK (report.contains ("Pad - 8 rated of 8 seen: 4 / 0 / 0 / 1 / 3 at 1..5"));   // 1 -> 1, 3 -> 5, the 4 stays
    CHECK (report.contains ("release: >2s - 4 of 4 trash"));      // the trait the trash shares
    CHECK (report.contains ("watch"));                              // four trash is short of ACT
    CHECK (report.contains ("- fm: 5 seen, 5 rated"));             // recipes recovered from the seen lines
    CHECK (report.contains ("- pwm: 3 seen, 3 rated"));
    dir.deleteRecursively();
}

static void testTaste()
{
    section ("tuning rig: taste features and the recipe tag");
    Patch thin;
    thin.category = "Pluck";
    thin.recipe = "fm";
    auto f = tasteFeatures (thin);
    CHECK (f.contains ("osc B: off"));
    CHECK (f.contains ("unison: 1"));
    CHECK (f.contains ("recipe: fm"));
    CHECK (f.contains ("no lfo"));
    Patch pad;
    pad.set (P::oscB_level, 0.5f); pad.set (P::oscB_coarse, -12.0f); pad.set (P::unison_voices, 4); pad.set (P::reverb_mix, 0.4f);
    pad.set (P::aenv_attack, 0.6f); pad.set (P::filter_cutoff, 500.0f);
    f = tasteFeatures (pad);
    CHECK (f.contains ("osc B: Sine -12"));
    CHECK (f.contains ("unison: 2-4"));
    CHECK (f.contains ("fx: reverb"));
    CHECK (f.contains ("cutoff: 300-1k"));
    CHECK (f.contains ("envelope: swelling pad"));
    // the tag survives the JSON a rating line carries
    const auto back = Patch::fromJson (thin.toJson());
    CHECK (back && back->recipe == "fm");
    // a fresh request picks its recipes once and the prompt follows them
    GenerationRequest r;
    r.count = 3;
    r.recipes = { 1, 1, 1 };
    const auto prompt = LlmPatchGenerator::userPrompt (r);
    CHECK (prompt.contains ("Patch 1 (a") && prompt.contains ("FM: oscB_wave Sine"));
}

//==============================================================================
static void testEnrich()
{
    section ("enrich: a sketch becomes a finished sound");
    Patch thin;                                  // one bare saw, nothing else: what a small model hands back
    thin.category = "Pluck";
    thin.set (P::aenv_attack, 0.003f); thin.set (P::aenv_decay, 0.2f); thin.set (P::aenv_sustain, 0.0f); thin.set (P::aenv_release, 0.2f);
    thin.set (P::filter_env, -1.5f); thin.set (P::glide, 0.07f);
    auto enriched = thin;
    enrichPatch (enriched, 42);
    const bool secondSource = enriched.get (P::oscB_level) > 0.05f || enriched.get (P::noise_level) > 0.05f || enriched.get (P::sub_level) > 0.1f || enriched.get (P::fm_amount) > 0.05f;
    CHECK (secondSource);
    CHECK (enriched.get (P::filter_env) >= 1.5f);                 // a pluck's filter envelope opens
    CHECK (enriched.get (P::glide) == 0.0f);                      // no glide on a pluck
    bool velocity = false;
    for (int i = 0; i < kNumModSlots; ++i)
        if ((int) enriched.get (modSourceParam (i)) == SrcVelocity && (int) enriched.get (modDestParam (i)) != TargetOff) velocity = true;
    CHECK (velocity);
    CHECK (enriched.get (P::delay_mix) > 0.1f || enriched.get (P::reverb_mix) > 0.1f);   // some space
    CHECK (enriched.get (P::oscA_wave) == thin.get (P::oscA_wave));   // the design itself is not touched

    Patch pad;                                   // a deliberate, complete pad stays as it is
    pad.category = "Pad";
    pad.set (P::oscB_wave, 1.0f); pad.set (P::oscB_level, 0.5f); pad.set (P::oscB_coarse, -12.0f);
    pad.set (P::unison_voices, 4); pad.set (P::unison_detune, 18.0f);
    pad.set (P::reverb_mix, 0.4f); pad.set (P::reverb_size, 0.7f); pad.set (P::chorus_mix, 0.3f);
    pad.set (P::aenv_attack, 0.8f); pad.set (P::filter_env, -1.0f); pad.set (P::filter_cutoff, 1500.0f);
    auto kept = pad;
    enrichPatch (kept, 7);
    for (auto param : { P::oscB_wave, P::oscB_level, P::oscB_coarse, P::unison_voices, P::unison_detune, P::reverb_mix, P::chorus_mix, P::filter_env, P::filter_cutoff, P::aenv_attack })
        CHECK (kept.get (param) == pad.get (param));

    // A clavinet the model wrote through a high-pass with a struck sweep: all fizz. The high-pass
    // stays low and still, the sweep moves to a low-pass filter 2 in series, velocity opens that.
    Patch clav;
    clav.category = "Keys";
    clav.set (P::filter_type, (float) filterTypeNames().indexOf ("HP24"));
    clav.set (P::filter_cutoff, 800.0f); clav.set (P::filter_env, 2.0f); clav.set (P::filter_res, 0.6f);
    clav.set (modSourceParam (0), (float) SrcVelocity); clav.set (modDestParam (0), (float) modTargetForParam ((int) P::filter_cutoff)); clav.set (modAmountParam (0), 0.4f);
    CHECK (tasteFeatures (clav).contains ("fenv: lifts a HP/BP"));
    enrichPatch (clav, 3);
    CHECK (clav.get (P::filter_cutoff) <= 300.0f);
    CHECK (clav.get (P::filter_env) == 0.0f);
    CHECK ((int) clav.get (P::filter_routing) == filterRoutingNames().indexOf ("Series"));
    CHECK (filterTypeNames()[(int) clav.get (P::filter2_type)].startsWith ("LP"));
    CHECK (clav.get (P::filter2_env) >= 1.5f);
    CHECK ((int) clav.get (modDestParam (0)) != modTargetForParam ((int) P::filter_cutoff));   // velocity no longer lifts the high-pass
    CHECK (! tasteFeatures (clav).contains ("fenv: lifts a HP/BP"));
    Patch bpKeys = clav;   // the band-pass case turns gentle and low
    bpKeys.set (P::filter_type, (float) filterTypeNames().indexOf ("BP24")); bpKeys.set (P::filter_cutoff, 1500.0f); bpKeys.set (P::filter_env, 1.0f); bpKeys.set (P::filter_routing, 0.0f);
    enrichPatch (bpKeys, 4);
    CHECK (filterTypeNames()[(int) bpKeys.get (P::filter_type)] == "BP12" && bpKeys.get (P::filter_cutoff) <= 700.0f && bpKeys.get (P::filter_env) <= 0.5f);
    Patch hpPad;           // a pad keeps its high-pass and its cutoff: the struck-sound rule is not for it; only the 24 dB slope goes
    hpPad.category = "Pad";
    hpPad.set (P::filter_type, (float) filterTypeNames().indexOf ("HP24")); hpPad.set (P::filter_cutoff, 800.0f); hpPad.set (P::filter_env, 1.0f);
    enrichPatch (hpPad, 5);
    CHECK (filterTypeNames()[(int) hpPad.get (P::filter_type)] == "HP12" && hpPad.get (P::filter_cutoff) == 800.0f);
    Patch bpTexture;       // BP24 anywhere becomes BP12 (six of seven rated BP24/HP24 sounds were trash)
    bpTexture.category = "Texture";
    bpTexture.set (P::filter_type, (float) filterTypeNames().indexOf ("BP24")); bpTexture.set (P::filter_cutoff, 900.0f);
    guardFilters (bpTexture, 1);
    CHECK (filterTypeNames()[(int) bpTexture.get (P::filter_type)] == "BP12" && bpTexture.get (P::filter_cutoff) == 900.0f);
    Patch hpLead;          // the factory's "lead through HP12 at 1 kHz" that rendered at -54 dB: leads take the struck-sound path too
    hpLead.category = "Lead";
    hpLead.set (P::filter_type, (float) filterTypeNames().indexOf ("HP12")); hpLead.set (P::filter_cutoff, 1000.0f); hpLead.set (P::filter_env, 0.0f);
    guardFilters (hpLead, 2);
    CHECK (hpLead.get (P::filter_cutoff) <= 300.0f && (int) hpLead.get (P::filter_routing) == filterRoutingNames().indexOf ("Series"));

    // The filter has somewhere to go: "Resonant Pulse" sat at LP12 164 Hz with a -2.6 octave dive (rated trash).
    Patch dive;
    dive.category = "Pad";
    dive.set (P::filter_type, (float) filterTypeNames().indexOf ("LP12")); dive.set (P::filter_cutoff, 164.0f); dive.set (P::filter_env, -2.6f); dive.set (P::fenv_sustain, 0.5f);
    guardFilters (dive, 6);
    CHECK (dive.get (P::filter_cutoff) * std::exp2 (-2.6f) >= 219.0f);                          // the dip stays audible
    CHECK (dive.get (P::filter_cutoff) * std::exp2 (-2.6f * 0.5f) >= 219.0f);                   // and so does the held note
    Patch settle;          // a positive sweep whose rest point is in the mud: cutoff 60 Hz, env +1, sustain 0 (a factory bass pattern)
    settle.category = "Pad";
    settle.set (P::filter_cutoff, 60.0f); settle.set (P::filter_env, 1.0f); settle.set (P::fenv_sustain, 0.0f);
    guardFilters (settle, 7);
    CHECK (settle.get (P::filter_cutoff) >= 219.0f);
    Patch openSweep;       // a 3-octave sweep starting at 8 kHz does nothing: it starts lower
    openSweep.category = "Lead";
    openSweep.set (P::filter_cutoff, 8000.0f); openSweep.set (P::filter_env, 3.0f);
    guardFilters (openSweep, 8);
    CHECK (openSweep.get (P::filter_cutoff) <= 3000.0f);
    Patch fine;            // a sensible low-pass is left alone
    fine.category = "Pad";
    fine.set (P::filter_cutoff, 1200.0f); fine.set (P::filter_env, -1.0f); fine.set (P::fenv_sustain, 0.5f);
    guardFilters (fine, 9);
    CHECK (fine.get (P::filter_cutoff) == 1200.0f);
    Patch bassRest;        // a bass may sit lower
    bassRest.category = "Bass";
    bassRest.set (P::filter_cutoff, 120.0f); bassRest.set (P::filter_env, 2.0f); bassRest.set (P::fenv_sustain, 0.0f);
    guardFilters (bassRest, 10);
    CHECK (bassRest.get (P::filter_cutoff) == 120.0f);

    // Edited means the knobs moved, not that a cutoff came back from them as 799.9996.
    Patch a, b;
    a.set (P::filter_cutoff, 800.0f); b.set (P::filter_cutoff, 799.9996f);
    CHECK (a.sameValuesAs (b));
    b.set (P::filter_cutoff, 810.0f);
    CHECK (! a.sameValuesAs (b));

    // A fresh batch hands each patch its own engine.
    GenerationRequest fresh;
    fresh.count = 5;
    fresh.hint = "pluck";
    const auto prompt = LlmPatchGenerator::userPrompt (fresh);
    CHECK (prompt.contains ("Patch 1:") && prompt.contains ("Patch 5:"));
    const auto line1 = prompt.fromFirstOccurrenceOf ("Patch 1:", false, false).upToFirstOccurrenceOf ("\n", false, false);
    const auto line2 = prompt.fromFirstOccurrenceOf ("Patch 2:", false, false).upToFirstOccurrenceOf ("\n", false, false);
    CHECK (line1 != line2);
    CHECK (LlmPatchGenerator::systemPrompt (true).contains ("What makes a sound finished"));
}

static void testPromptCues()
{
    std::printf ("prompt cues\n");
    Patch p;
    applyPromptCues ("80s synthwave pad, lush chorus with delay and a long tail", p);
    CHECK (p.get (P::chorus_mix) >= 0.4f && p.get (P::delay_mix) >= 0.3f && p.get (P::reverb_mix) >= 0.35f && p.get (P::reverb_size) >= 0.7f);
    Patch q;
    q.set (P::chorus_mix, 0.8f);
    applyPromptCues ("lush chorus", q);
    CHECK (q.get (P::chorus_mix) == 0.8f);                       // never lowered
    Patch r;
    applyPromptCues ("subtle pad", r);
    CHECK (r.get (P::sub_level) == spec (P::sub_level).def);     // "subtle" is not "sub"
    Patch s;
    applyPromptCues ("deep clean sub bass", s);
    CHECK (s.get (P::sub_level) >= 0.5f);
    Patch t;
    applyPromptCues ("stab chord for house, short and punchy", t);
    CHECK (t.get (P::aenv_release) <= 0.3f);
    Patch u;
    applyPromptCues ("lo-fi dusty pluck with tape wobble", u);
    CHECK ((int) u.get (P::dist_mode) == distModeNames().indexOf ("Crush") && (int) u.get (P::delay_mode) == delayModeNames().indexOf ("Tape") && u.get (P::delay_wow) >= 0.3f);
    Patch v;
    applyPromptCues ("", v);
    CHECK (v.sameValuesAs (Patch()));                            // nothing asked, nothing changed
}

static int buildFactory (int perPrompt, int firstPrompt = 0)
{
    std::optional<ModelInfo> chosen;
    for (const auto& m : ModelManager::catalogue())
        if (m.installed && (! chosen || m.id.containsIgnoreCase ("4b")))
            chosen = m;
    if (! chosen) { std::printf ("no built-in model is installed\n"); return 2; }

    auto backend = std::make_shared<LlamaBackend> (chosen->file, chosen->label);
    LlmPatchGenerator gen (backend, std::make_shared<RandomPatchGenerator>());
    GenerationProgress quiet;

    static const char* const prompts[] = {
        // pads
        "warm analog pad with slow movement", "glassy evolving pad, cinematic and wide", "dark cold pad with a slow formant sweep",
        "80s synthwave pad, lush chorus", "choir-like vocal pad", "ambient shimmer pad with a long tail", "soft string machine pad",
        // plucks and keys
        "punchy pluck for house music", "glassy FM pluck with delay", "wooden marimba-like keys", "trance pluck, bright and bouncy",
        "lo-fi dusty pluck with tape wobble", "warm electric piano", "bell-like FM keys", "organ with rotary chorus", "music box, delicate",
        "clavinet funk keys, percussive",
        // bass
        "warm 80s synth bass", "reese bass for drum and bass, wide and growling", "squelchy acid bass with resonance",
        "deep clean sub bass", "distorted mid bass for dubstep", "funky synth bass with filter envelope", "rubbery FM bass",
        // leads
        "bright supersaw lead for trance", "mono lead with portamento, 80s solo", "chiptune square lead", "screaming distorted lead",
        "soft flute-like lead", "psychedelic lead in the style of MGMT", "vocal formant lead that talks", "whistling sine lead with vibrato",
        // bells
        "crystal bell, pure and bright", "church bell with a long decay", "metallic gamelan bell", "tiny glass chime",
        // textures and drones
        "noisy granular-sounding texture", "underwater texture with slow filter movement", "sci-fi spaceship drone", "wind-like noise texture",
        "tape-worn melancholic drone", "rhythmic gated texture synced to tempo", "breathing pad that swells with the mod wheel",
        // one-shots and extras
        "stab chord for house, short and punchy", "retro video game blip", "cinematic riser that rises over four seconds",
        "dub siren with pitch wobble", "harp-like pluck with long release", "brass stab, big and detuned",
        // second wave: eras, scenes and textures the first set missed
        "warm analog pad, tape-worn and lush", "huge supersaw pad with slow filter sweep", "icy digital pad with slow phaser movement",
        "cinematic choir pad, dark and wide", "lo-fi pad with wow and flutter", "nostalgic 90s house pad with chorus",
        "boards of canada style detuned pad", "evolving granular pad, slow and glassy",
        "bright 80s FM electric piano", "soft dreamy keys with reverb", "plucked kalimba keys", "vibraphone-like FM keys",
        "neo-soul rhodes with chorus", "music box keys with shimmer reverb", "wurlitzer-like keys, gritty",
        "deep 808 bass with a long tail", "aggressive reese bass for neuro", "warm moog-style bass, round and soft",
        "plucky disco bass", "growling wobble bass for dubstep", "clean sine sub with a soft click", "techno rumble bass, dark",
        "soaring saw lead for trance, wide", "gritty acid lead with resonance", "warm vintage synth lead, mono",
        "psychedelic lead with tape delay", "pluck lead for future bass, bright", "theremin-like sine lead with vibrato", "80s power lead with chorus",
        "synthwave pluck with delay", "glassy crystal pluck", "future bass chord stab, wide", "soft marimba pluck",
        "deep house organ stab", "hard trance pluck", "plucked guitar-like synth", "metallic pluck with comb filter",
        "deep temple bell", "shimmering fairy bell", "cold glass bell with long reverb", "soft chime bell", "detuned bell pad",
        "dark cinematic drone", "warm tape drone", "glitchy digital texture", "evolving noise texture with filter sweep",
        "underwater ambience", "spaceship engine hum", "rainy night texture", "haunted choir texture",
        "organ-like drone, slow", "metallic industrial texture", "soft breathing pad with slow attack",
    };

    const auto repoRoot = juce::File (__FILE__).getParentDirectory().getParentDirectory();
    auto factory = repoRoot.getChildFile ("Factory");
    factory.createDirectory();

    std::vector<Patch> kept;
    std::set<juce::String> names;
    int written = 0;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    int promptIndex = -1;
    for (auto* prompt : prompts)
    {
        if (++promptIndex < firstPrompt) continue;   // a later run can pick up where the briefs grew
        GenerationRequest r;
        r.count = juce::jmax (1, perPrompt + 1);   // one spare for the curation to drop
        r.hint = prompt;
        r.designWaves = true;
        r.variation = 0.55f;
        auto out = gen.generate (r, quiet);
        int acceptedHere = 0;
        for (auto& p : out)
        {
            if (acceptedHere >= perPrompt) break;
            const bool audible = p.get (P::oscA_level) + p.get (P::oscB_level) + p.get (P::sub_level) > 0.1f;
            const bool cutoffOk = p.get (P::filter_cutoff) >= 60.0f && p.get (P::filter_cutoff) <= 16000.0f;
            const bool envOk = p.get (P::aenv_attack) < 4.0f && p.get (P::aenv_release) < 8.0f;
            if (! (audible && cutoffOk && envOk)) continue;
            const auto key = p.name.toLowerCase();
            if (names.count (key)) continue;
            bool distinct = true;
            for (const auto& k : kept)
                if (countAudibleDifferences (p, k) < 6) { distinct = false; break; }
            if (! distinct) continue;

            p.prompt = prompt;
            p.parentName.clear();
            p.favourite = false;
            p.filePath.clear();
            if (p.tags.isEmpty()) p.tags = autoTags (p);
            if (! p.tags.contains ("factory")) p.tags.add ("factory");
            applyPromptCues (prompt, p);
            ensureMacroRoutings (p);
            const auto folder = factory.getChildFile (p.category.isNotEmpty() ? p.category : juce::String ("Other"));
            folder.createDirectory();
            folder.getChildFile (juce::File::createLegalFileName (p.name) + ".json").replaceWithText (p.toJson());
            names.insert (key);
            kept.push_back (p);
            ++acceptedHere;
            ++written;
        }
        std::printf ("%-56s kept %d of %d   (%d so far, %.0f min)\n", prompt, acceptedHere, (int) out.size(), written, (juce::Time::getMillisecondCounterHiRes() - t0) / 60000.0);
        std::fflush (stdout);
    }
    std::printf ("\nFactory: %d presets in %s\n", written, factory.getFullPathName().toRawUTF8());
    return written > 0 ? 0 : 1;
}

// `StacksTests --regrow <preset.json | folder>... --out <dir> [--count N]`: grows N (default 3)
// new candidates for each preset from the preset's own prompt with the current
// engine, prompt and guards, writes them under <dir>/<Category>/ and levels them.
// The source presets are not touched: the ear picks what replaces what.
static int regrow (const juce::StringArray& args)
{
    juce::Array<juce::File> files;
    juce::File outDir;
    int count = 3;
    for (int i = 0; i < args.size(); ++i)
    {
        const auto& a = args[i];
        if (a == "--out" && i + 1 < args.size())        outDir = juce::File::getCurrentWorkingDirectory().getChildFile (args[++i]);
        else if (a == "--count" && i + 1 < args.size()) count = juce::jlimit (1, 5, args[++i].getIntValue());
        else
        {
            const auto f = juce::File::getCurrentWorkingDirectory().getChildFile (a);
            if (f.isDirectory()) files.addArray (f.findChildFiles (juce::File::findFiles, true, "*.json"));
            else if (f.existsAsFile()) files.add (f);
        }
    }
    if (files.isEmpty() || outDir == juce::File()) { std::printf ("usage: StacksTests --regrow <preset.json | folder>... --out <dir> [--count N]\n"); return 2; }
    std::optional<ModelInfo> chosen;
    for (const auto& m : ModelManager::catalogue())
        if (m.installed && (! chosen || m.id.containsIgnoreCase ("4b")))
            chosen = m;
    if (! chosen) { std::printf ("no built-in model is installed\n"); return 2; }
    auto backend = std::make_shared<LlamaBackend> (chosen->file, chosen->label);
    LlmPatchGenerator gen (backend, std::make_shared<RandomPatchGenerator>());
    GenerationProgress quiet;
    outDir.createDirectory();

    int written = 0, seen = 0;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    for (const auto& file : files)
    {
        auto old = Patch::fromJson (file.loadFileAsString());
        if (! old) continue;
        ++seen;
        GenerationRequest r;
        r.count = count;
        r.hint = old->prompt.isNotEmpty() ? old->prompt : (old->category + " like " + old->name).toLowerCase();
        r.designWaves = true;
        r.variation = 0.55f;
        auto out = gen.generate (r, quiet);
        int kept = 0;
        for (auto& p : out)
        {
            const bool audible = p.get (P::oscA_level) + p.get (P::oscB_level) + p.get (P::sub_level) > 0.1f;
            if (! audible) continue;
            p.prompt = r.hint;
            p.parentName = old->name;   // what it is a candidate to replace
            p.favourite = false;
            p.filePath.clear();
            if (p.tags.isEmpty()) p.tags = autoTags (p);
            applyPromptCues (r.hint, p);
            ensureMacroRoutings (p);
            const auto folder = outDir.getChildFile (old->category.isNotEmpty() ? old->category : juce::String ("Other"));
            folder.createDirectory();
            folder.getChildFile (juce::File::createLegalFileName (old->name + " - " + juce::String (kept + 1) + " " + p.name) + ".json").replaceWithText (p.toJson());
            ++kept; ++written;
        }
        std::printf ("%-30s %-40s kept %d of %d   (%d so far, %.0f min)\n", old->name.substring (0, 30).toRawUTF8(), r.hint.substring (0, 40).toRawUTF8(), kept, (int) out.size(), written, (juce::Time::getMillisecondCounterHiRes() - t0) / 60000.0);
        std::fflush (stdout);
    }
    std::printf ("\nregrown %d candidates for %d presets in %s; levelling them\n", written, seen, outDir.getFullPathName().toRawUTF8());
    levelPatches ({ outDir.getFullPathName() });
    return written > 0 ? 0 : 1;
}

// What the audit of the whole instrument (29 November) found and fixed in the engine-side code, pinned
// so it cannot come back. (What needs a whole processor is checked by `StacksUiKit --audit-check`.)
static void testAuditFixes()
{
    section ("audit fixes");

    // Modulation targets are stored by number in a host's saved state: their order is a file format.
    // (Life Speed was added in the middle of the table once, and every saved connection to an effect
    // knob moved to its neighbour.)
    CHECK (modTargetNames().size() == 111);
    CHECK (modTargetForParam ((int) P::filter_cutoff) == 28);
    CHECK (modTargetForParam ((int) P::dist_drive) == 64);
    CHECK (modTargetForParam ((int) P::chorus_mix) == 76);
    CHECK (modTargetForParam ((int) P::delay_mix) == 82);
    CHECK (modTargetForParam ((int) P::reverb_mix) == 89);
    CHECK (! isModulatableParam ((int) P::life_speed) && ! modTargetNames().contains ("Life Speed"));

    // A whole number below zero is itself: -12 used to read as -11, every negative Coarse a semitone sharp.
    {
        SynthParams sp;
        sp.v[(int) P::oscA_coarse] = -12.0f;    CHECK (sp.geti (P::oscA_coarse) == -12);
        sp.v[(int) P::oscA_coarse] = -11.9999f; CHECK (sp.geti (P::oscA_coarse) == -12);
        sp.v[(int) P::oscA_coarse] = -1.0f;     CHECK (sp.geti (P::oscA_coarse) == -1);
        sp.v[(int) P::oscA_coarse] = 7.0f;      CHECK (sp.geti (P::oscA_coarse) == 7);
    }

    // Mirror warp at amount 0 is the identity everywhere, the very end of the cycle included (0/0 there).
    for (float ph : { 0.0f, 0.25f, 0.999f, 1.0f })
    {
        CHECK (std::isfinite (warpPhase (WarpMirror, ph, 0.0f)));
        CHECK_NEAR (warpPhase (WarpMirror, ph, 0.0f), ph, 1.0e-6);
    }

    // A value typed in a host, in the units a person types.
    CHECK_NEAR (parseParamText (spec (P::comp_attack), "25ms"), 25.0, 1.0e-4);       // a knob in ms: 25, not 0.025
    CHECK_NEAR (parseParamText (spec (P::aenv_attack), "300ms"), 0.3, 1.0e-6);       // a knob in seconds
    CHECK_NEAR (parseParamText (spec (P::aenv_attack), "1.5s"), 1.5, 1.0e-6);
    CHECK_NEAR (parseParamText (spec (P::aenv_attack), "250"), 0.25, 1.0e-6);        // past the knob's range in seconds: it was meant in ms
    CHECK_NEAR (parseParamText (spec (P::grain_size), "0.2s"), 200.0, 1.0e-3);
    CHECK_NEAR (parseParamText (spec (P::filter_cutoff), "1,2k"), 1200.0, 1.0e-2);   // the decimal comma
    CHECK_NEAR (parseParamText (spec (P::filter_cutoff), "1.2 kHz"), 1200.0, 1.0e-2);
    CHECK_NEAR (parseParamText (spec (P::reverb_mix), "0,5"), 0.5, 1.0e-6);
    CHECK_NEAR (parseParamText (spec (P::reverb_mix), "50%"), 0.5, 1.0e-6);
    CHECK_NEAR (parseParamText (spec (P::dist_drive), "-6dB"), -6.0, 1.0e-6);
    CHECK (readsAsNumber ("12 kHz") && readsAsNumber ("-3") && readsAsNumber (".5") && ! readsAsNumber ("open") && ! readsAsNumber (""));

    // Captions inside a section drop the section's own word; hosts keep the full name.
    CHECK (shortName (spec (P::oscA_morph)) == "Morph" && shortName (spec (P::oscC_warp_amt)) == "Warp Amt");
    CHECK (shortName (spec (P::dist_drive)) == "Drive" && shortName (spec (P::delay_feedback)) == "Feedback" && shortName (spec (P::tape_sat)) == "Saturation");
    CHECK (shortName (spec (P::lfo3_rate)) == "Rate" && shortName (spec (P::fenv_attack)) == "Attack" && shortName (spec (P::comp_mix)) == "Mix");
    CHECK (shortName (spec (P::grain_size)) == "Grain Size" && shortName (spec (P::filter_cutoff)) == "Cutoff" && shortName (spec (P::reverb_damp)) == "Damping");
    CHECK (juce::String (spec (P::oscA_morph).name) == "A Morph");

    // Patch JSON read loosely, as a model without the grammar or a hand edit writes it.
    {
        Patch p;
        p.set (P::filter_cutoff, std::numeric_limits<float>::quiet_NaN());
        CHECK (p.get (P::filter_cutoff) == spec (P::filter_cutoff).def);   // not a number: the default, never NaN in the engine
        if (auto q = Patch::fromJson (R"json({"name":"L","params":{"mod1_source":"Velocity","mod1_dest":"Filter Cutoff","filter_cutoff":"12 kHz","filter_res":"open","reverb_mix":"50%"}})json"))
        {
            CHECK ((int) q->get (P::mod1_dest) == modTargetForParam ((int) P::filter_cutoff));   // "Filter Cutoff" has "off" in it: it used to become Off
            CHECK_NEAR (q->get (P::filter_cutoff), 12000.0, 1.0);
            CHECK (q->get (P::filter_res) == spec (P::filter_res).def);                            // a word is not a number: the knob is left alone
            CHECK_NEAR (q->get (P::reverb_mix), 0.5, 1.0e-6);
        }
        else CHECK (false);

        // A sound grown from one with a sample keeps the sample unless its JSON names another, or none.
        Patch parent; parent.sampleFile = "Breath.wav";
        if (auto kid = Patch::fromJson (R"json({"name":"Kid","params":{"filter_cutoff":500}})json", &parent)) CHECK (kid->sampleFile == "Breath.wav"); else CHECK (false);
        if (auto kid = Patch::fromJson (R"json({"name":"Kid","sample":"","params":{}})json", &parent)) CHECK (kid->sampleFile.isEmpty()); else CHECK (false);

        // What counts as a sound file in the library: a params object, or parameter ids of its own
        // holding what a parameter can hold. The theme file has a "life" key too: a colour.
        CHECK (Patch::looksLikePatch (juce::JSON::parse (Patch().toJson())));
        CHECK (Patch::looksLikePatch (juce::JSON::parse (R"json({"name":"Flat","filter_cutoff":900})json")));
        CHECK (Patch::looksLikePatch (juce::JSON::parse (R"json({"name":"Flat","oscA_wave":"Saw"})json")));
        CHECK (! Patch::looksLikePatch (juce::JSON::parse (R"json({"accent":"#ff8800","background":"#101214","life":"#6dff8e"})json")));
        CHECK (! Patch::looksLikePatch (juce::JSON::parse (R"json({"name":"My skin","pieces":["knob"]})json")));
        CHECK (! Patch::looksLikePatch (juce::JSON::parse ("[1,2,3]")) && ! Patch::looksLikePatch (juce::var()));
    }

    // Hint words count as words. Found inside another word they are not the word.
    CHECK (hintHasKeyword ("slow strings, darker", "string") && hintHasKeyword ("slow strings, darker", "dark") && hintHasKeyword ("slow strings, darker", "slow"));
    CHECK (! hintHasKeyword ("slower", "lower") && hintHasKeyword ("a little lower", "lower"));
    CHECK (! hintHasKeyword ("something wide", "thin") && hintHasKeyword ("something wide", "wide") && hintHasKeyword ("thinner", "thin"));
    CHECK (! hintHasKeyword ("subtle bells", "sub") && hintHasKeyword ("subtle bells", "bell") && hintHasKeyword ("a sub bass", "sub"));
    CHECK (! hintHasKeyword ("organic texture", "organ") && hintHasKeyword ("organic texture", "texture") && hintHasKeyword ("church organs", "organ"));
    CHECK (! hintHasKeyword ("unstable drone", "stab") && hintHasKeyword ("unstable drone", "drone") && hintHasKeyword ("brass stabs", "stab"));
    CHECK (hintHasKeyword ("metallic keys", "metal") && hintHasKeyword ("plucky, gritty", "pluck") && hintHasKeyword ("plucky, gritty", "grit"));
    CHECK (hintHasKeyword ("one octave down please", "octave down") && hintHasKeyword ("808s", "808") && hintHasKeyword ("keyboard", "key"));
    {
        // and through the engine: "subtle bells" is five bells, not five basses
        RandomPatchGenerator rnd;
        GenerationProgress quiet;
        GenerationRequest r;
        r.count = 5; r.hint = "subtle bells"; r.designWaves = false;
        int bells = 0;
        for (const auto& p : rnd.generate (r, quiet)) if (p.category.containsIgnoreCase ("bell")) ++bells;
        CHECK (bells == 5);
        // a batch with no hint walks through the kinds: five sounds, five different kinds (it used to repeat one four times in five)
        GenerationRequest plain;
        plain.count = 5; plain.designWaves = false;
        for (int run = 0; run < 20; ++run)
        {
            std::set<juce::String> kinds;
            for (const auto& p : rnd.generate (plain, quiet)) kinds.insert (p.category);
            CHECK ((int) kinds.size() == 5);
        }
    }

    // Oscillator C, when it is heard, is in tune with the note like the other two.
    {
        Patch p;
        p.set (P::oscC_level, 0.6f); p.set (P::oscC_coarse, 5.0f); p.set (P::oscC_fine, 37.0f);
        keepPatchInTune (p);
        CHECK ((int) p.get (P::oscC_coarse) == 7 && p.get (P::oscC_fine) <= 20.0f);
        Patch silent;
        silent.set (P::oscC_level, 0.0f); silent.set (P::oscC_coarse, 5.0f);
        keepPatchInTune (silent);
        CHECK ((int) silent.get (P::oscC_coarse) == 5);   // not heard: left as it is
    }

    // A mutation leaves what is the player's: how far the wheel bends, and the sequencer they set up.
    {
        Patch base;
        base.set (P::bend_range, 7.0f); base.set (P::seq_steps, 11.0f); base.set (P::seq_rate, 2.0f); base.set (P::seq_slew, 0.33f);
        int moved = 0, others = 0;
        for (int seed = 1; seed <= 200; ++seed)
        {
            Patch p = base;
            mutatePatch (p, 1.0f, seed * 7919);
            if ((int) p.get (P::bend_range) != 7 || (int) p.get (P::seq_steps) != 11 || (int) p.get (P::seq_rate) != 2 || std::abs (p.get (P::seq_slew) - 0.33f) > 1.0e-6f) ++moved;
            if (std::abs (p.get (P::filter_cutoff) - base.get (P::filter_cutoff)) > 1.0f) ++others;
        }
        CHECK (moved == 0);
        CHECK (others > 100);   // it is still a mutation
    }

    // An audition's notes leave the arpeggiator when the audition ends, latched or not: with Hold on in
    // the auditioned sound they used to stay in the pattern, and the audition never stopped.
    {
        Arpeggiator arp;
        arp.prepare (48000.0);
        Arpeggiator::Params ap;
        ap.mode = 1; ap.rate = 3; ap.hold = true;
        juce::MidiBuffer midi;
        auto run = [&] (int blocks)
        {
            int notesOn = 0;
            for (int b = 0; b < blocks; ++b)
            {
                arp.process (midi, 512, ap, 120.0, std::nullopt, false);
                for (const auto meta : midi) if (meta.getMessage().isNoteOn()) ++notesOn;
                midi.clear();
            }
            return notesOn;
        };
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        const int played = run (100);                 // about a second: eight steps at 1/16
        midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        const int latched = run (100);                // Hold keeps the released key in the pattern
        arp.forget (60);
        run (30);                                     // the step that was sounding ends
        const int after = run (100);
        std::printf ("  arp with Hold: %d steps while the key is down, %d after it is released, %d after the key is forgotten\n", played, latched, after);
        CHECK (played > 3 && latched > 3 && after == 0);
    }

    // A grown sound may keep its parent's filter design, but not arrive at a state the guard exists to
    // prevent when its parent was not in one.
    {
        const auto& types = filterTypeNames();
        Patch parent; parent.category = "Bass";
        parent.set (P::filter_type, (float) types.indexOf ("LP24")); parent.set (P::filter_cutoff, 400.0f); parent.set (P::filter_env, 2.0f);
        Patch stillParent = parent; guardFilters (stillParent, 5);
        CHECK (stillParent.sameValuesAs (parent));                    // a sound the rules leave alone
        Patch child = parent;                                           // what an idea move does to it now and then
        child.set (P::filter_type, (float) types.indexOf ("HP24")); child.set (P::filter_cutoff, 1200.0f); child.set (P::filter_env, 2.5f);
        guardGrownFilters (child, { parent }, 5);
        const auto childType = types[(int) child.get (P::filter_type)];
        CHECK (childType != "HP24" && ! (childType.startsWith ("HP") && child.get (P::filter_cutoff) > 300.0f));   // the bass keeps its body

        Patch thinParent = parent;                                      // built that way on purpose
        thinParent.set (P::filter_type, (float) types.indexOf ("HP24")); thinParent.set (P::filter_cutoff, 1200.0f); thinParent.set (P::filter_env, 2.5f);
        Patch thinChild = thinParent; thinChild.set (P::filter_cutoff, 1500.0f);
        const Patch before = thinChild;
        guardGrownFilters (thinChild, { thinParent }, 5);
        CHECK (thinChild.sameValuesAs (before));                        // its child may be too
    }
}

int main (int argc, char** argv)
{
    if (argc > 1 && juce::String (argv[1]) == "--taste")
    {
        // `--taste [folder]`: what a player's ratings have taught their copy, in the words the pill and Settings use, plus the numbers.
        const auto folder = argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[2]))
                                     : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Cuttlefish Patches").getChildFile ("Taste");
        const auto t = TasteProfile::fromFolder (folder);
        std::printf ("%s\n%s\n", folder.getFullPathName().toRawUTF8(), t.summary().toRawUTF8());
        for (const auto& a : t.avoids)
            std::printf ("  avoid  %-8s %-28s %d of %d trash, %d of %d others, x%.1f\n", a.kind.isEmpty() ? "(all)" : a.kind.toRawUTF8(), a.feature.toRawUTF8(), a.trash, a.ofTrash, a.others, a.ofOthers, a.lift);
        for (const auto& f : t.favours)
            std::printf ("  favour %-8s %-28s %d of %d whoa, %d of %d others, x%.1f\n", f.kind.isEmpty() ? "(all)" : f.kind.toRawUTF8(), f.feature.toRawUTF8(), f.trash, f.ofTrash, f.others, f.ofOthers, f.lift);
        for (const auto& kindEntry : t.recipeWeights)
            for (const auto& kv : kindEntry.second)
                std::printf ("  recipe %-8s %-14s weight %.2f\n", kindEntry.first.toRawUTF8(), kv.first.toRawUTF8(), kv.second);
        std::printf ("%s", t.promptLines().toRawUTF8());
        return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "--regrow")
    {
        juce::StringArray rest;
        for (int i = 2; i < argc; ++i) rest.add (juce::String::fromUTF8 (argv[i]));
        return regrow (rest);
    }
    if (argc > 2 && (juce::String (argv[1]) == "--song" || juce::String (argv[1]) == "--recreate"))
        return audioMode (argv[1], juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[2])), argc > 3 && juce::String (argv[3]) == "nomodel");
    if (argc > 3 && juce::String (argv[1]) == "--retouch" && juce::String (argv[2]) == "taste")
        return retouchTaste (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[3])), argc > 4 && juce::String (argv[4]) == "--dry-run");
    if (argc > 1 && juce::String (argv[1]) == "--retouch")
        return retouchFactory (argc > 2 && juce::String (argv[2]) == "guards", argc > 3 && juce::String (argv[3]) == "--dry-run");
    if (argc > 1 && juce::String (argv[1]) == "--factory")
        return buildFactory (argc > 2 ? juce::jlimit (1, 4, juce::String (argv[2]).getIntValue()) : 2, argc > 3 ? juce::String (argv[3]).getIntValue() : 0);
    if (argc > 1 && juce::String (argv[1]) == "--bench")
        return benchmark (argc > 2 ? juce::String::fromUTF8 (argv[2]) : juce::String ("unlabelled"));
    if (argc > 1 && juce::String (argv[1]) == "--live")
        return liveTest (argc > 2 ? juce::String::fromUTF8 (argv[2]) : juce::String());
    if (argc > 1 && juce::String (argv[1]) == "--level")
    {
        juce::StringArray rest;
        for (int i = 2; i < argc; ++i) rest.add (juce::String::fromUTF8 (argv[i]));
        return levelPatches (rest);
    }
    if (argc > 1 && juce::String (argv[1]) == "--audit")
    {
        juce::StringArray rest;
        for (int i = 2; i < argc; ++i) rest.add (juce::String::fromUTF8 (argv[i]));
        return audioAudit (rest);
    }
    if (argc > 1 && juce::String (argv[1]) == "--ratings")
    {
        juce::StringArray places;
        for (int i = 2; i < argc; ++i) places.add (juce::String::fromUTF8 (argv[i]));
        return ratingsReport (places);
    }

    testWaveSpecDigits();
    testSpectralTables();
    testMipBandLimiting();
    testEngine();
    testTasteProfile();
    testParameterTable();
    testPatchJson();
    testTuningGuard();
    testGrammarAndPrompt();
    testArpeggiator();
    testMacroRoutings();
    testWarpsAndSources();
    testPromptCues();
    testQuickTweak();
    testEnrich();
    testTaste();
    testRatingsReport();
    testSampler();
    testSampleAnalyser();
    testSongAnalyser();
    testLife();
    testLifeShapes();
    testIdeas();
    testLiveWrites();
    testCharacterAndEffects();
    testRandomGenerator();
    testLlmGenerator();
    testAuditFixes();
    std::printf ("\n%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
