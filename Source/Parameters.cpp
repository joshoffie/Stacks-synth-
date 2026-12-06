#include "Parameters.h"
#include <cstring>

namespace stacks
{

const juce::StringArray& waveNames()
{
    static const juce::StringArray names { "Sine", "Triangle", "Saw", "Pulse", "Sync",
                                           "Organ", "Formant", "Glass", "Fold", "Grit",
                                           "User 1", "User 2", "User 3", "User 4", "Custom" };
    return names;
}

const juce::StringArray& filterTypeNames()
{
    static const juce::StringArray names { "LP12", "LP24", "HP12", "HP24", "BP12", "BP24", "Notch", "Comb", "Formant" };
    return names;
}

const juce::StringArray& filterRoutingNames()
{
    static const juce::StringArray names { "Off", "Series", "Parallel", "Split" };
    return names;
}

const juce::StringArray& sampleModeNames()
{
    static const juce::StringArray names { "Off", "Pitched", "Granular" };
    return names;
}

const juce::StringArray& filterModelNames()
{
    static const juce::StringArray names { "Clean", "Warm", "Diode", "Smooth" };
    return names;
}

const juce::StringArray& fxOrderNames()
{
    static const juce::StringArray names { "Standard", "Tape First", "Reverb Into Delay", "Distortion Last", "Space First", "Compressor First" };
    return names;
}

const juce::StringArray& arpChordNames()
{
    static const juce::StringArray names { "Off", "Minor", "Major", "Minor 7", "Major 7", "Sus4", "Power", "Octaves" };
    return names;
}

const juce::StringArray& lifeNames()
{
    static const juce::StringArray names { "Off", "1", "2", "3", "4", "5" };
    return names;
}

const juce::StringArray& onOffNames()
{
    static const juce::StringArray names { "Off", "On" };
    return names;
}

const juce::StringArray& distModeNames()
{
    static const juce::StringArray names { "Soft", "Hard", "Tube", "Fold", "Crush" };
    return names;
}

const juce::StringArray& warpNames()
{
    static const juce::StringArray names { "Off", "Sync", "Bend", "PWM", "Mirror", "Fold", "Quantize" };
    return names;
}

const juce::StringArray& arpModeNames()
{
    static const juce::StringArray names { "Off", "Up", "Down", "Up-Down", "Random", "As Played" };
    return names;
}

const juce::StringArray& arpRateNames()
{
    static const juce::StringArray names { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
    return names;
}

const juce::StringArray& macroNames()
{
    static const juce::StringArray names { "Brightness", "Movement", "Grit", "Space", "Width", "Length" };
    return names;
}

const juce::StringArray& lfoShapeNames()
{
    static const juce::StringArray names { "Sine", "Triangle", "Saw", "Ramp", "Square", "Random", "Custom" };
    return names;
}

const juce::StringArray& lfoSyncNames()
{
    static const juce::StringArray names { "Free", "1/16", "1/8T", "1/8", "1/8D", "1/4", "1/2", "1 bar", "2 bars" };
    return names;
}

float lfoSyncBeats (int sync)
{
    static const float beats[] = { 0.0f, 0.25f, 1.0f / 3.0f, 0.5f, 0.75f, 1.0f, 2.0f, 4.0f, 8.0f };
    return sync > 0 && sync < 9 ? beats[sync] : 0.0f;
}

const juce::StringArray& lfoModeNames()
{
    static const juce::StringArray names { "Free", "Note" };
    return names;
}

const juce::StringArray& modSourceNames()
{
    static const juce::StringArray names { "Off", "LFO 1", "LFO 2", "LFO 3", "LFO 4", "Filter Env", "Mod Env", "Velocity", "Key", "Mod Wheel", "Aftertouch", "Random",
                                           "Brightness", "Movement", "Grit", "Space", "Width", "Length", "Slide", "Seq" };
    return names;
}

namespace
{
    // Built once: the virtual targets, then one entry per modulatable parameter.
    struct TargetTable
    {
        juce::StringArray names;
        std::vector<int> paramForTarget;   // -1 for virtual targets
        std::vector<int> targetForParam;   // -1 when not modulatable

        TargetTable()
        {
            names.addArray ({ "Off", "Pitch", "Pitch B", "Amp", "Pan" });
            paramForTarget.assign ((size_t) kNumVirtualTargets, -1);
            targetForParam.assign ((size_t) kNumParams, -1);

            const auto& specs = paramSpecs();
            for (int i = 0; i < kNumParams; ++i)
            {
                const auto& sp = specs[(size_t) i];
                const juce::String id (sp.id);
                const bool modSlot = id.startsWith ("mod") && (id.endsWith ("_amount") || id.endsWith ("_source") || id.endsWith ("_dest"));
                const juce::String group (sp.group);
                // Macros and the arp are sources and a player, not targets. Life's speed is not one either, and must
                // not become one: a project keeps each connection's target as its NUMBER in this list, so a
                // target added anywhere but the end renumbers every target after it in every saved project.
                // (Life Speed was one for a few builds; setStateInformation puts those projects right.)
                if (sp.kind != ParamKind::Float || modSlot || id == "master_gain" || id == "life_speed" || group == "MACROS" || group == "ARP" || group == "SEQ")
                    continue;
                targetForParam[(size_t) i] = names.size();
                names.add (sp.name);
                paramForTarget.push_back (i);
            }
        }
    };

    const TargetTable& targets()
    {
        static const TargetTable table;
        return table;
    }
}

const juce::StringArray& modTargetNames()          { return targets().names; }
int modTargetParamIndex (int target)               { const auto& t = targets().paramForTarget; return target >= 0 && target < (int) t.size() ? t[(size_t) target] : -1; }
int modTargetForParam (int paramIndex)             { const auto& t = targets().targetForParam; return paramIndex >= 0 && paramIndex < (int) t.size() ? t[(size_t) paramIndex] : -1; }
bool isModulatableParam (int paramIndex)           { return modTargetForParam (paramIndex) > 0; }

const juce::NormalisableRange<float>& paramRange (int paramIndex)
{
    static const std::vector<juce::NormalisableRange<float>> ranges = []
    {
        std::vector<juce::NormalisableRange<float>> out;
        for (const auto& sp : paramSpecs())
        {
            juce::NormalisableRange<float> r (sp.min, sp.kind == ParamKind::Choice ? (float) (sp.choices().size() - 1) : sp.max);
            if (sp.skewCentre > 0.0f)
                r.setSkewForCentre (sp.skewCentre);
            out.push_back (r);
        }
        return out;
    }();
    return ranges[(size_t) juce::jlimit (0, kNumParams - 1, paramIndex)];
}

const juce::StringArray& chorusModeNames()
{
    static const juce::StringArray names { "Chorus", "Ensemble", "Flanger", "Dimension" };
    return names;
}

const juce::StringArray& delayModeNames()
{
    static const juce::StringArray names { "Stereo", "Ping-Pong", "Tape" };
    return names;
}

const juce::StringArray& delaySyncNames()
{
    static const juce::StringArray names { "Free", "1/16", "1/8T", "1/8", "1/8D", "1/4", "1/4D", "1/2" };
    return names;
}

const juce::StringArray& reverbTypeNames()
{
    static const juce::StringArray names { "Room", "Plate", "Hall", "Shimmer", "Lush" };
    return names;
}

bool isAdvancedParam (const char* id)
{
    static const juce::StringArray advanced { "chorus_voices", "chorus_feedback", "chorus_spread", "chorus_tone",
                                              "delay_tone", "delay_hpf", "delay_wow", "delay_width",
                                              "reverb_predelay", "reverb_lowcut", "reverb_highcut", "reverb_mod", "reverb_shimmer", "reverb_width",
                                              "dist_tone", "eq_low_freq", "eq_mid_freq", "eq_mid_q", "eq_high_freq", "comp_attack", "comp_release", "arp_swing", "bend_range", "filter2_drive",
                                              "smp_fine", "grain_pitch", "grain_spread", "char_env_var", "hyper_rate", "hyper_voices", "tape_hiss", "tape_tone" };
    return advanced.contains (id);
}

namespace
{
    // The slot and LFO parameters are laid out contiguously in the table, so
    // the k-th one is a fixed stride from the first.
    P offsetFrom (P first, int k, int stride) { return (P) ((int) first + k * stride); }
}

P modSourceParam (int slot) { return offsetFrom (P::mod1_source, juce::jlimit (0, kNumModSlots - 1, slot), 3); }
P modDestParam (int slot)   { return offsetFrom (P::mod1_dest,   juce::jlimit (0, kNumModSlots - 1, slot), 3); }
P modAmountParam (int slot) { return offsetFrom (P::mod1_amount, juce::jlimit (0, kNumModSlots - 1, slot), 3); }

P macroParam (int k)    { return offsetFrom (P::macro1, juce::jlimit (0, kNumMacros - 1, k), 1); }
P lfoShapeParam (int k) { return offsetFrom (P::lfo1_shape, juce::jlimit (0, kNumLfos - 1, k), 5); }
P lfoRateParam (int k)  { return offsetFrom (P::lfo1_rate,  juce::jlimit (0, kNumLfos - 1, k), 5); }
P lfoSyncParam (int k)  { return offsetFrom (P::lfo1_sync,  juce::jlimit (0, kNumLfos - 1, k), 5); }
P lfoPhaseParam (int k) { return offsetFrom (P::lfo1_phase, juce::jlimit (0, kNumLfos - 1, k), 5); }
P lfoModeParam (int k)  { return offsetFrom (P::lfo1_mode,  juce::jlimit (0, kNumLfos - 1, k), 5); }

const std::vector<ParamSpec>& paramSpecs()
{
    static const std::vector<ParamSpec> specs = {
#define STACKS_SPEC_ENTRY(id, name, group, kind, mn, mx, def, centre, unit, choices, hint) \
        ParamSpec { #id, name, group, ParamKind::kind, (float) (mn), (float) (mx), (float) (def), \
                    (float) (centre), unit, choices, hint },
        STACKS_PARAMS(STACKS_SPEC_ENTRY)
#undef STACKS_SPEC_ENTRY
    };
    return specs;
}

int paramIndexForId(const juce::String& id)
{
    const auto& specs = paramSpecs();
    for (int i = 0; i < (int) specs.size(); ++i)
        if (id == specs[(size_t) i].id)
            return i;
    return -1;
}

namespace
{
    // Compact readouts for the knobs and the host: "1.2k", "440", "12ms", "0.30s", "-6.0dB".
    juce::String formatValue (const ParamSpec& s, float v)
    {
        const juce::String unit (s.unit);
        if (unit == "Hz")
        {
            if (v >= 1000.0f) return juce::String (v / 1000.0f, v >= 10000.0f ? 1 : 2) + "k";
            if (v >= 100.0f)  return juce::String (juce::roundToInt (v));
            return juce::String (v, 1);
        }
        if (unit == "s")   return v < 1.0f ? juce::String (juce::roundToInt (v * 1000.0f)) + "ms" : juce::String (v, 2) + "s";
        if (unit == "ms")  return juce::String (juce::roundToInt (v)) + "ms";
        if (unit == "dB")  return juce::String (v, 1) + "dB";
        if (unit == "ct")  return juce::String (v, 1);
        return juce::String (v, 2);
    }

    // What someone types back, in any of the ways a value is shown: "1.2k" or "1.2 kHz" for 1200, "12ms"
    // or "0.3s" for a time whichever unit the parameter keeps it in, "-6dB", a bare number. A bare number
    // too large to be seconds for a parameter kept in seconds is taken as milliseconds ("250" for a decay).
    float parseValue (const ParamSpec& s, const juce::String& text)   { return parseParamText (s, text); }
}

// What someone types back, or a model writes as text, in any of the ways a value is shown: "1.2k" or
// "1.2 kHz" for 1200, "12ms" or "0.3s" for a time whichever unit the parameter keeps it in, "-6dB",
// "50%" for half of a 0..1 knob, a decimal comma ("0,5"), a bare number. A bare number too large to be
// seconds for a parameter kept in seconds is taken as milliseconds ("250" for a decay).
float parseParamText (const ParamSpec& s, const juce::String& text)
{
    auto t = text.trim().toLowerCase();
    if (t.containsChar (',') && ! t.containsChar ('.'))
        t = t.replaceCharacter (',', '.');   // one comma and no dot: the decimal point of half the world
    const juce::String unit (s.unit);
    float v = t.retainCharacters ("0123456789.-+").getFloatValue();
    const bool typedMs = t.endsWith ("ms");
    const bool typedSeconds = ! typedMs && (t.endsWith ("s") || t.endsWith ("sec"));
    if (t.endsWith ("khz") || (t.endsWith ("k") && unit == "Hz"))  v *= 1000.0f;
    else if (typedMs && unit == "s")                                v *= 0.001f;
    else if (typedSeconds && unit == "ms")                          v *= 1000.0f;
    else if (t.endsWith ("%") && s.min >= 0.0f && s.max <= 1.0f)    v *= 0.01f;
    else if (unit == "s" && ! typedSeconds && v > s.max)            v *= 0.001f;
    return v;
}

// Whether a text starts as a number does ("1200 Hz", "-6", ".5"); a word ("open") does not.
// Inside a section titled OSC A every knob is A's, inside DELAY every knob is the delay's: the
// caption drops the section's own word ("A Morph" -> "Morph", "Dist Drive" -> "Drive", "LFO1 Rate"
// -> "Rate", "F Attack" -> "Attack"), and spells out the few short forms that are left.
juce::String shortName (const ParamSpec& s)
{
    const juce::String name (s.name), group (s.group);
    const auto first = name.upToFirstOccurrenceOf (" ", false, false);
    const auto rest = name.fromFirstOccurrenceOf (" ", false, false).trim();
    if (rest.isEmpty() || group == "GRAIN" || group == "VOICE" || group == "MOD MATRIX")
        return name;   // the grain knobs sit in the SAMPLE section; "Uni Morph" alone would be ambiguous
    const auto f = first.toLowerCase();
    const auto g = group.toLowerCase();
    const bool ownWord = f == g.upToFirstOccurrenceOf (" ", false, false)
                      || (g.startsWith ("osc ") && f == g.getLastCharacters (1))
                      || (g.startsWith ("lfo ") && f == "lfo" + g.getLastCharacters (1))
                      || (g == "filter env" && f == "f") || (g == "distortion" && f == "dist") || (g == "compressor" && f == "comp");
    if (! ownWord)
        return name;
    if (rest == "FB")   return "Feedback";
    if (rest == "Sat")  return "Saturation";
    if (rest == "Damp") return "Damping";
    return rest;
}

bool readsAsNumber (const juce::String& text)
{
    const auto t = text.trim();
    if (t.isEmpty()) return false;
    const auto first = t[0];
    const bool sign = first == '-' || first == '+' || first == '.';
    return juce::CharacterFunctions::isDigit (first) || (sign && t.length() > 1 && (juce::CharacterFunctions::isDigit (t[1]) || t[1] == '.'));
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (const auto& s : paramSpecs())
    {
        const juce::ParameterID pid { s.id, std::strcmp (s.id, "life_speed") == 0 ? 2 : 1 };   // a parameter added later says so, so a host keeps the order of the ones it knew

        switch (s.kind)
        {
            case ParamKind::Float:
            {
                juce::NormalisableRange<float> range (s.min, s.max);
                if (s.skewCentre > 0.0f)
                    range.setSkewForCentre (s.skewCentre);

                layout.add (std::make_unique<juce::AudioParameterFloat> (
                    pid, s.name, range, s.def,
                    juce::AudioParameterFloatAttributes()
                        .withLabel (juce::String (s.unit) == "s" || juce::String (s.unit) == "ms" || juce::String (s.unit) == "dB" ? "" : s.unit)   // those three are written into the value itself ("80ms", "-6.0dB")
                        .withStringFromValueFunction ([&s] (float v, int) { return formatValue (s, v); })
                        .withValueFromStringFunction ([&s] (const juce::String& t) { return parseValue (s, t); })));
                break;
            }
            case ParamKind::Int:
                layout.add (std::make_unique<juce::AudioParameterInt> (
                    pid, s.name, (int) s.min, (int) s.max, (int) s.def,
                    juce::AudioParameterIntAttributes().withLabel (s.unit)));
                break;

            case ParamKind::Choice:
                jassert (s.choices != nullptr);
                layout.add (std::make_unique<juce::AudioParameterChoice> (
                    pid, s.name, s.choices(), (int) s.def));
                break;
        }
    }

    return layout;
}

} // namespace stacks
