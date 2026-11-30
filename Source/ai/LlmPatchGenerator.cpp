#include "LlmPatchGenerator.h"
#include "ModelManager.h"
#include <set>

#include <string>

namespace stacks
{

namespace
{
    juce::String numberText (float v)
    {
        if (std::abs (v - std::round (v)) < 1.0e-4f)
            return juce::String ((int) std::round (v));
        return juce::String (v, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    }

    const std::vector<const char*>& coreParamIds();
    bool isCoreParam (const char* id);

    // Structural distance a grown child must keep, by mode (tuned with `StacksTests --bench`).
    constexpr int kMediumFromParent = 3, kMediumBetweenSiblings = 2;
    constexpr int kFarFromParent = 6,    kFarBetweenSiblings = 4;
    constexpr int kFreshBetweenSiblings = 3;   // a fresh batch: different engines, not one design with other numbers

    // The parent a child is closest to (Far mode has no named parent).
    const Patch* parentFor (const GenerationRequest& req, const Patch& child, const Patch* fallback)
    {
        const Patch* best = fallback;
        int bestDistance = 1 << 30;
        for (const auto& parent : req.parents)
        {
            const int d = countStructuralDifferences (child, parent);
            if (d < bestDistance) { bestDistance = d; best = &parent; }
        }
        return best;
    }

    // The parent as the model sees it: the core settings, whatever differs from
    // the defaults, and the connections that are switched on. Everything else is
    // a default the child inherits anyway - and every value shown here is one
    // the model tends to echo back, which is what used to overflow the context.
    juce::String compactParams (const Patch& p)
    {
        const Patch defaults;
        auto v = p.paramsToVar();
        if (auto* obj = v.getDynamicObject())
        {
            for (int i = 0; i < kNumModSlots; ++i)
                if ((int) p.get (modSourceParam (i)) == SrcOff || isMacroSource ((int) p.get (modSourceParam (i))))
                {
                    obj->removeProperty (paramId (modSourceParam (i)));
                    obj->removeProperty (paramId (modDestParam (i)));
                    obj->removeProperty (paramId (modAmountParam (i)));
                }
            const auto& specs = paramSpecs();
            for (int i = 0; i < kNumParams; ++i)
            {
                const juce::String id (specs[(size_t) i].id);
                if (id.startsWith ("mod") || isCoreParam (specs[(size_t) i].id) || id == "master_gain" || id == "life")
                {
                    if (id == "life") obj->removeProperty ("life");   // a performance setting, not part of the design
                    continue;
                }
                if (std::abs (p.values[(size_t) i] - defaults.values[(size_t) i]) < 1.0e-4f)
                    obj->removeProperty (specs[(size_t) i].id);
            }
            obj->removeProperty ("master_gain");
        }
        return juce::JSON::toString (v, true);
    }

    // Settings every patch must state, in this order (the grammar enforces it),
    // followed by one real connection. Without this, small models write 4-5
    // values and no modulation; with too many forced values they fill in
    // numbers they don't understand instead of leaning on the defaults.
    const std::vector<const char*>& coreParamIds()
    {
        static const std::vector<const char*> ids {
            "oscA_wave", "oscA_morph", "oscA_level",
            "oscB_wave", "oscB_coarse", "oscB_level", "fm_amount", "sub_level",
            "filter_type", "filter_cutoff", "filter_res", "filter_env", "fenv_decay", "fenv_sustain",
            "aenv_attack", "aenv_decay", "aenv_sustain", "aenv_release",
            "unison_voices", "reverb_mix"
        };
        return ids;
    }

    bool isCoreParam (const char* id)
    {
        const std::string s (id);
        for (auto* c : coreParamIds())
            if (s == c)
                return true;
        return false;
    }

    // Connections the model may write: slots 1-6, each as one unit whose target
    // list fits its source. LFO 3/4 and slots 7-12 are left to the player.
    constexpr int kAiSlots = 6;
    const std::vector<const char*> kLfoTargets    { "A Morph", "B Morph", "Cutoff", "Resonance", "FM B>A", "Amp", "Pan", "Pitch", "Sub", "Noise",
                                                    "Chorus Mix", "Delay Mix", "Reverb Mix", "Shimmer", "Detune", "Drive", "A Warp Amt", "Cutoff 2" };
    const std::vector<const char*> kEnvTargets    { "Pitch", "Pitch B", "Cutoff", "A Morph", "B Morph", "FM B>A", "B Level", "Noise", "Resonance", "Drive", "A Warp Amt", "Cutoff 2" };
    const std::vector<const char*> kVelTargets    { "Cutoff", "Amp", "FM B>A", "A Morph", "Drive", "Resonance", "Decay", "Noise", "B Level" };
    const std::vector<const char*> kKeyTargets    { "Cutoff", "Pan", "A Morph", "Decay", "Release", "Detune" };
    const std::vector<const char*> kPerfTargets   { "Cutoff", "FM B>A", "A Morph", "B Morph", "Resonance", "Drive", "Chorus Mix", "Reverb Mix", "Delay Mix", "Amp", "A Warp Amt" };
    const std::vector<const char*> kRandomTargets { "A Morph", "B Morph", "Cutoff", "Pan", "Detune", "Decay", "FM B>A" };

    juce::String joinNames (const std::vector<const char*>& names)
    {
        juce::StringArray a;
        for (auto* n : names)
            if (modTargetNames().contains (n))
                a.add (n);
        return a.joinIntoString (", ");
    }

    // A setting the model may add after the core: not a connection key (those
    // come as units), not LFO 1/2's shape/rate/sync (they come with their
    // connection), not LFO 3/4 at all.
    bool isExtraParam (const char* id)
    {
        const juce::String s (id);
        if (s == "master_gain" || s == "bend_range" || s == "life" || s.startsWith ("smp_") || s.startsWith ("grain_") || s.startsWith ("seq_") || s.startsWith ("fx_pos_") || s.startsWith ("fx_on_") || isCoreParam (id) || s.startsWith ("mod") || s.startsWith ("lfo3_") || s.startsWith ("lfo4_") || s.startsWith ("macro") || s.startsWith ("arp_"))
            return false;
        if ((s.startsWith ("lfo1_") || s.startsWith ("lfo2_")) && (s.endsWith ("_shape") || s.endsWith ("_rate") || s.endsWith ("_sync")))
            return false;
        return true;
    }

    // Half of a batch designs its own table for oscillator A, the other half
    // takes a built-in: the designed ones are all additive with aligned or
    // scattered phases, the built-ins have shapes they never reach.
    std::vector<int> pickDesignSlots (int count)
    {
        juce::Random rng ((juce::int64) juce::Time::getHighResolutionTicks() ^ 0x9e3779b9);
        std::vector<int> slots ((size_t) juce::jmax (0, count), 0);
        for (int i = 0; i < (count + 1) / 2 && i < count; ++i) slots[(size_t) i] = 1;
        for (int i = count - 1; i > 0; --i) std::swap (slots[(size_t) i], slots[(size_t) rng.nextInt (i + 1)]);
        return slots;
    }

    // What a Far descendant's oscillator A takes when it is not designing a table.
    const char* farBuiltIn (int slot)
    {
        static const char* const tables[] = { "Saw", "Triangle", "Pulse", "Organ", "Formant", "Glass", "Fold", "Sync" };
        return tables[((slot % 8) + 8) % 8];
    }

    // The sentence that tells one slot whether to design a table or name a built-in.
    juce::String designInstruction (const GenerationRequest& req, int slot, const char* builtIn)
    {
        if (! req.designWaves) return {};
        const bool design = slot >= (int) req.designSlots.size() || req.designSlots[(size_t) slot] != 0;
        return design ? juce::String (" Design its wavetable (waveA).")
                      : juce::String (" Oscillator A takes the built-in ") + builtIn + " table (oscA_wave " + builtIn + "): write no waveA for this one.";
    }

    // One concrete direction of change per descendant. Small models asked to
    // "vary" a parent hand back near-copies; told exactly what to change they
    // don't. The Variation knob decides how far the list is allowed to go.
    juce::String descendantDirections (const GenerationRequest& req)
    {
        static const char* const gentle[] = {
            "keep its character but redesign the wavetable spectrum and move Morph with a slower LFO",
            "darker and softer: lower filter_cutoff by at least an octave, slower aenv_attack, more reverb",
            "brighter and snappier: open the filter, shorter aenv_decay and aenv_release, add a synced Ping-Pong delay",
            "wider: unison_voices 3-4 with unison_detune 15-30 and chorus_mix 0.3-0.5",
            "replace the LFO connection with a different target (Pan, Cutoff, Amp, Chorus Mix or Reverb Mix), a different shape and rate",
            "half speed: slower LFO rate, longer aenv_release, a longer, darker reverb",
        };
        // Medium: each child rebuilds two areas from scratch and inherits the rest.
        static const char* const areas[] = {
            "the source (oscillators, wavetable choice or design, FM, sub, noise)",
            "the filter (type, cutoff, resonance, drive and the filter envelope)",
            "the movement (LFO shapes and rates and every connection)",
            "the space (which effects are on, their modes and amounts, the chain order)",
            "the character (unison, glide, drift, warmth, the arpeggiator)",
        };
        // Far: a new design around the same identity.
        static const char* const reimagine[] = {
            "the same mood from a different engine: another wavetable family, and build the tone from FM or a second oscillator instead of the original source",
            "strip it to two elements and let one of them move with a slow LFO",
            "add a rhythmic layer: a Square or Random LFO synced to 1/8 or 1/16 on Cutoff or Amp, the tone itself kept",
            "move the colour into the effects: a plainer source, then tape, chorus or a long reverb doing the work",
            "darker and heavier: an octave down, a sub, a closed filter, slower movement, a longer tail",
            "brighter and lighter: a thinner source, an open filter, faster movement, a shorter tail",
            "the same tone in another room: a different reverb type and delay mode, the chain in a new order, one effect switched off",
            "a formant, vocal reading of the same idea: Formant or Glass table, a slow Morph sweep, filter_res 0.3-0.5",
            "a glassy reading: FM with oscB_coarse 19 or 24 as a silent modulator, a touch of shimmer reverb",
            "a wide reading: unison 4-6 with detune 15-30, Hyper width, the filter a little darker to make room",
        };

        juce::Random rng ((juce::int64) juce::Time::getHighResolutionTicks());
        auto shuffled = [&] (const char* const* begin, const char* const* end)
        {
            std::vector<const char*> order (begin, end);
            for (int i = (int) order.size() - 1; i > 0; --i)
                std::swap (order[(size_t) i], order[(size_t) rng.nextInt (i + 1)]);
            return order;
        };

        juce::String s;
        switch (growModeFor (req.variation))
        {
            case GrowMode::Close:
            {
                const auto order = shuffled (std::begin (gentle), std::end (gentle));
                for (int i = 0; i < req.count; ++i)
                    s << "  Descendant " << (i + 1) << ": " << order[(size_t) i % order.size()] << ".\n";
                break;
            }
            case GrowMode::Medium:
            {
                for (int i = 0; i < req.count; ++i)
                {
                    const auto two = shuffled (std::begin (areas), std::end (areas));
                    s << "  Descendant " << (i + 1) << ": rebuild " << two[0] << " and " << two[1]
                      << " from scratch - write every setting in those two areas yourself, do not reuse the parent's values there - and inherit the rest.\n";
                }
                break;
            }
            case GrowMode::Far:
            {
                const auto order = shuffled (std::begin (reimagine), std::end (reimagine));
                for (int i = 0; i < req.count; ++i)
                    s << "  Patch " << (i + 1) << ": " << order[(size_t) i % order.size()] << "." << designInstruction (req, i, farBuiltIn (i)) << "\n";
                break;
            }
        }
        return s;
    }

    // One engine per patch in a fresh batch. Asked for five plucks with nothing
    // more than "pluck" to go on, a small model writes the same pluck five
    // times; handed a different recipe per patch it does not. Each recipe has
    // a short tag that travels on the patch, so ratings can be counted per recipe.
    // `builtIn` is the table oscillator A takes when the slot is told not to design one.
    struct Engine { const char* tag; const char* text; const char* builtIn; };
    const std::vector<Engine>& freshEngines()
    {
        static const std::vector<Engine> engines = {
            { "two saws",     "two Saw-family tables an octave apart: oscB_coarse -12 with oscB_level 0.5-0.7 and oscB_fine 4-9, unison_voices 3-5 with unison_detune 12-25, Velocity > Cutoff", "Saw" },
            { "fm",           "FM: oscB_wave Sine as a silent modulator (oscB_level 0.3-0.5, oscB_coarse 7, 12 or 19), fm_amount 0.3-0.7, Mod Env > FM B>A 0.4-0.6 with menv_decay 0.1-0.4, no unison", "Sine" },
            { "pwm",          "a Pulse table with PWM: oscA_warp PWM with oscA_warp_amt 0.5, LFO 1 Triangle at 0.2-0.5 Hz > A Warp Amt 0.4, sub_level 0.3-0.5, oscB_level 0", "Pulse" },
            { "formant",      "Formant or Glass table with LFO 1 slow on A Morph (0.05-0.2 Hz, 0.3-0.5), filter_type Notch or BP12 with filter_res 0.3-0.5, chorus_mode Ensemble", "Formant" },
            { "three layers", "three layers: A, oscB a different family at oscB_coarse 12 (oscB_level 0.3-0.5), sub_level 0.4-0.7; a resonant low-pass (filter_res 0.4-0.6) with a long filter envelope", "Triangle" },
            { "noise body",   "noise and body: noise_level 0.2-0.4 with Mod Env > Noise 0.6-0.8 (menv_decay 0.03-0.08), a Sine or Triangle A, filter_type BP12 or BP24", "Triangle" },
            { "organ tube",   "Organ or a hollow table through Tube distortion (dist_mode Tube, dist_mix 0.3-0.5) and tape_amount 0.3-0.6, dry (reverb_mix under 0.15), Key > Cutoff 0.3", "Organ" },
            { "wavefold",     "wavefolded: Fold table or oscA_warp Fold with oscA_warp_amt 0.4-0.7, filter_drive 2-4, Mod Env > A Warp Amt 0.4-0.6, reverb_type Plate", "Fold" },
            { "rhythmic",     "rhythmic: LFO 1 Square or Random with lfo1_sync 1/8 or 1/16 on Cutoff or Amp 0.4-0.6, delay_mode Ping-Pong with delay_sync 1/8D and delay_mix 0.25-0.4", "Saw" },
            { "wide glassy",  "wide and glassy: unison_voices 6 with unison_detune 20-30, hyper_amount 0.4-0.6, reverb_type Shimmer with reverb_shimmer 0.4-0.6, a Glass or sparse designed table", "Glass" },
            { "hard sync",    "hard sync: oscA_wave Sync, or oscA_warp Sync with oscA_warp_amt 0.3-0.6 swept by Filter Env > A Warp Amt 0.5, filter_type LP24, filter_env 3-4", "Sync" },
            { "vocal",        "a vocal reading: Formant table with oscA_morph swept by Mod Wheel 0.6 and LFO 2 at 0.1 Hz (0.2), filter_type Formant with filter_res 0.4, chorus_mode Dimension", "Formant" },
            { "two filters",  "two filters: filter_routing Parallel, filter_type LP24 at filter_cutoff 400-900 with filter_res 0.5-0.7 and filter_env 1-2, filter2_type BP12 at filter2_cutoff 1500-3000 with filter2_res 0.3 and LFO 1 slow > Cutoff 2 (0.3), a Saw-family A with oscB an octave up at oscB_level 0.3", "Saw" },
            { "warped",       "warped: oscA_warp Bend or Mirror with oscA_warp_amt 0.3-0.6, Mod Env > A Warp Amt 0.4-0.6 (menv_decay 0.2-0.5) and LFO 1 slow > A Warp Amt 0.2, filter_type LP12 open (filter_cutoff 3000-6000), oscB an octave down at 0.3", "Triangle" },
        };
        return engines;
    }

    // Recipes for `count` slots, drawn without replacement: evenly for a player
    // with no taste yet, by the player's recipe weights otherwise, always with
    // one even draw in every run of five.
    std::vector<int> pickRecipes (int count, const TasteProfile& taste = {}, const std::vector<juce::String>& slotKinds = {})
    {
        juce::Random rng ((juce::int64) juce::Time::getHighResolutionTicks());
        std::vector<juce::String> tags;
        for (const auto& e : freshEngines()) tags.push_back (e.tag);
        return drawRecipes (count, tags, taste, rng, slotKinds);
    }

    // The kind each slot of a fresh batch is asked for: the hint's kind for
    // every slot when there is a hint, otherwise a rotation from a random start.
    const char* const kFreshKinds[] = { "Pad", "Pluck", "Bass", "Keys", "Lead", "Bell", "Texture", "Drone" };
    std::vector<juce::String> pickSlotKinds (const GenerationRequest& req)
    {
        std::vector<juce::String> kinds;
        if (req.hint.trim().isNotEmpty())
        {
            const auto kind = tasteKind (req.hint);
            for (int i = 0; i < req.count; ++i) kinds.push_back (kind);
            return kinds;
        }
        juce::Random rng ((juce::int64) juce::Time::getHighResolutionTicks() ^ 0x51ed270b);
        const int offset = rng.nextInt (8);
        for (int i = 0; i < req.count; ++i) kinds.push_back (juce::String (kFreshKinds[(offset + i) % 8]).toLowerCase());
        return kinds;
    }

    juce::String freshDirections (const GenerationRequest& req)
    {
        const auto slotKinds = (int) req.slotKinds.size() >= req.count ? req.slotKinds : pickSlotKinds (req);
        const auto recipes = (int) req.recipes.size() >= req.count ? req.recipes : pickRecipes (req.count, req.taste, slotKinds);
        const bool hinted = req.hint.trim().isNotEmpty();
        juce::String s;
        for (int i = 0; i < req.count; ++i)
        {
            const auto& engine = freshEngines()[(size_t) juce::jlimit (0, (int) freshEngines().size() - 1, recipes[(size_t) i])];
            auto kindLabel = slotKinds[(size_t) i]; kindLabel = kindLabel.substring (0, 1).toUpperCase() + kindLabel.substring (1);
            s << "  Patch " << (i + 1) << (hinted ? juce::String() : juce::String (" (a ") + kindLabel + ")")
              << ": " << engine.text << (hinted ? " - still the kind of sound the direction asks for" : "") << "."
              << designInstruction (req, i, engine.builtIn) << "\n";
        }
        return s;
    }

    // The parent's oscillator spectra, so a descendant's table can be a relative of them.
    juce::String parentSpectra (const Patch& parent)
    {
        static juce::SharedResourcePointer<WavetableBank> bank;
        juce::String s;
        for (int osc = 0; osc < kNumOscs; ++osc)
        {
            if (osc > 0 && parent.get (oscLevelParam (osc)) <= 0.05f)
                continue;
            const int wave = (int) parent.get (oscWaveParam (osc));
            const juce::String key = Patch::waveKey (osc);
            if (wave == kCustomWave && ! parent.waves[(size_t) osc].isEmpty())
                s << key << " (its designed table): " << parent.waves[(size_t) osc].toJson (true) << "\n";
            else if (wave < WavetableBank::kNumBuiltIn)
                s << key << " (spectrum of its " << waveNames()[wave] << " table at morph 0, 0.5 and 1): "
                  << analyseWave ([&] (float m, float ph) { return bank->read (wave, 0, m, ph >= 1.0f ? 0.999f : ph); }, waveNames()[wave]).toJson (true) << "\n";
        }
        return s;
    }

    // "EchoingPad" -> "Echoing Pad"; models often drop the space.
    // "cold formant" -> "Cold Formant". Words that already start with a capital
    // (or digits, or "II") are left alone.
    juce::String titleCase (const juce::String& name)
    {
        juce::StringArray words;
        words.addTokens (name, " ", "");
        words.removeEmptyStrings();
        for (auto& w : words)
            if (juce::CharacterFunctions::isLowerCase (w[0]))
                w = w.substring (0, 1).toUpperCase() + w.substring (1);
        return words.joinIntoString (" ");
    }

    juce::String spaceOutCamelCase (const juce::String& name)
    {
        juce::String out;
        juce::juce_wchar previous = 0;
        for (auto c : name)
        {
            if (previous != 0 && juce::CharacterFunctions::isUpperCase (c)
                && juce::CharacterFunctions::isLowerCase (previous))
                out << ' ';
            out << juce::String::charToString (c);
            previous = c;
        }
        return out.trim();
    }

    juce::String variationPhrase (float v, bool evolving)
    {
        if (evolving)
        {
            if (v < 0.33f) return "subtly: adjust a handful of parameters, keep the character intact";
            if (v < 0.66f) return "moderately: change the timbre or the movement while keeping what made the parent appealing";
            return "boldly: take real risks with waveforms, FM and modulation, but keep every result musical";
        }
        if (v < 0.33f) return "Stay conventional and immediately playable.";
        if (v < 0.66f) return "Balance familiar sounds with a few surprises.";
        return "Be adventurous and experimental, but musical.";
    }

    // Pulls complete {...} objects out of the "patches" array while the JSON
    // is still streaming in, so each candidate can be shown immediately.
    class StreamingPatchParser
    {
    public:
        explicit StreamingPatchParser (std::function<void (const juce::var&)> onObject) : emit (std::move (onObject)) {}

        void feed (const juce::String& text)
        {
            buffer += text.toStdString();
            scan();
        }

        // Called once the stream has ended. Falls back to parsing the whole
        // reply if the incremental scan found nothing (e.g. a bare array).
        void finish()
        {
            scan();
            if (emitted > 0)
                return;

            auto text = juce::String::fromUTF8 (buffer.c_str(), (int) buffer.size()).trim();
            if (text.startsWith ("```"))
                text = text.fromFirstOccurrenceOf ("\n", false, false).upToLastOccurrenceOf ("```", false, false);
            auto whole = juce::JSON::parse (text);
            if (auto* obj = whole.getDynamicObject())
            {
                if (auto* arr = obj->getProperty ("patches").getArray())
                    for (const auto& item : *arr) emitOne (item);
                else if (obj->hasProperty ("params") || obj->hasProperty ("name"))
                    emitOne (whole);
            }
            else if (auto* arr = whole.getArray())
            {
                for (const auto& item : *arr) emitOne (item);
            }
        }

        int count() const { return emitted; }

        // The object being written right now (empty between patches).
        std::string currentObject() const
        {
            if (objectStart == std::string::npos || objectStart >= buffer.size()) return {};
            return buffer.substr (objectStart);
        }

    private:
        void emitOne (const juce::var& v)
        {
            if (v.getDynamicObject() != nullptr)
            {
                ++emitted;
                emit (v);
            }
        }

        void scan()
        {
            while (pos < buffer.size())
            {
                if (! inArray)
                {
                    const auto key = buffer.find ("\"patches\"", pos);
                    if (key == std::string::npos) { pos = buffer.size() > 10 ? buffer.size() - 10 : 0; return; }
                    const auto bracket = buffer.find ('[', key);
                    if (bracket == std::string::npos) { pos = key; return; }
                    inArray = true;
                    pos = bracket + 1;
                    continue;
                }

                const char c = buffer[pos];
                if (inString)
                {
                    if (escape)          escape = false;
                    else if (c == '\\')  escape = true;
                    else if (c == '"')   inString = false;
                }
                else if (c == '"')
                {
                    inString = true;
                }
                else if (c == '{')
                {
                    if (depth == 0) objectStart = pos;
                    ++depth;
                }
                else if (c == '}')
                {
                    if (depth > 0 && --depth == 0 && objectStart != std::string::npos)
                    {
                        const auto text = buffer.substr (objectStart, pos - objectStart + 1);
                        emitOne (juce::JSON::parse (juce::String::fromUTF8 (text.c_str(), (int) text.size())));
                        objectStart = std::string::npos;
                    }
                }
                else if (c == ']' && depth == 0)
                {
                    pos = buffer.size();
                    return;
                }
                ++pos;
            }
        }

        std::function<void (const juce::var&)> emit;
        std::string buffer;
        size_t pos = 0, objectStart = std::string::npos;
        int depth = 0, emitted = 0;
        bool inArray = false, inString = false, escape = false;
    };
}

//==============================================================================
LlmPatchGenerator::LlmPatchGenerator (std::shared_ptr<LlmBackend> b, std::shared_ptr<PatchGenerator> f)
    : backend (std::move (b)), fallback (std::move (f)) {}

juce::String LlmPatchGenerator::name() const
{
    return "Designer";   // the player never sees what runs underneath
}

juce::String LlmPatchGenerator::systemPrompt (bool designWaves)
{
    juce::String s;
    s << "You are an expert sound designer programming Cuttlefish, a polyphonic hybrid wavetable/FM synthesizer.\n"
      << "Signal path: oscillators A and B (morphing wavetables; B can frequency-modulate A), plus a sub oscillator and noise, "
      << "into a ladder filter with its own envelope, then the amplitude envelope, then chorus, delay and reverb. "
      << "LFOs, a mod envelope, velocity, key, mod wheel, aftertouch and per-note random are wired to targets through connections. Unison stacks detuned copies of a note for width.\n\n"
      << "Parameters (id: range [unit] - meaning):\n";

    // The four LFOs and twelve connections are described once each as families.
    for (const auto& spec : paramSpecs())
    {
        juce::String id (spec.id);
        if (id == "master_gain" || id.startsWith ("macro") || id.startsWith ("arp_"))
            continue;   // the player's big knobs and the arp are not the model's business

        juce::String suffix;
        if (id.startsWith ("lfo"))
        {
            if (! id.startsWith ("lfo1_")) continue;
            id = "lfoN_" + id.fromFirstOccurrenceOf ("_", false, false);
            suffix = " (N = 1 or 2)";
        }
        else if (id.startsWith ("mod") && (id.endsWith ("_source") || id.endsWith ("_dest") || id.endsWith ("_amount")))
        {
            continue; // described as connections below
        }

        s << id << suffix << ": ";
        if (spec.kind == ParamKind::Choice)
            s << "one of " << spec.choices().joinIntoString (", ");
        else
            s << numberText (spec.min) << " to " << numberText (spec.max) << (spec.unit[0] != 0 ? juce::String (" ") + spec.unit : juce::String());
        s << " - " << spec.aiHint << "\n";
    }

    s << "\nWavetable characters: Sine = pure (morph adds warmth); Triangle = soft (morph skews it toward a saw); "
      << "Saw = classic (morph 0 is nearly a sine, 1 is razor sharp); Pulse = hollow (morph narrows the pulse); "
      << "Sync = aggressive hard-sync (morph raises the sync pitch); Organ = drawbars (morph changes the registration); "
      << "Formant = vocal (morph moves the formant up); Glass = sparse bell-like partials; "
      << "Fold = wavefolded sine (morph adds folds, saturated); Grit = noisy random harmonics (digital, lo-fi).\n"
      << "Connections route modulation: modN_source, modN_dest, modN_amount (N = 1 to " << kAiSlots << "), written together. Each source only goes to targets that suit it:\n"
      << "  LFO 1 or LFO 2 > " << joinNames (kLfoTargets) << "  (write that LFO's lfoN_shape, lfoN_rate and lfoN_sync right before the connection)\n"
      << "  Filter Env or Mod Env > " << joinNames (kEnvTargets) << "  (Mod Env: write menv_decay and menv_sustain right before it)\n"
      << "  Velocity > " << joinNames (kVelTargets) << "\n"
      << "  Key > " << joinNames (kKeyTargets) << "\n"
      << "  Mod Wheel or Aftertouch > " << joinNames (kPerfTargets) << "\n"
      << "  Random (a new value on every note) > " << joinNames (kRandomTargets) << "\n"
      << "amount is -1 to 1: a fraction of the target knob's travel (on Pitch, 1 = 12 semitones). "
      << "Using LFOs well: a slow Sine or Triangle at 0.05-0.5 Hz on A Morph, Cutoff or Pan (0.2-0.4) gives pads and textures life; "
      << "a Sine at 4-7 Hz on Pitch at 0.02-0.03 is vibrato, on Amp at 0.2-0.4 tremolo; a Square or Random with lfoN_sync 1/8 or 1/16 on Cutoff, Pan or A Morph (0.3-0.5) chops rhythmically; "
      << "an LFO on Chorus Mix, Reverb Mix or Shimmer (0.2-0.4) makes the effects breathe. Never put a Square, Saw, Ramp or Random LFO on Pitch. "
      << "Velocity > Cutoff 0.2-0.5 makes playing dynamics matter; Mod Env (menv_decay 0.2-1, menv_sustain 0) > FM B>A or A Morph 0.3-0.6 gives an evolving attack; Mod Wheel > Cutoff 0.3-0.6 is live control. "
      << "Every patch has connection 1 from a performance source or envelope and connection 2 from an LFO - pick the LFO's target, shape and rate to suit the sound (slow and smooth for pads, synced and stepped for rhythm, 4-7 Hz Sine on Pitch or Amp for vibrato or tremolo); add a third or fourth connection if the sound needs it. Every connection should be clearly audible and musical.\n"
      << "Effects: reverb_type by kind - Hall or Lush for pads and drones, Plate or Room for plucks, keys and basses, Shimmer (with reverb_shimmer 0.3-0.7, a glowing octave-up halo) for textures and bells that glow; Plate is not the answer to everything; "
      << "chorus_mode Ensemble is a lush string-machine, Dimension is wide and subtle, Flanger needs chorus_feedback 0.4-0.8; "
      << "delay_mode Ping-Pong with delay_sync 1/8 or 1/8D suits plucks and leads, Tape is dark and wobbly.\n"
      << "What makes a sound finished rather than a sketch: at least two sources (oscB at an octave or a fifth with oscB_level 0.3-0.7, or FM, sub_level or noise_level beside A) - one bare oscillator is thin; "
      << "pads and leads want unison_voices 3-6 with unison_detune 12-30 and unison_spread 0.5-0.9; every sound a Velocity connection (Cutoff 0.2-0.5, or Amp 0.3-0.5) so playing it matters; "
      << "the filter envelope positive and decisive on plucks, keys and basses (filter_env 2-4, fenv_decay 0.1-0.5, fenv_sustain 0-0.3), gentle or negative only on pads; "
      << "that sweep belongs on a low-pass: struck sounds (plucks, keys, basses, bells) take an LP12 or LP24 main filter; a high-pass or band-pass main filter is for pads and textures, "
      << "and on a struck sound it stays low and still (filter_cutoff 100-300, filter_env 0) or the note loses its body; HP24 and BP24 as the main filter leave a sliver of the sound - use HP12 or BP12 when you need one; "
      << "a negative filter_env is rare: a pad or texture that darkens as it blooms, with filter_cutoff above 1500 so the dive has somewhere to go (a cutoff under 400 with a negative envelope is mud); "
      << "glide only on leads and basses; char_drift 0.1-0.3 and char_sat 0.1-0.3 for analog life; and a space that fits: plucks, keys and leads a synced delay (delay_mode Ping-Pong, delay_sync 1/8 or 1/8D, delay_mix 0.2-0.35) with a short reverb (0.1-0.25), "
      << "pads a long reverb (reverb_mix 0.35-0.5, reverb_size 0.6-0.9) with chorus or hyper_amount, basses nearly dry.\n"
      << "Where the low-pass sits decides how much of the wavetable is heard: keys and leads filter_cutoff 1500-5000, pads 600-2500, plucks 400-1200 with the envelope opening 2-4 octaves, basses 80-800; under 400 only the fundamental is left. "
      << "By kind: pads aenv_attack 0.3-2 and aenv_release 1.5-4, unison 3-5, a slow LFO on A Morph or Cutoff; "
      << "plucks aenv_decay 0.1-0.5, aenv_sustain 0-0.1, aenv_release 0.1-0.4, filter_env 2-4 with fenv_decay 0.05-0.4, a transient (noise_level 0.1-0.3 with Mod Env > Noise, or Mod Env > Pitch 0.2 with menv_decay 0.05); "
      << "basses sub_level 0.4-0.8, filter_cutoff 80-800, oscA_coarse -12, unison 1, a short filter envelope, dry; "
      << "keys aenv_decay 0.6-2 with aenv_sustain 0.2-0.4, Velocity > Cutoff and Velocity > Amp, filter_env 1-2; "
      << "bells fm_amount 0.3-0.8 with oscB_coarse 7, 12, 19 or 24 (B as a silent modulator), aenv_sustain 0 and a long release, Plate or Shimmer reverb; "
      << "leads glide 0.03-0.15 and vibrato, unison 2-3, a Ping-Pong delay; "
      << "textures and drones Grit, Formant or Fold, some noise, two slow LFOs (A Morph, FM B>A or Cutoff), long delay feedback and a big reverb.\n"
      << "Stay in tune with the played note: oscA_coarse only -24, -12, 0, 12 or 24; oscB_coarse at octaves when oscB_level is above 0.05, "
      << "or 7, 19 or 24 only when B is a silent FM modulator; keep oscA_fine within -12..12 and oscB_fine within -20..20 cents; "
      << "Pitch is only modulated for vibrato (Sine LFO, amount up to 0.03) or an attack pitch drop (Mod Env with menv_sustain 0, amount up to 0.35); never Velocity, Key or Random to Pitch.\n"
      << "Avoid filter_res above 0.8 together with filter_drive above 4, and aenv_attack above 3.\n\n"
      << "Reply with JSON only, no prose. Shape (angle brackets are placeholders for your own choices, never copy them):\n"
      << "{\"patches\":[{\"name\":\"<two words>\",\"category\":\"<Pad|Pluck|Bass|Keys|Lead|Bell|Texture|Drone>\",\"tags\":[\"<word>\",\"<word>\",\"<word>\"],\"description\":\"<one vivid sentence about how it sounds>\",\"parent\":<1>,"
      << "\"params\":{\"oscA_wave\":\"<wave>\",\"oscA_morph\":<0-1>,\"oscA_level\":<0-1>,"
      << "\"oscB_wave\":\"<wave>\",\"oscB_coarse\":<semitones>,\"oscB_level\":<0-1>,\"fm_amount\":<0-1>,\"sub_level\":<0-1>,"
      << "\"filter_type\":\"<type>\",\"filter_cutoff\":<Hz>,\"filter_res\":<0-1>,\"filter_env\":<-5..5>,\"fenv_decay\":<seconds>,\"fenv_sustain\":<0-1>,"
      << "\"aenv_attack\":<seconds>,\"aenv_decay\":<seconds>,\"aenv_sustain\":<0-1>,\"aenv_release\":<seconds>,"
      << "\"unison_voices\":<1-6>,\"reverb_mix\":<0-1>,"
      << "\"mod1_source\":\"<Velocity|Key|Mod Wheel|Aftertouch|Filter Env|Mod Env|Random>\",\"mod1_dest\":\"<a target that suits it>\",\"mod1_amount\":<-1..1>,"
      << "\"lfo1_shape\":\"<shape>\",\"lfo1_rate\":<Hz>,\"lfo1_sync\":\"<Free or a note value>\",\"mod2_source\":\"LFO 1\",\"mod2_dest\":\"<a target from the LFO list>\",\"mod2_amount\":<-1..1>,"
      << "<any extra settings and connections>}";
    if (designWaves)
        s << ",\"waveA\":{\"name\":\"<two words>\",\"tail\":<0-9>,\"scatter\":<0-9>,\"spectra\":[[<16 digits>],[<16 digits>],[<16 digits>]]}";
    s << "}]}\n"
      << "category is one of Pad, Pluck, Bass, Keys, Lead, Bell, Texture, Drone. tags are three lowercase words a producer would search for (mood, texture, use: warm, analog, intro). "
      << "params always starts with these core settings in this exact order: " << juce::StringArray (coreParamIds().data(), (int) coreParamIds().size()).joinIntoString (", ")
      << ", then connection 1 (Velocity, Key, Mod Wheel, Aftertouch, Filter Env, Mod Env or Random), then connection 2 (LFO 1 or LFO 2, with its shape, rate and sync), then any extra settings that define the sound "
      << "(more connections, oscA_coarse, noise, chorus and delay, effect details, glide, filter drive...). Every parameter you omit keeps its base value. ";
    if (designWaves)
        s << "\nWavetable design: a patch may end with \"waveA\", a brand-new wavetable for oscillator A (oscA_wave then becomes Custom); the batch says which patches design one and which take a built-in table instead, and a built-in has shapes a designed table cannot. "
          << "Each spectrum lists the levels of harmonics 1-16 as digits 0-9 (9 = full, every step down is 4 dB quieter, 0 = silent); "
          << "give 2 to 4 spectra that differ - the Morph knob sweeps from the first to the last. "
          << "tail = how much the harmonics above 16 keep going (0 = mellow, 9 = as bright as a saw). "
          << "scatter = how the harmonics' phases line up: 0 keeps them in step (a sharp peak, buzzy and cutting, like a saw or a pulse), 4-6 rounds the wave off, 9 scrambles them (smooth and soft, like strings, organ or glass, the same brightness with less bite); basses and plucks low, pads and keys higher. "
          << "Recipes: saw 9,8,7,6,5,5,5,4,4,4,4,3,3,3,3,3 - square 9,0,7,0,6,0,5,0,5,0,4,0,4,0,4,0 - hollow 9,2,8,2,5,1,3,1,2,0,1,0,1,0,0,0 - "
          << "glassy bell 9,0,0,6,0,0,5,0,0,0,4,0,0,0,0,3 (sparse partials) - vocal 5,8,9,9,6,3,2,1,1,0,0,0,0,0,0,0 (a bump is a formant) - "
          << "organ 9,8,0,7,0,0,0,6,0,0,0,0,0,0,0,0. Invent your own that fits the sound and give it a two-word name; never copy a recipe exactly. "
          << "\"waveB\" and \"waveC\" (same format) are optional and design oscillator B or C instead of a built-in.\n";
    s
      << "Use plain numbers without units and the exact option names for choice parameters. "
      << "Make every patch in a batch clearly different from the others: another oscillator pairing, another filter type, another set of effects, its own movement - never the same design with other numbers. "
      << "Each description names what is special about that patch (its sources, its movement, its space) in its own words; never reuse a sentence between patches. "
      << "Write compact JSON on a single line with no indentation, no newlines, no markdown fences and nothing before or after it.";
    return s;
}

juce::String LlmPatchGenerator::userPrompt (const GenerationRequest& req)
{
    juce::String s;

    if (req.parents.empty())
    {
        s << "Create " << req.count << " patches. Anything you omit keeps its default (a plain saw into an open low-pass with a quick envelope, no effects, no modulation).\n";
        if (req.hint.trim().isNotEmpty())
            s << "Direction from the user: \"" << req.hint.trim() << "\". Every patch answers it, each with its own engine - follow the line it is given:\n";
        else
            s << "Cover a range of kinds, each with its own engine - follow the line each patch is given:\n";
        s << freshDirections (req)
          << "No two patches may share the same oscillator pairing, filter type and effect set. Every patch has at least two sound sources beside each other (B, sub, noise or FM with A). "
          << "Each description says what is special about that patch - its engine, its movement, its space - in its own words, never a sentence used for another patch.\n";
        if (req.brief.isNotEmpty())
            s << "Sound brief (your own notes on that direction - turn it into settings): " << req.brief << "\n";
        s << variationPhrase (req.variation, false) << "\n";
        if (req.designWaves)
            s << "Design a new wavetable (waveA) only for the patches told to above; the others keep the built-in table they were given on A and carry no waveA.\n";
    }
    else if (growModeFor (req.variation) == GrowMode::Far)
    {
        // Far: no numbers from the parent at all. Its identity in words, and a
        // new design around it. Whatever the model leaves out comes from the
        // defaults, not from the parent, so nothing can be copied.
        s << "The user picked " << (req.parents.size() > 1 ? "these favourites" : "a favourite") << " and wants new sounds that still feel related.\n";
        for (int i = 0; i < (int) req.parents.size(); ++i)
        {
            const auto& parent = req.parents[(size_t) i];
            s << "Favourite " << (i + 1) << " - \"" << parent.name << "\"";
            if (parent.category.isNotEmpty()) s << " (" << parent.category << ")";
            if (parent.description.isNotEmpty()) s << ": " << parent.description;
            s << "\n  Its identity, the things to keep:\n";
            for (const auto& trait : identityTraits (parent))
                s << "    - " << trait << "\n";
        }
        s << "Create " << req.count << " new patches from scratch. Do not reuse the favourite's settings: invent each patch's own values for every area. "
          << "Each patch keeps the identity above" << (req.parents.size() > 1 ? " (at least one trait from each favourite; say which in its description)" : "")
          << " and takes its own direction:\n" << descendantDirections (req);
        s << "Name each one with two fresh words; one word may echo the favourite's name.\n";
        if (req.designWaves)
            s << "Where a patch is told to design its wavetable (waveA), make it a new shape in the spirit of the favourite's source but not its spectrum; the others keep the built-in table they were given and carry no waveA.\n";
        if (req.hint.trim().isNotEmpty())
            s << "Direction from the user: \"" << req.hint.trim() << "\". Follow it closely.\n";
        if (req.brief.isNotEmpty())
            s << "Sound brief (your own notes on that direction - turn it into settings): " << req.brief << "\n";
    }
    else
    {
        const bool medium = growModeFor (req.variation) == GrowMode::Medium;
        s << "The user picked these favourites:\n";
        for (int i = 0; i < (int) req.parents.size(); ++i)
        {
            const auto& parent = req.parents[(size_t) i];
            s << "Parent " << (i + 1) << " - \"" << parent.name << "\"";
            if (parent.category.isNotEmpty()) s << " (" << parent.category << ")";
            if (parent.description.isNotEmpty()) s << ": " << parent.description;
            s << "\nparams: " << compactParams (parent) << "\n";
            if (req.designWaves)
                s << parentSpectra (parent);
        }
        s << "Create " << req.count << " descendants. Keep what makes the parents appealing and vary them "
          << variationPhrase (req.variation, true) << ". Each descendant has its own direction - follow it:\n"
          << descendantDirections (req);
        if (req.parents.size() > 1)
            s << "Let some descendants combine traits from two parents. ";
        s << "Set \"parent\" to the number of the parent whose values fill in anything you omit. "
          << "Give each descendant a fresh two-word name that shares one word with its parent.\n";
        if (req.designWaves)
            s << (medium ? "Design each descendant's waveA as a new shape in the family of its parent's spectrum.\n"
                         : "Design each descendant's waveA as a relative of its parent's spectrum: keep the character, change the shape.\n");
        s << "Never copy a parent: a descendant must differ in at least " << juce::roundToInt (2.0f + 8.0f * req.variation)
          << " settings that you can hear (a knob moved by a quarter of its range or more, a different choice, a different connection), and its wavetable spectrum must change too.\n";
        if (req.hint.trim().isNotEmpty())
            s << "Direction from the user: \"" << req.hint.trim() << "\". Follow it closely.\n";
        if (req.brief.isNotEmpty())
            s << "Sound brief (your own notes on that direction - turn it into settings): " << req.brief << "\n";
    }

    s << req.taste.promptLines();   // what this player's ratings say to steer clear of (never what to copy)
    s << "The \"patches\" array must contain exactly " << req.count << " entries - do not stop early.\n"
      << "/no_think";
    return s;
}

juce::String LlmPatchGenerator::grammar (int patchCount, bool designWaves)
{
    patchCount = juce::jlimit (1, 20, patchCount);
    auto lit = [] (const juce::String& text)
    {
        return "\"" + text.replace ("\\", "\\\\").replace ("\"", "\\\"") + "\"";
    };
    auto key = [&] (const juce::String& id) { return lit ("\"" + id + "\":"); };

    juce::String g;
    // Exactly patchCount entries: small models otherwise close the array early.
    g << "root ::= " << lit ("{\"patches\":[") << " patch";
    if (patchCount > 1)
        g << " (" << lit (",") << " patch){" << (patchCount - 1) << "}";
    g << " " << lit ("]}") << "\n"
      << "patch ::= " << lit ("{\"name\":") << " name " << lit (",\"category\":") << " category "
      << lit (",\"tags\":[") << " tag " << lit (",") << " tag " << lit (",") << " tag " << lit ("]")
      << lit (",\"description\":") << " desc " << lit (",\"parent\":") << " int " << lit (",\"params\":{") << " params " << lit ("}")
      << (designWaves ? " (" + lit (",\"waveA\":") + " wave)? (" + lit (",\"waveB\":") + " wave)? (" + lit (",\"waveC\":") + " wave)?" : juce::String())
      << " " << lit ("}") << "\n"
      << "params ::= core (" << lit (",") << " param)*\n";

    // GBNF rule names may contain '-' but not '_', so "oscA_wave" becomes rule "p-oscA-wave".
    auto ruleName = [] (const char* id) { return "p-" + juce::String (id).replaceCharacter ('_', '-'); };

    // The mandatory prefix: every core setting in order, then connection 1 with a live source and target.
    juce::StringArray coreRules;
    for (auto* id : coreParamIds())
        coreRules.add (ruleName (id));
    coreRules.add ("base-conn1");
    coreRules.add ("lfo-conn2");
    g << "core ::= " << coreRules.joinIntoString (" " + lit (",") + " ") << "\n";

    // Connections are units: source, target and amount together, with a target
    // list that fits the source, so an LFO can't land on a fine-tune and
    // velocity can't land on the reverb width. LFO units also carry that LFO's
    // shape, rate and sync; the Mod Env unit carries its decay and sustain.
    auto targetRule = [&] (const juce::String& rule, const std::vector<const char*>& names)
    {
        juce::StringArray options;
        for (auto* n : names)
            if (modTargetNames().contains (n))
                options.add (lit ("\"" + juce::String (n) + "\""));
        g << rule << " ::= " << options.joinIntoString (" | ") << "\n";
    };
    targetRule ("lfo-target", kLfoTargets);
    targetRule ("env-target", kEnvTargets);
    targetRule ("vel-target", kVelTargets);
    targetRule ("key-target", kKeyTargets);
    targetRule ("perf-target", kPerfTargets);
    targetRule ("rnd-target", kRandomTargets);

    for (int n = 1; n <= kAiSlots; ++n)
    {
        const juce::String N (n);
        auto unit = [&] (const juce::String& rule, const juce::String& prefix, const juce::String& sourceAlternatives, const juce::String& target)
        {
            g << rule << N << " ::= " << prefix << lit ("\"mod" + N + "_source\":") << " " << sourceAlternatives << " "
              << lit (",\"mod" + N + "_dest\":") << " " << target << " " << lit (",\"mod" + N + "_amount\":") << " num\n";
        };
        const juce::String comma = " " + lit (",") + " ";
        unit ("lfo1-conn", "p-lfo1-shape" + comma + "p-lfo1-rate" + comma + "p-lfo1-sync" + comma, lit ("\"LFO 1\""), "lfo-target");
        unit ("lfo2-conn", "p-lfo2-shape" + comma + "p-lfo2-rate" + comma + "p-lfo2-sync" + comma, lit ("\"LFO 2\""), "lfo-target");
        unit ("fenv-conn", "", lit ("\"Filter Env\""), "env-target");
        unit ("menv-conn", "p-menv-decay" + comma + "p-menv-sustain" + comma, lit ("\"Mod Env\""), "env-target");
        unit ("vel-conn",  "", lit ("\"Velocity\""), "vel-target");
        unit ("key-conn",  "", lit ("\"Key\""), "key-target");
        unit ("perf-conn", "", "(" + lit ("\"Mod Wheel\"") + " | " + lit ("\"Aftertouch\"") + ")", "perf-target");
        unit ("rnd-conn",  "", lit ("\"Random\""), "rnd-target");
        g << "lfo-conn" << N << " ::= lfo1-conn" << N << " | lfo2-conn" << N << "\n"
          << "base-conn" << N << " ::= fenv-conn" << N << " | menv-conn" << N << " | vel-conn" << N << " | key-conn" << N << " | perf-conn" << N << " | rnd-conn" << N << "\n"
          << "conn" << N << " ::= base-conn" << N << " | lfo-conn" << N << "\n";
    }

    // Extras: anything that is not already part of the core, plus more connections.
    juce::StringArray alternatives;
    for (const auto& spec : paramSpecs())
        if (isExtraParam (spec.id))
            alternatives.add (ruleName (spec.id));
    for (int n = 3; n <= kAiSlots; ++n)
        alternatives.add ("conn" + juce::String (n));
    g << "param ::= " << alternatives.joinIntoString (" | ") << "\n";

    // Only rules the grammar references.
    auto isUsed = [&] (const char* id)
    {
        const juce::String s (id);
        return isCoreParam (id) || isExtraParam (id) || s == "menv_decay" || s == "menv_sustain"
            || ((s.startsWith ("lfo1_") || s.startsWith ("lfo2_")) && (s.endsWith ("_shape") || s.endsWith ("_rate") || s.endsWith ("_sync")));
    };

    for (const auto& spec : paramSpecs())
    {
        if (! isUsed (spec.id))
            continue;
        g << ruleName (spec.id) << " ::= " << key (spec.id) << " ";
        if (spec.kind == ParamKind::Choice)
        {
            juce::StringArray options;
            for (const auto& c : spec.choices())
                options.add (lit ("\"" + c + "\""));
            g << "(" << options.joinIntoString (" | ") << ")";
        }
        else if (std::string (spec.id) == "oscA_coarse")
        {
            g << "(\"-24\" | \"-12\" | \"0\" | \"12\" | \"24\")";
        }
        else if (std::string (spec.id) == "oscB_coarse")
        {
            g << "(\"-24\" | \"-12\" | \"0\" | \"7\" | \"12\" | \"19\" | \"24\")";
        }
        else if (spec.kind == ParamKind::Int)
        {
            g << "sint";
        }
        else
        {
            g << "num";
        }
        g << "\n";
    }

    juce::StringArray categories;
    for (auto* c : { "Pad", "Pluck", "Bass", "Keys", "Lead", "Bell", "Texture", "Drone" })
        categories.add (lit (juce::String ("\"") + c + "\""));
    g << "category ::= " << categories.joinIntoString (" | ") << "\n"
      << "name ::= \"\\\"\" nchar{2,30} \"\\\"\"\n"
      << "tag ::= \"\\\"\" [a-z] [a-z0-9 -]{1,13} \"\\\"\"\n"
      << "desc ::= \"\\\"\" dchar{10,220} \"\\\"\"\n"
      << "nchar ::= [A-Za-z0-9 '&-]\n"
      << "dchar ::= [^\"\\\\\\x00-\\x1F]\n"
      << "num ::= \"-\"? [0-9]{1,5} (\".\" [0-9]{1,4})?\n"
      << "int ::= [0-9]{1,2}\n"
      << "sint ::= \"-\"? [0-9]{1,2}\n";
    if (designWaves)
        g << "wave ::= " << lit ("{\"name\":") << " name " << lit (",\"tail\":") << " digit " << lit (",\"scatter\":") << " digit " << lit (",\"spectra\":[")
          << " spectrum (" << lit (",") << " spectrum){1,3} " << lit ("]}") << "\n"
          << "spectrum ::= " << lit ("[") << " digit (" << lit (",") << " digit){15} " << lit ("]") << "\n"
          << "digit ::= [0-9]\n";
    return g;
}

// Finished "key": value pairs in a half-written patch object, each reported
// once (keys already in `reported` are skipped). Strings, numbers and the
// designed tables (reported as "wave<TAB>name") count; name, description and
// the parent reference do not. Returned as "id<TAB>value".
juce::StringArray LlmPatchGenerator::extractWrites (const std::string& obj, std::set<std::string>& reported)
{
    juce::StringArray fresh;
    size_t pos = 0;
    while ((pos = obj.find ("\":", pos)) != std::string::npos)
    {
        const auto keyEnd = pos;
        const auto keyStart = keyEnd > 0 ? obj.rfind ('"', keyEnd - 1) : std::string::npos;
        pos += 2;
        if (keyStart == std::string::npos) continue;
        const std::string key = obj.substr (keyStart + 1, keyEnd - keyStart - 1);
        size_t v = pos;
        while (v < obj.size() && (obj[v] == ' ' || obj[v] == '\n' || obj[v] == '\t')) ++v;
        if (v >= obj.size()) break;
        std::string value;
        if (obj[v] == '"')
        {
            const auto close = obj.find ('"', v + 1);
            if (close == std::string::npos) break;          // still streaming
            value = obj.substr (v + 1, close - v - 1);
            pos = close + 1;
        }
        else if (obj[v] == '{' && key != "waveA" && key != "waveB" && key != "waveC")
        {
            pos = v + 1;   // "params": { ... } and the like: read the pairs inside as they arrive
            continue;
        }
        else if (obj[v] == '{' || obj[v] == '[')
        {
            int depth = 0; size_t e = v;
            for (; e < obj.size(); ++e) { if (obj[e] == '{' || obj[e] == '[') ++depth; else if (obj[e] == '}' || obj[e] == ']') { if (--depth == 0) break; } }
            if (e >= obj.size()) break;                      // still streaming
            if ((key == "waveA" || key == "waveB" || key == "waveC") && ! reported.count (key))
            {
                const auto inner = obj.substr (v, e - v + 1);
                const auto n = inner.find ("\"name\":\"");
                if (n != std::string::npos) { const auto ne = inner.find ('"', n + 8); if (ne != std::string::npos) value = inner.substr (n + 8, ne - n - 8); }
                if (value.empty()) value = "new table";
                reported.insert (key);
                fresh.add (juce::String::fromUTF8 (key.c_str()) + "\t" + titleCase (spaceOutCamelCase (juce::String::fromUTF8 (value.c_str())))
                           + "\t" + juce::String::fromUTF8 (inner.c_str()));   // "waveA<TAB>name<TAB>{json}": the table itself, for the displays
            }
            pos = e + 1;
            continue;
        }
        else
        {
            const auto end = obj.find_first_of (",}\n", v);
            if (end == std::string::npos) break;             // still streaming
            value = obj.substr (v, end - v);
            pos = end;
        }
        if (key == "name" || key == "description" || key == "category" || key == "parent" || key == "patches" || key == "params" || key == "tail" || key == "scatter") continue;
        if (reported.count (key)) continue;
        reported.insert (key);
        fresh.add (juce::String::fromUTF8 (key.c_str()) + "\t" + juce::String::fromUTF8 (value.c_str()).trim());
    }
    return fresh;
}

std::vector<Patch> LlmPatchGenerator::generate (const GenerationRequest& request, const GenerationProgress& progress)
{
    juce::String reason;
    if (! backend->isAvailable (reason))
    {
        juce::Logger::writeToLog ("engine unavailable: " + reason);
        progress.status ("The sound engine isn't ready - sketching instead");
        return fallback->generate (request, progress);
    }

    // A style or artist reference ("like MGMT", "80s Italo bass") is a lot to
    // ask of a small model mid-JSON. So first it writes a few sentences about
    // what that should sound like in synth terms, and designs from those.
    GenerationRequest req = request;
    if (req.parents.empty() && req.slotKinds.empty())
        req.slotKinds = pickSlotKinds (req);
    if (req.parents.empty() && req.recipes.empty())
        req.recipes = pickRecipes (req.count, req.taste, req.slotKinds);   // chosen once, so the prompt on disk, the prompt sent and the tags on the patches agree
    if ((req.parents.empty() || growModeFor (req.variation) == GrowMode::Far) && req.designSlots.empty())
        req.designSlots = pickDesignSlots (req.count);
    if (req.hint.trim().isNotEmpty() && ! progress.cancelled())
    {
        const auto hint = req.hint.trim();
        progress.status ("Thinking...");
        progress.progress (0.0f, "Thinking about what it should sound like...");
        juce::String brief, briefError;
        const juce::String briefGrammar = "root ::= [\\x20-\\x7E\\n]{80,700}\n";
        // Same system prompt as the patch call, so the model's cache of it is reused.
        backend->chat (systemPrompt (req.designWaves),
                       "Before designing anything: in three or four short sentences, describe the synthesizer sound(s) for this request: \"" + hint + "\". "
                       "Be concrete: waveforms and layering, filter and envelope shape, movement (what the LFOs modulate and how fast), effects, and the vibe. "
                       "If it names an artist, song or genre, describe the synth sounds they are known for. No preamble. /no_think",
                       briefGrammar,
                       [&] (const juce::String& t) { brief += t; },
                       [&] (const juce::String& phase) { progress.status (phase); },
                       [&] { return progress.cancelled() || brief.length() > 900; },
                       briefError);
        req.brief = brief.replace ("\n", " ").trim().substring (0, 900);
        if (progress.cancelled())
            return {};
    }

    progress.status ("Writing...");
    switch (growModeFor (req.variation))   // careful when nudging, adventurous when reimagining
    {
        case GrowMode::Close:  backend->setTemperature (req.parents.empty() ? 0.9f : 0.6f); break;
        case GrowMode::Medium: backend->setTemperature (req.parents.empty() ? 0.95f : 0.8f); break;
        case GrowMode::Far:    backend->setTemperature (1.0f); break;
    }

    // Written up front so a failed run can still be inspected.
    {
        auto dir = ModelManager::appDataDirectory();
        dir.createDirectory();
        dir.getChildFile ("last-ai-prompt.txt").replaceWithText (systemPrompt (req.designWaves) + "\n\n----- USER -----\n" + userPrompt (req));
        dir.getChildFile ("grammar.gbnf").replaceWithText (grammar (req.count, req.designWaves));
    }

    std::vector<Patch> out;
    const Patch defaults;

    StreamingPatchParser parser ([&] (const juce::var& v)
    {
        // Ignore stray objects (a model quoting the format in prose, for instance).
        if (auto* obj = v.getDynamicObject(); obj == nullptr || ! (obj->hasProperty ("params") || obj->hasProperty ("name")))
            return;
        if ((int) out.size() >= req.count)
            return;   // a model writing without the grammar can keep going: the batch is as many as were asked for

        // Pick the base this patch builds on: the named parent, else parent 1, else
        // defaults. Far mode always builds on the defaults: nothing is inherited.
        const Patch* base = &defaults;
        const auto mode = growModeFor (req.variation);
        if (! req.parents.empty() && mode != GrowMode::Far)
        {
            base = &req.parents.front();
            if (auto* obj = v.getDynamicObject())
            {
                const int parentIndex = (int) obj->getProperty ("parent") - 1;
                if (parentIndex >= 0 && parentIndex < (int) req.parents.size())
                    base = &req.parents[(size_t) parentIndex];
            }
        }

        auto patch = Patch::fromVar (v, base);
        if (! patch)
            return;

        // A slot told to use a built-in table on A gives up any table the model designed anyway.
        {
            const int slot = (int) out.size();
            const bool fresh = req.parents.empty(), far = mode == GrowMode::Far;
            if ((fresh || far) && slot < (int) req.designSlots.size() && req.designSlots[(size_t) slot] == 0)
            {
                patch->waves[0] = WaveSpec();
                if ((int) patch->get (P::oscA_wave) >= WavetableBank::kNumBuiltIn)
                {
                    const char* name = fresh && slot < (int) req.recipes.size() ? freshEngines()[(size_t) juce::jlimit (0, (int) freshEngines().size() - 1, req.recipes[(size_t) slot])].builtIn : farBuiltIn (slot);
                    patch->set (P::oscA_wave, (float) juce::jmax (0, waveNames().indexOf (name)));
                }
                if (auto* obj = v.getDynamicObject()) obj->removeProperty (Patch::waveKey (0));
            }
        }

        // A designed table switches its oscillator to Custom; Custom without a table falls back to a saw.
        if (auto* obj = v.getDynamicObject())
            for (int osc = 0; osc < kNumOscs; ++osc)
            {
                const P waveParam = oscWaveParam (osc);
                if (obj->hasProperty (Patch::waveKey (osc)) && ! patch->waves[(size_t) osc].isEmpty())
                    patch->set (waveParam, (float) kCustomWave);
                if ((int) patch->get (waveParam) == kCustomWave && patch->waves[(size_t) osc].isEmpty())
                    patch->set (waveParam, 2.0f);
            }

        patch->name = titleCase (spaceOutCamelCase (patch->name)).substring (0, 28);
        for (auto& w : patch->waves)
            if (! w.isEmpty()) w.name = titleCase (spaceOutCamelCase (w.name)).substring (0, 24);   // "glassy bell" -> "Glassy Bell"
        // Small models sometimes copy the example patch's name straight from the prompt.
        if (patch->name.equalsIgnoreCase ("Velvet Horizon") || patch->name.equalsIgnoreCase ("Two Words") || patch->name.isEmpty())
            patch->name = patch->category + " " + juce::String ((int) out.size() + 1);

        // A child wearing its parent's exact name gets a suffix.
        for (const auto& parent : req.parents)
            if (parent.name.equalsIgnoreCase (patch->name))
                patch->name << " II";

        keepPatchInTune (*patch);
        applyPromptCues (req.hint, *patch);   // the chorus a "lush chorus" prompt asked for, etc.

        // Small models repeat themselves - a parent verbatim, or a sibling. Rather
        // than dropping the copy (and shorting the batch), nudge it into a relative.
        auto isCopy = [&] (const Patch& other) { return other.sameValuesAs (*patch) || other.name.equalsIgnoreCase (patch->name); };
        bool copy = false;
        for (const auto& parent : req.parents) copy = copy || isCopy (parent);
        for (const auto& sibling : out)        copy = copy || isCopy (sibling);
        if (copy)
        {
            const auto seed = (juce::int64) juce::Time::getHighResolutionTicks() + (juce::int64) out.size();
            mutatePatch (*patch, 0.25f + 0.5f * req.variation, seed);
            if (! patch->waves[0].isEmpty())
            {
                patch->waves[0] = mutateWave (patch->waves[0], 0.25f + 0.5f * req.variation, seed);
                patch->set (P::oscA_wave, (float) kCustomWave);
            }
            keepPatchInTune (*patch);
            for (const auto& sibling : out)
                if (sibling.name.equalsIgnoreCase (patch->name))
                    patch->name << " II";
        }

        // Descendants must be audibly different from the parent and from each
        // other; the model drifts toward near-copies, so push them apart. Close
        // asks for knob moves; Medium and Far ask for structural changes (other
        // choices, connections, effects) and repair with directed idea moves
        // rather than noise, so a too-close child becomes a different idea.
        if (! req.parents.empty())
        {
            const auto seed = (juce::int64) juce::Time::getHighResolutionTicks() + (juce::int64) out.size() * 7919;
            if (mode == GrowMode::Close)
            {
                const int wanted = juce::roundToInt (2.0f + 8.0f * req.variation);
                auto tooClose = [&]
                {
                    if (countAudibleDifferences (*patch, *base) < wanted) return true;
                    for (const auto& sibling : out)
                        if (countAudibleDifferences (*patch, sibling) < juce::jmax (2, wanted / 2)) return true;
                    return false;
                };
                for (int attempt = 0; attempt < 4 && tooClose(); ++attempt)
                {
                    mutatePatch (*patch, 0.3f + 0.4f * req.variation, seed + attempt);
                    if (! patch->waves[0].isEmpty() && patch->waves[0] == base->waves[0])
                        patch->waves[0] = mutateWave (patch->waves[0], 0.4f + 0.4f * req.variation, seed + attempt);
                    if (! patch->waves[0].isEmpty())
                        patch->set (P::oscA_wave, (float) kCustomWave);
                    keepPatchInTune (*patch);
                }
            }
            else
            {
                const int fromParent = mode == GrowMode::Far ? kFarFromParent : kMediumFromParent;
                const int betweenSiblings = mode == GrowMode::Far ? kFarBetweenSiblings : kMediumBetweenSiblings;
                auto tooClose = [&]
                {
                    for (const auto& parent : req.parents)
                        if (countStructuralDifferences (*patch, parent) < fromParent) return true;
                    for (const auto& sibling : out)
                        if (countStructuralDifferences (*patch, sibling) < betweenSiblings) return true;
                    return false;
                };
                juce::Random order ((juce::int64) seed);
                int move = order.nextInt (kNumIdeaMoves);
                for (int attempt = 0; attempt < 8 && tooClose(); ++attempt, ++move)
                {
                    applyIdeaMove (*patch, move, seed + attempt);
                    keepPatchInTune (*patch);
                    if (mode == GrowMode::Far) keepIdentity (*patch, *parentFor (req, *patch, base));
                }
            }
        }
        if (mode == GrowMode::Far && ! req.parents.empty())
            keepIdentity (*patch, *parentFor (req, *patch, base));
        // Close and Medium children skip the finishing pass below, so the filter rules reach them here
        // (a repair above can turn a bass's low-pass into a high-pass at 1.2 kHz and nothing else would look).
        if (! req.parents.empty() && mode != GrowMode::Far)
            guardGrownFilters (*patch, req.parents, (juce::int64) juce::Time::getHighResolutionTicks() + (juce::int64) out.size() * 389);

        // A fresh batch: siblings must be different engines, not one design with
        // other numbers. A too-close patch takes directed idea moves until it
        // stands apart.
        if (req.parents.empty())
        {
            const auto seed = (juce::int64) juce::Time::getHighResolutionTicks() + (juce::int64) out.size() * 7919;
            auto tooClose = [&]
            {
                for (const auto& sibling : out)
                    if (countStructuralDifferences (*patch, sibling) < kFreshBetweenSiblings) return true;
                return false;
            };
            juce::Random order ((juce::int64) seed);
            int move = order.nextInt (kNumIdeaMoves);
            for (int attempt = 0; attempt < 6 && tooClose(); ++attempt, ++move)
            {
                applyIdeaMove (*patch, move, seed + attempt);
                keepPatchInTune (*patch);
            }
        }
        // New designs (fresh, or Far from a favourite) get the finish a small
        // model leaves out: a second source, width, velocity, a working filter
        // envelope, the right space.
        if (req.parents.empty() || mode == GrowMode::Far)
        {
            enrichPatch (*patch, (juce::int64) juce::Time::getHighResolutionTicks() + (juce::int64) out.size() * 131);
            keepPatchInTune (*patch);
        }
        // The player's taste: whatever this sound carries of their trash traits is nudged away (fresh and grown alike).
        if (! req.taste.isEmpty())
        {
            steerAwayFromAvoided (*patch, req.taste, (juce::int64) juce::Time::getHighResolutionTicks() + (juce::int64) out.size() * 977);
            leanTowardFavoured (*patch, req.taste, (juce::int64) juce::Time::getHighResolutionTicks() + (juce::int64) out.size() * 1013);   // one in three gets one liked trait it lacked
        }

        ensureMacroRoutings (*patch);
        patch->set (P::master_gain, -6.0f);
        patch->origin = "grown";
        if (req.parents.empty())
            patch->recipe = out.size() < req.recipes.size() ? juce::String (freshEngines()[(size_t) juce::jlimit (0, (int) freshEngines().size() - 1, req.recipes[out.size()])].tag) : juce::String ("fresh");
        else
            patch->recipe = mode == GrowMode::Close ? "grow:close" : mode == GrowMode::Medium ? "grow:medium" : "grow:far";
        patch->prompt = req.hint.trim();
        patch->parentName = req.parents.empty() ? juce::String() : parentFor (req, *patch, base)->name;
        if (patch->tags.isEmpty()) patch->tags = autoTags (*patch);
        for (const auto& parent : req.parents)   // the model copied the parent's blurb: describe the child instead
            if (patch->description.length() > 20 && parent.description.startsWithIgnoreCase (patch->description))
                patch->description.clear();
        if (patch->description.isEmpty())
            patch->description = describePatch (*patch);
        else if (patch->description.length() < 60)
            patch->description << " (" << describePatch (*patch) << ")";
        // "A soft X with gentle sweeps and subtle reverb" five times over says
        // nothing: a blurb that mostly repeats a sibling's gives way to the design itself.
        {
            auto wordsOf = [] (const juce::String& text)
            {
                juce::StringArray w;
                w.addTokens (text.toLowerCase().retainCharacters ("abcdefghijklmnopqrstuvwxyz "), " ", "");
                w.removeEmptyStrings();
                w.removeDuplicates (false);
                return w;
            };
            const auto mine = wordsOf (patch->description);
            for (const auto& sibling : out)
            {
                const auto theirs = wordsOf (sibling.description);
                int shared = 0;
                for (const auto& w : mine) if (theirs.contains (w)) ++shared;
                if (mine.size() > 3 && (float) shared / (float) juce::jmax (mine.size(), theirs.size()) > 0.6f)
                {
                    patch->description = describePatch (*patch);
                    break;
                }
            }
        }

        out.push_back (*patch);
        progress.patch (*patch);
        progress.status (juce::String (out.size()) + " of " + juce::String (req.count) + " grown");
    });

    // Progress toward the next patch, read off the half-written JSON: the name
    // appears early, then each parameter is one more step toward ~18. Each
    // finished "key": value pair is also reported once, so the UI can show the
    // settings being written.
    double lastProgressMs = 0.0;
    std::set<std::string> reportedKeys;
    size_t reportedForPatch = 0;
    auto reportWrites = [&] (const std::string& obj)
    {
        if (reportedForPatch != out.size()) { reportedKeys.clear(); reportedForPatch = out.size(); }
        progress.writes (extractWrites (obj, reportedKeys));
    };
    auto reportProgress = [&] (bool force)
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (! force && now - lastProgressMs < 120.0)
            return;
        lastProgressMs = now;
        const auto obj = parser.currentObject();
        const int done = (int) out.size();
        if (obj.empty())
        {
            progress.progress (0.0f, done == 0 ? "Thinking about the first patch..." : "Thinking about patch " + juce::String (done + 1) + "...");
            return;
        }
        reportWrites (obj);
        juce::String name;
        const auto nameAt = obj.find ("\"name\":\"");
        if (nameAt != std::string::npos)
        {
            const auto start = nameAt + 8;
            const auto end = obj.find ('"', start);
            if (end != std::string::npos)
                name = titleCase (spaceOutCamelCase (juce::String::fromUTF8 (obj.data() + start, (int) (end - start))));
        }
        int keys = 0;
        for (size_t i = 0; (i = obj.find ("\":", i)) != std::string::npos; ++i) ++keys;
        const int params = juce::jmax (0, keys - 6);
        const float fraction = juce::jlimit (0.03f, 0.96f, 0.08f + (float) params / 20.0f);
        juce::String detail = "Writing patch " + juce::String (done + 1) + " of " + juce::String (req.count);
        if (name.isNotEmpty()) detail << ":  \"" << name << "\"";
        if (params > 0) detail << "  -  " << params << " settings so far";
        progress.progress (fraction, detail);
    };

    juce::String error, rawReply;
    const bool ok = backend->chat (systemPrompt (req.designWaves), userPrompt (req), grammar (req.count, req.designWaves),
                                   [&] (const juce::String& delta) { rawReply << delta; parser.feed (delta); reportProgress (false); },
                                   [&] (const juce::String& phaseText) { progress.progress (-1.0f, phaseText); },
                                   progress.shouldCancel, error);
    parser.finish();
    progress.progress (-1.0f, {});

    // Keep the last exchange on disk: invaluable when tuning the prompt.
    {
        auto dir = ModelManager::appDataDirectory();
        dir.createDirectory();
        dir.getChildFile ("last-ai-reply.txt").replaceWithText (rawReply + (error.isNotEmpty() ? "\n\n----- ERROR -----\n" + error : juce::String()));
    }

    if (progress.cancelled())
        return out;

    if (out.empty())
    {
        juce::Logger::writeToLog ("nothing usable came back: " + (ok ? juce::String ("empty reply") : error));
        progress.status ("That take didn't land - sketching instead");
        return fallback->generate (req, progress);
    }

    if ((int) out.size() > req.count)
        out.resize ((size_t) req.count);
    return out;
}

} // namespace stacks
