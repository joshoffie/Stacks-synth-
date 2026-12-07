// Paints every screen of the Cuttlefish editor to PNG files, without a window.
//
//   StacksUiKit <output directory> [scale = 2] [preset.json]
//
// The screens show the given preset (or a factory pad) so knobs, displays and
// the stack carry real values. Hand the folder to a designer; see Design/UI handoff.md.
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "Product.h"
#include "PluginEditor.h"
#include <functional>
#include <sys/resource.h>

#include "Skin.h"
#include "HomeView.h"
#include "GardenView.h"
#include "Controls.h"
#include "StacksLookAndFeel.h"

namespace
{
    // Renders one piece of the current look into a PNG at `k` image px per logical px.
    struct Exporter
    {
        juce::File dir;
        float k = 2.0f;
        int written = 0;

        void save (const juce::String& name, float w, float h, const std::function<void (juce::Graphics&)>& paint)
        {
            juce::Image image (juce::Image::ARGB, (int) std::round (w * k), (int) std::round (h * k), true);
            {
                juce::Graphics g (image);
                g.addTransform (juce::AffineTransform::scale (k));
                paint (g);
            }
            const auto file = dir.getChildFile (name + ".png");
            file.deleteFile();
            juce::FileOutputStream out (file);
            if (out.openedOk() && juce::PNGImageFormat().writeImageToStream (image, out))
                ++written;
        }

        void run (stacks::StacksLookAndFeel& lnf)
        {
            using namespace stacks;
            dir.createDirectory();
            const auto widget = lnf.findColour (juce::TextButton::buttonColourId);
            const auto comboBg = lnf.findColour (juce::ComboBox::backgroundColourId);
            const auto arrow = lnf.findColour (juce::ComboBox::arrowColourId);

            // Knobs: 101 frames top to bottom, the body only (the coloured arc stays code-drawn).
            juce::Slider probe;
            const auto rot = probe.getRotaryParameters();
            auto strip = [&] (const juce::String& name, float side)
            {
                const int frames = 101;
                save (name, side, side * (float) frames, [&] (juce::Graphics& g)
                {
                    for (int i = 0; i < frames; ++i)
                    {
                        const float pos = (float) i / (float) (frames - 1);
                        const float angle = rot.startAngleRadians + pos * (rot.endAngleRadians - rot.startAngleRadians);
                        StacksLookAndFeel::drawKnobBody (g, { 0.0f, side * (float) i, side, side }, angle, true, colours::accent);
                    }
                });
            };
            strip ("knob", 48.0f);
            strip ("knob-master", 44.0f);

            // Buttons (nine-slice, 8 px margins) and tabs.
            auto button = [&] (const juce::String& name, bool on, bool hover, bool down)
            {
                save (name, 64.0f, 24.0f, [&] (juce::Graphics& g)
                {
                    StacksLookAndFeel::drawButtonFace (g, juce::Rectangle<float> (0.0f, 0.0f, 64.0f, 24.0f).reduced (0.5f), on ? colours::accentDim : widget, on, hover, down);
                });
            };
            button ("button", false, false, false);
            button ("button-hover", false, true, false);
            button ("button-down", false, false, true);
            button ("button-on", true, false, false);
            save ("button-bright", 64.0f, 24.0f, [&] (juce::Graphics& g)
            {
                StacksLookAndFeel::drawButtonFace (g, juce::Rectangle<float> (0.0f, 0.0f, 64.0f, 24.0f).reduced (0.5f), colours::accent, false, false, false);
            });
            save ("tab-on", 80.0f, 24.0f, [&] (juce::Graphics& g)
            {
                g.setColour (colours::accent);
                g.fillRoundedRectangle (juce::Rectangle<float> (0.0f, 22.0f, 80.0f, 2.0f).reduced (6.0f, 0.0f), 1.0f);
            });
            save ("tab-hover", 80.0f, 24.0f, [&] (juce::Graphics& g)
            {
                g.setColour (juce::Colours::white.withAlpha (0.035f));
                g.fillRoundedRectangle (juce::Rectangle<float> (0.0f, 0.0f, 80.0f, 24.0f).reduced (1.0f), 4.0f);
            });
            save ("toggle-off", 17.0f, 17.0f, [&] (juce::Graphics& g) { StacksLookAndFeel::drawToggleBox (g, { 2.0f, 2.0f, 13.0f, 13.0f }, false, false, colours::accent); });
            save ("toggle-on",  17.0f, 17.0f, [&] (juce::Graphics& g) { StacksLookAndFeel::drawToggleBox (g, { 2.0f, 2.0f, 13.0f, 13.0f }, true,  false, colours::accent); });
            save ("combo", 80.0f, 22.0f, [&] (juce::Graphics& g) { StacksLookAndFeel::drawComboFace (g, { 0.0f, 0.0f, 80.0f, 22.0f }, comboBg, true, arrow); });

            // Slider: track, fill, thumb.
            save ("slider-track", 80.0f, 11.0f, [&] (juce::Graphics& g) { g.setColour (juce::Colour (0xff2a2f36)); g.fillRoundedRectangle (0.0f, 4.0f, 80.0f, 3.0f, 1.5f); });
            save ("slider-fill",  80.0f, 11.0f, [&] (juce::Graphics& g) { g.setColour (colours::accent); g.fillRoundedRectangle (0.0f, 4.0f, 80.0f, 3.0f, 1.5f); });
            save ("slider-thumb", 12.0f, 12.0f, [&] (juce::Graphics& g)
            {
                g.setColour (juce::Colours::black.withAlpha (0.4f)); g.fillEllipse (1.0f, 2.0f, 10.0f, 10.0f);
                g.setColour (colours::text); g.fillEllipse (1.0f, 1.0f, 10.0f, 10.0f);
            });

            // Surfaces.
            save ("card",  64.0f, 64.0f, [&] (juce::Graphics& g) { StacksLookAndFeel::drawCard (g, { 0.0f, 0.0f, 64.0f, 64.0f }); });
            save ("inset", 64.0f, 64.0f, [&] (juce::Graphics& g) { StacksLookAndFeel::drawInset (g, { 0.0f, 0.0f, 64.0f, 64.0f }); });
            save ("texteditor", 80.0f, 24.0f, [&] (juce::Graphics& g)
            {
                g.setColour (colours::background); g.fillRoundedRectangle (0.5f, 0.5f, 79.0f, 23.0f, 5.0f);
                g.setColour (colours::outline);    g.drawRoundedRectangle (0.5f, 0.5f, 79.0f, 23.0f, 5.0f, 1.0f);
            });
            save ("popup", 80.0f, 80.0f, [&] (juce::Graphics& g)
            {
                g.setColour (colours::panel);   g.fillRoundedRectangle (0.0f, 0.0f, 80.0f, 80.0f, 6.0f);
                g.setColour (colours::outline); g.drawRoundedRectangle (0.5f, 0.5f, 79.0f, 79.0f, 6.0f, 1.0f);
            });
            save ("scrollbar-thumb", 8.0f, 40.0f, [&] (juce::Graphics& g) { g.setColour (juce::Colour (0xff3a4048)); g.fillRoundedRectangle (0.0f, 0.0f, 8.0f, 40.0f, 4.0f); });
            save ("background", 1500.0f, 860.0f, [&] (juce::Graphics& g) { g.fillAll (colours::background); });
            save ("header", 1500.0f, 44.0f, [&] (juce::Graphics& g)
            {
                g.fillAll (colours::background);
                g.setColour (juce::Colours::white.withAlpha (0.06f)); g.fillRect (0.0f, 43.0f, 1500.0f, 1.0f);
            });
            save ("lab", 392.0f, 400.0f, [&] (juce::Graphics& g)
            {
                g.setColour (colours::panel); g.fillRoundedRectangle (0.0f, 0.0f, 392.0f, 400.0f, 7.0f);
                g.setColour (juce::Colours::white.withAlpha (0.04f)); g.drawRoundedRectangle (0.5f, 0.5f, 391.0f, 399.0f, 7.0f, 1.0f);
            });

            // Home tiles, one per kind, normal and hover.
            struct Kind { const char* name; juce::uint32 colour; };
            const Kind kinds[] = { { "pad", 0xff7fa7d8 }, { "keys", 0xffe0c070 }, { "bass", 0xffe8775a }, { "lead", 0xfff2a541 },
                                   { "pluck", 0xff5ec8c0 }, { "bell", 0xffd08ab8 }, { "texture", 0xff9ad17b } };
            for (const auto& kind : kinds)
                for (bool hover : { false, true })
                    save (juce::String ("tile-") + kind.name + (hover ? "-hover" : ""), 334.0f, 222.0f, [&] (juce::Graphics& g)
                    {
                        HomeView::paintTileFace (g, juce::Rectangle<float> (0.0f, 0.0f, 334.0f, 222.0f).reduced (2.0f), juce::Colour (kind.colour), hover);
                    });

            // Blocks and the slab, painted white: the app tints them with each sound's colour.
            auto block = [&] (const juce::String& name, float w, float h, float depth, bool lit)
            {
                save (name, w, h, [&] (juce::Graphics& g)
                {
                    GardenView::Style style;
                    style.colour = juce::Colours::white;
                    style.depth = depth;
                    GardenView::paintBlock (g, { 0.0f, depth, w - depth, h - depth }, style, {}, lit, false, 0);
                });
            };
            block ("block", 120.0f, 60.0f, 10.0f, false);
            block ("block-selected", 120.0f, 60.0f, 10.0f, true);
            block ("slab", 220.0f, 34.0f, 8.0f, false);

            // The link between two effect cards, in white (tinted with the row colour).
            auto link = [&] (const juce::String& name, bool on)
            {
                save (name, 22.0f, 14.0f, [&] (juce::Graphics& g)
                {
                    const float y = 7.0f, x0 = 1.0f, x1 = 21.0f;
                    g.setColour (juce::Colours::white.withAlpha (on ? 0.9f : 0.6f));
                    if (on) g.drawLine (x0, y, x1 - 5.0f, y, 1.6f);
                    else
                    {
                        const float dashes[] = { 3.0f, 3.0f };
                        juce::Path dash; dash.startNewSubPath (x0, y); dash.lineTo (x1 - 5.0f, y);
                        juce::Path dashed; juce::PathStrokeType (1.4f).createDashedStroke (dashed, dash, dashes, 2);
                        g.fillPath (dashed);
                    }
                    juce::Path arrow; arrow.addTriangle (x1 - 6.0f, y - 4.5f, x1 - 6.0f, y + 4.5f, x1 + 1.0f, y); g.fillPath (arrow);
                    const float cx = 9.0f;
                    g.setColour (colours::background); g.fillEllipse (cx - 5.0f, y - 5.0f, 10.0f, 10.0f);
                    g.setColour (juce::Colours::white.withAlpha (on ? 1.0f : 0.6f)); g.drawEllipse (cx - 5.0f, y - 5.0f, 10.0f, 10.0f, 1.2f);
                    if (on) g.fillEllipse (cx - 2.5f, y - 2.5f, 5.0f, 5.0f);
                });
            };
            link ("link-on", true);
            link ("link-off", false);

            // Keyboard keys.
            for (auto state : { "", "-hover", "-down" })
            {
                const bool down = juce::String (state) == "-down", over = juce::String (state) == "-hover";
                save (juce::String ("key-white") + state, 28.0f, 58.0f, [&] (juce::Graphics& g) { StacksKeyboard::paintWhiteKey (g, { 0.0f, 0.0f, 28.0f, 58.0f }, down, over); });
                save (juce::String ("key-black") + state, 18.0f, 36.0f, [&] (juce::Graphics& g) { StacksKeyboard::paintBlackKey (g, { 0.0f, 0.0f, 18.0f, 36.0f }, down, over); });
            }

            dir.getChildFile ("skin.json").replaceWithText (R"({
  "scale": 2,
  "knobArc": true,
  "slices": {
    "card": [10, 10, 10, 10], "inset": [8, 8, 8, 8], "lab": [12, 12, 12, 12], "popup": [10, 10, 10, 10],
    "button": [8, 8, 8, 8], "button-hover": [8, 8, 8, 8], "button-down": [8, 8, 8, 8], "button-on": [8, 8, 8, 8], "button-bright": [8, 8, 8, 8],
    "tab-on": [8, 8, 8, 8], "tab-hover": [8, 8, 8, 8], "combo": [8, 8, 20, 8], "texteditor": [8, 8, 8, 8],
    "slider-track": [6, 0, 6, 0], "slider-fill": [6, 0, 6, 0], "scrollbar-thumb": [4, 4, 4, 4]
  }
})");
        }
    };
}


namespace
{
    // What a new user does on first launch, without a window: pick Pad, wait
    // for the five sounds, play one, save it, load it back. Fails loudly.
    int smokeTest()
    {
        using namespace stacks;
        int failures = 0;
        auto check = [&] (bool ok, const juce::String& what)
        {
            std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
            if (! ok) ++failures;
        };
        auto visibleWordsOk = [] (const juce::String& text)
        {
            for (auto* bad : { "AI ", " AI", "Qwen", "qwen", "llama", "Llama", "Ollama", "model", "Model", "GGUF", "gguf" })
                if (text.contains (bad)) return false;
            return true;
        };

        std::printf ("Cuttlefish smoke test\n");
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto processor = std::make_unique<StacksAudioProcessor>();
        processor->prepareToPlay (48000.0, 512);
        const auto library = StacksAudioProcessor::libraryRoot();
        int presets = 0;
        for (const auto& f : library.getChildFile ("Factory").findChildFiles (juce::File::findFiles, true, "*.json")) { (void) f; ++presets; }
        // The presets are copied from the app bundle; this bare tool has none, so the check only applies inside one.
        const bool bundled = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory().getParentDirectory()
                                 .getChildFile ("Resources").getChildFile ("Factory").isDirectory();
        if (bundled) check (presets >= 100, "factory presets installed: " + juce::String (presets) + " in " + library.getFullPathName());
        else         std::printf ("  skip  factory presets (no app bundle around this tool)\n");

        processor->requestFromKind ("Pad");
        juce::StringArray statuses;
        int liveWritesSeen = 0;
        double firstAt = -1.0;
        const double deadline = juce::Time::getMillisecondCounterHiRes() + 15.0 * 60.0 * 1000.0;
        bool started = false;
        while (juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
            const auto& lab = processor->lab();
            started = started || lab.generating || processor->isDownloading();
            for (const auto& text : { lab.status, lab.progressDetail })
                if (text.isNotEmpty() && ! statuses.contains (text)) statuses.add (text);
            for (const auto& w : lab.liveWrites)
                if (! statuses.contains ("write: " + w)) { statuses.add ("write: " + w); ++liveWritesSeen; }
            if (firstAt < 0.0 && ! lab.candidates.empty()) firstAt = juce::Time::getMillisecondCounterHiRes();
            if (started && ! lab.generating && ! processor->isDownloading()) break;
        }
        const auto& lab = processor->lab();
        const auto secs = [&] (double at) { return juce::String ((at - t0) / 1000.0, 1) + " s"; };
        check (started, "a Pad batch started");
        check (! processor->isDownloading(), "no download needed (engine data found)");
        check ((int) lab.candidates.size() == StacksAudioProcessor::kAiPatchesPerBatch,
               "sounds grown: " + juce::String ((int) lab.candidates.size()) + (firstAt > 0 ? ", first after " + secs (firstAt) : juce::String()) + ", all after " + secs (juce::Time::getMillisecondCounterHiRes()));
        int grown = 0;
        for (const auto& c : lab.candidates) if (c.isGrown()) ++grown;
        check (grown == (int) lab.candidates.size() && grown > 0, juce::String (grown) + " designed by the engine, not the fallback");
        bool wordsOk = true;
        for (const auto& t : statuses)
        {
            const bool ok = visibleWordsOk (t);
            wordsOk = wordsOk && ok;
            if (! ok) std::printf ("        shown: %s\n", t.toRawUTF8());
        }
        std::printf ("        %d distinct status lines; first \"%s\", last \"%s\"\n", statuses.size(),
                     statuses.isEmpty() ? "" : statuses[0].toRawUTF8(), statuses.isEmpty() ? "" : statuses[statuses.size() - 1].toRawUTF8());
        for (const auto& c : lab.candidates) wordsOk = wordsOk && visibleWordsOk (c.name) && visibleWordsOk (c.description);
        check (wordsOk, "nothing shown names the engine");
        check (liveWritesSeen >= 20, "settings shown while writing: " + juce::String (liveWritesSeen) + (liveWritesSeen > 0 ? ", e.g. " + statuses[statuses.indexOf (statuses[0].startsWith ("write: ") ? statuses[0] : juce::String())] : juce::String()));

        if (! lab.candidates.empty())
        {
            processor->audition (0);
            juce::AudioBuffer<float> buffer (2, 512);
            double sum = 0.0; long count = 0; bool finite = true;
            for (int block = 0; block < 190; ++block)   // two seconds: note on, held, released
            {
                juce::MidiBuffer midi;
                if (block == 4)   midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
                if (block == 150) midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
                buffer.clear();
                processor->processBlock (buffer, midi);
                if (block >= 10 && block < 150)
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < 512; ++i)
                        {
                            const float v = buffer.getSample (ch, i);
                            finite = finite && std::isfinite (v);
                            sum += (double) v * v; ++count;
                        }
            }
            const double rms = count > 0 ? std::sqrt (sum / (double) count) : 0.0;
            check (finite, "audio is finite");
            check (rms > 0.003 && rms < 1.0, "\"" + lab.candidates[0].name + "\" makes sound (rms " + juce::String (rms, 4) + ")");

            const auto mine = library.getChildFile ("My Sounds");
            mine.createDirectory();
            const auto saved = processor->savePreset ("Smoke Test", mine, true);
            check (saved.existsAsFile(), "saved to " + saved.getFullPathName());
            check (saved.existsAsFile() && processor->loadLibraryPatch (saved), "loaded back");
            check (saved.loadFileAsString().contains ("\"tree\"") && processor->lab().candidates.size() == 5, "its tree came back with it (" + juce::String ((int) processor->lab().candidates.size()) + " in the last run)");
            saved.deleteFile();
        }
        processor.reset();
        std::printf ("%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL", failures, failures == 1 ? "" : "s");
        return failures == 0 ? 0 : 1;
    }
}

namespace
{
    // Proves that a rating is part of this player's Cuttlefish the moment it is made:
    // every press moves the profile at once, a pattern switches on with the press
    // that completes it, the next generation request carries it, a second open
    // copy sees it without a restart, and forgetting empties both. Runs only in a
    // throwaway home (CFFIXED_USER_HOME), never against a real library.
    int tasteCheck()
    {
        using namespace stacks;
        if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
        {
            std::printf ("set CFFIXED_USER_HOME to an empty folder first: this test writes ratings\n");
            return 2;
        }
        int failures = 0;
        auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
        std::printf ("Taste check in %s\n", StacksAudioProcessor::ratingsFolder().getFullPathName().toRawUTF8());
        auto a = std::make_unique<StacksAudioProcessor>();
        auto b = std::make_unique<StacksAudioProcessor>();   // a second open copy, as a second track or the standalone would be
        check (a->tasteProfile().rated == 0 && b->tasteProfile().isEmpty(), "a fresh home starts with no ratings");
        const float hp24 = (float) filterTypeNames().indexOf ("HP24"), lp12 = (float) filterTypeNames().indexOf ("LP12");
        auto pad = [] (float filterType, int i) { Patch p; p.name = "Check " + juce::String (i); p.category = "Pad"; p.set (P::filter_type, filterType); p.set (P::filter_cutoff, 400.0f + 137.0f * (float) i); return p; };
        auto avoidsHp = [] (const TasteProfile& t) { for (const auto& av : t.avoids) if (av.feature == "filter: HP24" && av.kind == "pad") return true; return false; };

        bool everyPressCounted = true, tooEarly = false;
        for (int i = 0; i < 6; ++i)
        {
            a->applyPatch (pad (hp24, i));
            a->rateCurrent (1);
            everyPressCounted = everyPressCounted && a->tasteProfile().rated == i + 1;
            tooEarly = tooEarly || avoidsHp (a->tasteProfile());
        }
        check (everyPressCounted, "each of six presses is in the profile the moment it is made (rated 1..6)");
        check (! tooEarly, "six trash pads alone change nothing: no good pads to compare with yet");
        int switchedOnAt = -1;
        for (int i = 0; i < 6; ++i)
        {
            a->applyPatch (pad (lp12, 10 + i));
            a->rateCurrent (4);
            everyPressCounted = everyPressCounted && a->tasteProfile().rated == 7 + i;
            if (switchedOnAt < 0 && avoidsHp (a->tasteProfile())) switchedOnAt = i + 1;
        }
        check (everyPressCounted && a->tasteProfile().rated == 12, "twelve presses, twelve ratings");
        check (switchedOnAt == 5, "the avoid switches on with the fifth good pad, on that press (it switched on at press " + juce::String (switchedOnAt) + ")");
        const auto& next = a->tasteForNextBatch();
        Patch offender = pad (hp24, 99);
        check (avoidsHp (next) && next.avoidedTraitsIn (offender).contains ("filter: HP24"), "the next generation request carries it: a pad through HP24 is marked for steering");
        Patch steered = offender;
        check (steerAwayFromAvoided (steered, next, 7) == 0 && filterTypeNames()[(int) steered.get (P::filter_type)].startsWith ("LP"), "and comes out with a low-pass");
        check (b->tasteProfile().rated == 0, "the second copy has not looked yet");
        check (b->tasteForNextBatch().rated == 12 && avoidsHp (b->tasteForNextBatch()), "the second copy's next batch sees all twelve without a restart");
        a->forgetRatings();
        check (a->tasteProfile().isEmpty() && a->tasteProfile().rated == 0, "Start over empties the profile at once");
        check (b->tasteForNextBatch().isEmpty(), "and the second copy's next batch is back to day one too");
        check (StacksAudioProcessor::ratingsFolder().findChildFiles (juce::File::findDirectories, false, "Forgotten*").size() == 1, "the forgotten ratings were kept in a Forgotten folder");
        a->applyPatch (pad (lp12, 50)); a->rateCurrent (5);
        check (a->tasteProfile().rated == 1, "rating after a reset starts a new count");
        std::printf ("%s\n", failures == 0 ? "TASTE CHECK PASSED" : "TASTE CHECK FAILED");
        return failures == 0 ? 0 : 1;
    }

    // Life in the real plug-in, without a window: new shapes arrive on the tables
    // while notes play, Freeze holds exactly the wave that is sounding, and that
    // wave comes back from a saved project and from a saved patch, in another
    // copy, sample for sample. Runs in a throwaway home (CFFIXED_USER_HOME).
    int freezeCheck()
    {
        using namespace stacks;
        if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
        {
            std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
            return 2;
        }
        int failures = 0;
        auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
        std::printf ("Freeze check\n");
        const int sawIndex = waveNames().indexOf ("Saw");
        auto setParam = [] (StacksAudioProcessor& p, const char* id, float value) { if (auto* param = p.apvts.getParameter (id)) param->setValueNotifyingHost (param->convertTo0to1 (value)); };
        auto make = [&]
        {
            auto p = std::make_unique<StacksAudioProcessor>();
            p->prepareToPlay (48000.0, 512);
            return p;
        };
        juce::AudioBuffer<float> buffer (2, 512);
        // `blocks` of audio with a note every quarter second; the pauses give the maker's thread the time it has in real life
        auto run = [&] (StacksAudioProcessor& p, int blocks)
        {
            for (int b = 0; b < blocks; ++b)
            {
                juce::MidiBuffer midi;
                if (b % 24 == 0)  midi.addEvent (juce::MidiMessage::noteOn (1, 48 + (b / 24) % 12, 0.8f), 0);
                if (b % 24 == 20) midi.addEvent (juce::MidiMessage::noteOff (1, 48 + (b / 24) % 12), 0);
                buffer.clear();
                p.processBlock (buffer, midi);
                if (b % 4 == 0) juce::Thread::sleep (1);
            }
        };
        // the wave oscillator A's display would draw: 256 points of the table at morph 0.5, as Life has it now
        auto wave = [&] (const StacksAudioProcessor& p)
        {
            const auto view = p.lifeShown (0);
            std::vector<float> w;
            for (int i = 0; i < 256; ++i) w.push_back (view.read (p.builtInWavetables().ref (sawIndex), 0.0f, 0.5f, (float) i / 256.0f));
            return w;
        };
        auto apart = [] (const std::vector<float>& x, const std::vector<float>& y) { float d = 0.0f; for (size_t i = 0; i < x.size() && i < y.size(); ++i) d = juce::jmax (d, std::abs (x[i] - y[i])); return d; };

        // the same with nobody playing: what a project does between loading and its first note
        auto idle = [&] (StacksAudioProcessor& p, int blocks)
        {
            for (int b = 0; b < blocks; ++b)
            {
                juce::MidiBuffer midi;
                buffer.clear();
                p.processBlock (buffer, midi);
                juce::Thread::sleep (1);
            }
        };
        // where Life has every knob it moves, as the knobs show it
        auto knobs = [] (const StacksAudioProcessor& p)
        {
            std::vector<float> v;
            for (int i = 0; i < kNumParams; ++i)
                if (Life::isTarget (i)) { const auto& r = paramRange (i); v.push_back (r.convertTo0to1 (juce::jlimit (r.start, r.end, p.liveValue (i)))); }
            return v;
        };

        auto a = make();
        setParam (*a, "oscA_wave", (float) sawIndex);
        setParam (*a, "life", 5.0f);
        run (*a, 20);
        juce::Thread::sleep (250);   // the maker looks up within a fifth of a second of Life coming on; this check runs faster than the clock
        run (*a, 300);
        const auto early = wave (*a);
        const uint32_t earlyKey = a->lifeShown (0).idea[0];
        run (*a, 2200);   // about 25 seconds of playing
        const auto shown = a->lifeShown (0);
        check (a->lifeShapeAmount() > 0.99f, "Life 5 reshapes the tables all the way");
        check (shown.idea[0] != LifeShapes::kNone && shown.idea[1] == shown.idea[0] + 1u && shown.made[0] != nullptr && shown.made[1] != nullptr,
               "after 25 seconds of playing, oscillator A sits between two neighbouring keyframes of its drift, made while it played (" + juce::String ((juce::int64) shown.idea[0]) + " and " + juce::String ((juce::int64) shown.idea[1]) + ")");
        check (earlyKey != LifeShapes::kNone && shown.idea[0] - earlyKey > 60u && apart (wave (*a), early) > 0.05f,
               "and the wave is not the one it was (" + juce::String ((juce::int64) (shown.idea[0] - earlyKey)) + " keyframes on)");

        const auto justBefore = wave (*a);
        a->setLifeFrozen (true);
        run (*a, 6);
        const auto frozen = wave (*a);
        const float frozenAt = a->lifeShapePosition (0);
        const uint32_t frozenKey = a->lifeShown (0).idea[0];
        const auto knobsHeld = knobs (*a);
        check (a->lifeFrozen(), "Freeze is on");
        check (apart (frozen, justBefore) < 0.03f, "freezing does not jump: the held wave is the one that was sounding (apart by " + juce::String (apart (frozen, justBefore), 4) + ")");
        run (*a, 1500);   // sixteen more seconds of playing
        check (std::abs (a->lifeShapePosition (0) - frozenAt) < 1.0e-6f && apart (wave (*a), frozen) < 1.0e-6f, "sixteen seconds of playing later the wave has not moved at all");
        check (apart (knobs (*a), knobsHeld) < 1.0e-5f, "and neither has any knob Life moves: the cutoff, the envelope, the mixes all stay where they were caught (furthest " + juce::String (apart (knobs (*a), knobsHeld), 6) + " of a knob's travel)");

        juce::MemoryBlock saved;
        a->getStateInformation (saved);
        auto b = make();
        b->setStateInformation (saved.getData(), (int) saved.getSize());
        const auto loadedAt = juce::Time::getMillisecondCounterHiRes();
        double arrivedMs = -1.0;
        for (int i = 0; i < 400 && arrivedMs < 0.0; ++i)
        {
            idle (*b, 1);
            if (apart (wave (*b), frozen) < 1.0e-5f) arrivedMs = juce::Time::getMillisecondCounterHiRes() - loadedAt;
        }
        check (arrivedMs >= 0.0 && arrivedMs < 100.0, "a saved project has its frozen wave ready " + juce::String ((int) std::lround (arrivedMs)) + " ms after it loads, before a note is played");
        run (*b, 300);
        check (b->lifeFrozen(), "a saved project comes back frozen");
        check (apart (wave (*b), frozen) < 1.0e-5f, "with the same wave, in another copy (apart by " + juce::String (apart (wave (*b), frozen), 7) + ")");
        check (apart (knobs (*b), knobsHeld) < 1.0e-4f, "and the same knobs (furthest " + juce::String (apart (knobs (*b), knobsHeld), 6) + " of a knob's travel)");
        setParam (*b, "life", 0.0f);
        run (*b, 60);
        check (b->lifeShapeAmount() == 0.0f, "Life off: the table exactly");
        setParam (*b, "life", 5.0f);
        run (*b, 300);
        check (apart (wave (*b), frozen) < 1.0e-5f, "Life back on: the frozen wave again");

        const auto patch = a->currentPatch();
        const auto json = patch.toJson();
        check (json.contains ("\"lifeHold\""), "a saved patch carries the hold");
        {
            // A hold from before Life left the delay and the reverb alone carries nineteen knobs, those two among them.
            Patch older;
            older.set (P::life, 5.0f);
            older.set (P::oscA_wave, (float) sawIndex);
            older.set (P::reverb_mix, 0.2f); older.set (P::delay_mix, 0.1f);
            older.lifeHold = R"({"shapes":[[40,41,0.5,8],[40,41,0.5,8],[40,41,0.5,8]],"knobs":[0,0,0,0,0,0,0,0,0,0,0,0,0,0.3,0.4,0.03,0,0,0.1]})";
            auto d = make();
            d->applyPatch (older);
            run (*d, 300);
            auto at = [&] (P param) { const auto& r = paramRange ((int) param); return r.convertTo0to1 (juce::jlimit (r.start, r.end, d->liveValue ((int) param))); };
            auto own = [&] (P param) { const auto& r = paramRange ((int) param); return r.convertTo0to1 (older.get (param)); };
            check (d->lifeFrozen() && std::abs (d->liveValue ((int) P::reverb_mix) - 0.2f) < 1.0e-6f && std::abs (d->liveValue ((int) P::delay_mix) - 0.1f) < 1.0e-6f,
                   "an older hold loads with the sound's own delay and reverb, whatever it held them at");
            check (std::abs (at (P::dist_drive) - own (P::dist_drive) - 0.03f) < 1.0e-4f && std::abs (at (P::aenv_release) - own (P::aenv_release) - 0.1f) < 1.0e-4f,
                   "and every other knob where it held it (drive, release)");
        }
        auto c = make();
        if (auto loaded = Patch::fromJson (json)) c->applyPatch (*loaded);
        run (*c, 300);
        check (c->lifeFrozen() && apart (wave (*c), frozen) < 1.0e-5f, "and loads with the same wave (apart by " + juce::String (apart (wave (*c), frozen), 7) + ")");
        Patch other;
        other.set (P::life, 5.0f);
        other.set (P::oscA_wave, (float) sawIndex);
        c->applyPatch (other);
        run (*c, 400);
        check (! c->lifeFrozen() && c->lifeShown (0).idea[0] != frozenKey, "a sound without a hold lets the tables move again");

        a->setLifeFrozen (false);
        run (*a, 1);
        const auto released = wave (*a);
        check (! a->lifeFrozen() && apart (released, frozen) < 0.02f, "let go, the wave carries on from where it was held (one block later, apart by " + juce::String (apart (released, frozen), 4) + ")");
        run (*a, 1500);
        check (a->lifeShown (0).idea[0] - frozenKey > 20u && apart (wave (*a), frozen) > 0.05f, "and drifts on from there (" + juce::String ((juce::int64) (a->lifeShown (0).idea[0] - frozenKey)) + " keyframes on)");

        // A dark pad behind a low-pass (a soft saw at 1200 Hz), Life at 5 for three minutes of chords, the
        // whole journey from its own wave to nothing like it: it is never quieter or louder than with Life
        // off by more than 5 dB in any held second, and the cutoff opens (by up to two octaves) far more
        // than it ever closes (half an octave at most): nothing fades and nothing sweeps shut.
        {
            Patch pad;
            pad.set (P::oscA_wave, (float) sawIndex); pad.set (P::oscA_morph, 0.3f); pad.set (P::oscA_level, 0.8f);
            pad.set (P::oscB_level, 0.0f); pad.set (P::sub_level, 0.0f); pad.set (P::noise_level, 0.0f);
            pad.set (P::filter_type, (float) juce::jmax (0, filterTypeNames().indexOf ("LP24"))); pad.set (P::filter_cutoff, 1200.0f); pad.set (P::filter_res, 0.1f); pad.set (P::filter_env, 0.0f); pad.set (P::filter_keytrack, 0.3f);
            pad.set (P::aenv_attack, 0.5f); pad.set (P::aenv_decay, 1.5f); pad.set (P::aenv_sustain, 0.8f); pad.set (P::aenv_release, 0.3f);
            pad.set (P::unison_voices, 1.0f); pad.set (P::reverb_mix, 0.15f); pad.set (P::master_gain, -6.0f);
            auto levels = [&] (int lifeLevel, juce::int64 seed, float& lowestCutoff, float& highestCutoff)
            {
                auto p = make();
                p->setNonRealtime (true);   // every keyframe made in step with the audio
                p->seedLife (seed);         // the same journeys every run
                p->applyPatch (pad);
                setParam (*p, "life", (float) lifeLevel);
                std::vector<float> seconds;
                lowestCutoff = 1.0e9f; highestCutoff = 0.0f;
                const int perSecond = 94, bar = 4 * perSecond;
                double sq = 0.0;
                for (int b = 0; b < 180 * perSecond; ++b)
                {
                    juce::MidiBuffer midi;
                    if (b % bar == 0) for (int n : { 48, 55, 64 }) midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
                    if (b % bar == bar - perSecond / 2) for (int n : { 48, 55, 64 }) midi.addEvent (juce::MidiMessage::noteOff (1, n), 0);
                    buffer.clear();
                    p->processBlock (buffer, midi);
                    for (int i = 0; i < 512; ++i) sq += (double) buffer.getSample (0, i) * buffer.getSample (0, i);
                    if (b % perSecond == perSecond - 1)
                    {
                        const int second = (b / perSecond) % 4;
                        if (second == 1 || second == 2) seconds.push_back ((float) (10.0 * std::log10 (sq / (512.0 * perSecond) + 1.0e-12)));
                        sq = 0.0;
                    }
                    lowestCutoff = juce::jmin (lowestCutoff, p->liveValue ((int) P::filter_cutoff)); highestCutoff = juce::jmax (highestCutoff, p->liveValue ((int) P::filter_cutoff));
                }
                return seconds;
            };
            float lo0 = 0.0f, hi0 = 0.0f;
            const auto off = levels (0, 1, lo0, hi0);
            float quietest = 0.0f, loudest = 0.0f, lowest = 1.0e9f, highest = 0.0f;
            juce::String each;
            for (juce::int64 seed = 1; seed <= 5; ++seed)   // five different journeys
            {
                float lo = 0.0f, hi = 0.0f, q = 0.0f, l = 0.0f;
                const auto on = levels (5, seed, lo, hi);
                for (size_t i = 0; i < on.size() && i < off.size(); ++i) { q = juce::jmin (q, on[i] - off[i]); l = juce::jmax (l, on[i] - off[i]); }
                quietest = juce::jmin (quietest, q); loudest = juce::jmax (loudest, l); lowest = juce::jmin (lowest, lo); highest = juce::jmax (highest, hi);
                each << (each.isEmpty() ? "" : ", ") << juce::String (q, 1) << " to +" << juce::String (l, 1);
            }
            check (quietest > -5.0f && loudest < 4.0f, "a dark pad behind its filter, Life at 5 for three minutes, five journeys: every held second within " + juce::String (quietest, 1) + " and +" + juce::String (loudest, 1) + " dB of the same playing with Life off (" + each + ")");
            check (std::log2 (highest / 1200.0f) < 2.0f && std::log2 (1200.0f / lowest) < 0.55f && highest / lowest > 1.5f, "and its cutoff travels between " + juce::String ((int) lowest) + " and " + juce::String ((int) highest) + " Hz (the sound has it at 1200): open more than shut");
        }
        std::printf ("%s\n", failures == 0 ? "FREEZE CHECK PASSED" : "FREEZE CHECK FAILED");
        return failures == 0 ? 0 : 1;
    }
}

// Life as a listener would meet it: a patch played through the real processor for a while at one Life
// level, and second by second how loud and how bright it is against the same playing with Life off,
// with where Life has the filter and the envelope. Reads the patch file only; saves nothing.
//   StacksUiKit --life-probe <patch.json> [level 5] [seconds 120] [freeze after N seconds, 0 = never]
static int lifeProbe (const juce::File& file, int level, int seconds, int freezeAt)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    const auto patch = Patch::fromJson (file.loadFileAsString());
    if (! patch) { std::printf ("not a patch: %s\n", file.getFullPathName().toRawUTF8()); return 2; }
    const double sr = 48000.0;
    const int block = 512, blocksPerSecond = (int) (sr / block);
    struct Second { float db, centroid, cutoff, attack, low; juce::int64 key; std::array<float, 10> band; float res, chorus, delay, reverb, drive, sat, morph; };   // band: half octaves from 90 Hz, dB
    auto play = [&] (int lifeLevel, bool mayFreeze)
    {
        auto p = std::make_unique<StacksAudioProcessor>();
        p->setNonRealtime (true);   // the next keyframe is made in step with the audio, as the maker's thread manages at real speed
        p->prepareToPlay (sr, block);
        if (const auto seed = juce::SystemStats::getEnvironmentVariable ("STACKS_LIFE_SEED", {}); seed.isNotEmpty()) p->seedLife (seed.getLargeIntValue());   // the same journey again
        p->applyPatch (*patch);
        if (auto* param = p->apvts.getParameter ("life")) param->setValueNotifyingHost (param->convertTo0to1 ((float) lifeLevel));
        juce::AudioBuffer<float> buffer (2, block);
        juce::dsp::FFT fft (15);
        std::vector<float> mono, spec ((size_t) 1 << 16);
        std::vector<Second> out;
        const int chord[3] = { 48, 55, 64 };
        for (int s = 0; s < seconds; ++s)
        {
            if (mayFreeze && freezeAt > 0 && s == freezeAt) p->setLifeFrozen (true);
            mono.clear();
            for (int b = 0; b < blocksPerSecond; ++b)
            {
                juce::MidiBuffer midi;
                const int at = s * blocksPerSecond + b, bar = 4 * blocksPerSecond;   // a chord every four seconds, held three and a half
                if (at % bar == 0) for (int n : chord) midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
                if (at % bar == bar - blocksPerSecond / 2) for (int n : chord) midi.addEvent (juce::MidiMessage::noteOff (1, n), 0);
                buffer.clear();
                p->processBlock (buffer, midi);
                for (int i = 0; i < block; ++i) mono.push_back (0.5f * (buffer.getSample (0, i) + buffer.getSample (1, i)));
            }
            double sq = 0.0, lowest = 1.0e9;
            for (float v : mono) sq += (double) v * v;
            for (size_t w = 0; w + 4800 <= mono.size(); w += 4800)   // the quietest tenth of a second
            {
                double q = 0.0;
                for (size_t i = w; i < w + 4800; ++i) q += (double) mono[i] * mono[i];
                lowest = juce::jmin (lowest, q / 4800.0);
            }
            std::fill (spec.begin(), spec.end(), 0.0f);
            for (size_t i = 0; i < juce::jmin (mono.size(), (size_t) 32768); ++i)
                spec[i] = mono[i] * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / 32768.0f));
            fft.performFrequencyOnlyForwardTransform (spec.data());
            double num = 0.0, den = 0.0;
            for (int k = 1; k < 16384; ++k) { const double m = (double) spec[(size_t) k] * spec[(size_t) k]; num += m * k * sr / 32768.0; den += m; }
            Second sec { (float) (10.0 * std::log10 (sq / (double) mono.size() + 1.0e-12)), (float) (den > 0.0 ? num / den : 0.0),
                         p->liveValue ((int) P::filter_cutoff), p->liveValue ((int) P::aenv_attack), (float) (10.0 * std::log10 (lowest + 1.0e-12)),
                         (juce::int64) p->lifeShown (0).idea[0], {},
                         p->liveValue ((int) P::filter_res), p->liveValue ((int) P::chorus_mix), p->liveValue ((int) P::delay_mix), p->liveValue ((int) P::reverb_mix),
                         p->liveValue ((int) P::dist_drive), p->liveValue ((int) P::char_sat), p->liveValue ((int) P::oscA_morph) };
            for (size_t bnd = 0; bnd < sec.band.size(); ++bnd)
            {
                const double lo = 90.0 * std::pow (2.0, 0.5 * (double) bnd), hi = lo * std::sqrt (2.0);
                double e = 0.0;
                for (int k = (int) (lo * 32768.0 / sr); k < (int) (hi * 32768.0 / sr); ++k) e += (double) spec[(size_t) k] * spec[(size_t) k];
                sec.band[bnd] = (float) (10.0 * std::log10 (e + 1.0e-9));
            }
            out.push_back (sec);
        }
        return out;
    };
    const auto plain = play (0, false);
    const auto alive = play (level, true);
    // How much the sound's make-up changes from one held second to the next: the mean change across the
    // half-octave bands that carry it, with the overall level taken out (so a fade does not count).
    auto moved = [] (const Second& x, const Second& y, float floorDb)
    {
        float mx = 0.0f, my = 0.0f, sum = 0.0f; int n = 0;
        for (size_t i = 0; i < x.band.size(); ++i) if (x.band[i] > floorDb || y.band[i] > floorDb) { mx += x.band[i]; my += y.band[i]; ++n; }
        if (n == 0) return 0.0f;
        mx /= (float) n; my /= (float) n;
        for (size_t i = 0; i < x.band.size(); ++i) if (x.band[i] > floorDb || y.band[i] > floorDb) sum += std::abs ((x.band[i] - mx) - (y.band[i] - my));
        return sum / (float) n;
    };
    float loudest = -200.0f;
    for (const auto& o : plain) for (float v : o.band) loudest = juce::jmax (loudest, v);
    std::printf ("%s at Life %d, %d seconds (a chord every 4 s)%s\n  sec   level dB (vs off)   quietest 0.1 s (vs off)   centroid Hz (off)   cutoff Hz   attack s   keyframe   make-up moved dB (off)\n",
                 patch->name.toRawUTF8(), level, seconds, freezeAt > 0 ? (", frozen from second " + juce::String (freezeAt)).toRawUTF8() : "");
    float worst = 0.0f, best = 0.0f, loC = 1.0e9f, hiC = 0.0f, loCut = 1.0e9f, hiCut = 0.0f;
    double motion = 0.0, motionOff = 0.0, motionFrozen = 0.0; int counted = 0, countedFrozen = 0;
    int lastHeld = -1;
    for (int s = 0; s < seconds; ++s)
    {
        const auto& a = alive[(size_t) s]; const auto& o = plain[(size_t) s];
        const bool heldSecond = s % 4 == 1 || s % 4 == 2;   // the chord is fully there
        float m = 0.0f, mo = 0.0f;
        if (heldSecond)
        {
            worst = juce::jmin (worst, a.db - o.db); best = juce::jmax (best, a.db - o.db); loC = juce::jmin (loC, a.centroid); hiC = juce::jmax (hiC, a.centroid);
            loCut = juce::jmin (loCut, a.cutoff); hiCut = juce::jmax (hiCut, a.cutoff);
            if (lastHeld >= 0)
            {
                m = moved (a, alive[(size_t) lastHeld], loudest - 50.0f); mo = moved (o, plain[(size_t) lastHeld], loudest - 50.0f);
                if (freezeAt > 0 && lastHeld >= freezeAt + 1) { motionFrozen += m; ++countedFrozen; }
                else if (freezeAt <= 0 || s < freezeAt) { motion += m; motionOff += mo; ++counted; }
            }
            lastHeld = s;
        }
        std::printf ("  %3d   %6.1f (%+5.1f)       %6.1f (%+5.1f)          %6.0f (%5.0f)     %6.0f     %5.2f   %9lld   %-12s res %.2f chorus %.2f delay %.2f reverb %.2f drive %.2f sat %.2f morph %.2f\n",
                     s, a.db, a.db - o.db, a.low, a.low - o.low, a.centroid, o.centroid, a.cutoff, a.attack, (long long) a.key,
                     heldSecond && m + mo > 0.0f ? (juce::String (m, 2) + " (" + juce::String (mo, 2) + ")").toRawUTF8() : "",
                     a.res, a.chorus, a.delay, a.reverb, a.drive, a.sat, a.morph);
    }
    std::printf ("level against Life off (held seconds): %+.1f to %+.1f dB; brightness %.0f to %.0f Hz; cutoff %.0f to %.0f Hz\n", worst, best, loC, hiC, loCut, hiCut);
    std::printf ("the sound's make-up moves %.2f dB from one held second to the next (%.2f with Life off)", counted > 0 ? motion / counted : 0.0, counted > 0 ? motionOff / counted : 0.0);
    if (countedFrozen > 0) std::printf ("; frozen: %.2f", motionFrozen / countedFrozen);
    std::printf ("\n");
    return 0;
}

// One held note of a patch with Life on, and half second by half second where each of its first ten
// harmonics is against the same note with Life off: what the table's drift does to the sound that
// comes out, after the filter. Reads the patch file only.
//   StacksUiKit --life-harmonics <patch.json> [level 5] [seconds 40] [note 48]
static int lifeHarmonics (const juce::File& file, int level, int seconds, int note)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    const auto patch = Patch::fromJson (file.loadFileAsString());
    if (! patch) { std::printf ("not a patch: %s\n", file.getFullPathName().toRawUTF8()); return 2; }
    const double sr = 48000.0;
    const int block = 512, half = (int) (sr / 2);
    constexpr int kHarmonics = 10;
    const double f0 = 440.0 * std::exp2 ((note - 69) / 12.0);
    auto play = [&] (int lifeLevel)
    {
        auto p = std::make_unique<StacksAudioProcessor>();
        p->setNonRealtime (true);
        p->prepareToPlay (sr, block);
        if (const auto seed = juce::SystemStats::getEnvironmentVariable ("STACKS_LIFE_SEED", {}); seed.isNotEmpty()) p->seedLife (seed.getLargeIntValue());   // the same journey again
        p->applyPatch (*patch);
        if (auto* param = p->apvts.getParameter ("life")) param->setValueNotifyingHost (param->convertTo0to1 ((float) lifeLevel));
        juce::AudioBuffer<float> buffer (2, block);
        std::vector<float> mono;
        const int blocks = (int) (seconds * sr / block);
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0) midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 0);
            buffer.clear();
            p->processBlock (buffer, midi);
            for (int i = 0; i < block; ++i) mono.push_back (0.5f * (buffer.getSample (0, i) + buffer.getSample (1, i)));
        }
        juce::dsp::FFT fft (15);
        std::vector<std::array<float, kHarmonics>> rows;
        std::vector<float> spec ((size_t) 1 << 16);
        for (size_t at = (size_t) (2 * half); at + (size_t) half <= mono.size(); at += (size_t) half)   // from the first second on: the attack is over
        {
            std::fill (spec.begin(), spec.end(), 0.0f);
            for (int i = 0; i < half; ++i) spec[(size_t) i] = mono[at + (size_t) i] * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) half));
            fft.performFrequencyOnlyForwardTransform (spec.data());
            std::array<float, kHarmonics> row {};
            for (int k = 1; k <= kHarmonics; ++k)
            {
                const int bin = (int) std::lround (k * f0 * 32768.0 / sr);
                double e = 0.0;
                for (int j = bin - 4; j <= bin + 4; ++j) e += (double) spec[(size_t) j] * spec[(size_t) j];
                row[(size_t) (k - 1)] = (float) (10.0 * std::log10 (e + 1.0e-9));
            }
            rows.push_back (row);
        }
        return rows;
    };
    const auto plain = play (0);
    const auto alive = play (level);
    std::array<float, kHarmonics> ref {};
    for (const auto& r : plain) for (size_t k = 0; k < ref.size(); ++k) ref[k] += r[k] / (float) plain.size();
    std::printf ("%s, note %d held, Life %d: each harmonic against the same note with Life off, dB (its own level with Life off against the fundamental in brackets)\n   sec ", patch->name.toRawUTF8(), note, level);
    for (int k = 1; k <= kHarmonics; ++k) std::printf ("   h%-2d ", k);
    std::printf ("\n       ");
    for (size_t k = 0; k < ref.size(); ++k) std::printf (" (%+4.0f)", ref[k] - ref[0]);
    std::printf ("\n");
    // How like the original the sound is: its first ten harmonics as amplitudes against the same note with
    // Life off (1 = the same make-up, 0 = nothing in common), and how loud those harmonics are together.
    auto likeness = [&] (const std::array<float, kHarmonics>& row)
    {
        double ab = 0.0, aa = 0.0, bb = 0.0;
        for (size_t k = 0; k < ref.size(); ++k) { const double x = std::pow (10.0, row[k] / 20.0), y = std::pow (10.0, ref[k] / 20.0); ab += x * y; aa += x * x; bb += y * y; }
        return ab / std::sqrt (aa * bb + 1.0e-30);
    };
    auto loudness = [&] (const std::array<float, kHarmonics>& row) { double e = 0.0; for (float v : row) e += std::pow (10.0, v / 10.0); return 10.0 * std::log10 (e + 1.0e-30); };
    std::array<float, kHarmonics> lo, hi, step {};
    lo.fill (100.0f); hi.fill (-100.0f);
    const size_t stride = alive.size() > 120 ? 10 : alive.size() > 60 ? 4 : 1;
    double least = 1.0, quietest = 0.0, loudest = 0.0;
    for (size_t r = 0; r < alive.size(); ++r)
    {
        const double like = likeness (alive[r]), level = loudness (alive[r]) - loudness (ref);
        least = std::min (least, like); quietest = std::min (quietest, level); loudest = std::max (loudest, level);
        if (r % stride == 0) std::printf (" %5.1f ", 1.0 + 0.5 * (double) r);
        for (size_t k = 0; k < ref.size(); ++k)
        {
            const float d = alive[r][k] - ref[k];
            lo[k] = juce::jmin (lo[k], d); hi[k] = juce::jmax (hi[k], d);
            if (r > 0) step[k] += std::abs (alive[r][k] - alive[r - 1][k]) / (float) (alive.size() - 1);
            if (r % stride == 0) std::printf ("  %+5.1f", d);
        }
        if (r % stride == 0) std::printf ("   like the original %.2f, level %+.1f dB\n", like, level);
    }
    std::printf (" range ");
    for (size_t k = 0; k < ref.size(); ++k) std::printf ("  %5.1f", hi[k] - lo[k]);
    std::printf ("\n per half second ");
    for (size_t k = 0; k < ref.size(); ++k) std::printf (" %.1f", step[k]);
    std::printf ("\n least like the original %.2f; level against Life off %+.1f to %+.1f dB\n", least, quietest, loudest);
    return 0;
}

// What Life does to each of its knobs on one patch: where the preset has it, and the lowest and
// highest the engine had it over the run. For LFO 1 and 2 also the speed they actually ran at
// (cycles counted from the LFO's own phase), so "the knob moved" and "the LFO sped up" are both measured.
//   StacksUiKit --life-knobs <patch.json> [level 5] [seconds 180]
static int lifeKnobs (const juce::File& file, int level, int seconds)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    const auto patch = Patch::fromJson (file.loadFileAsString());
    if (! patch) { std::printf ("not a patch: %s\n", file.getFullPathName().toRawUTF8()); return 2; }
    const double sr = 48000.0;
    const int block = 512, blocksPerSecond = (int) (sr / block);
    auto p = std::make_unique<StacksAudioProcessor>();
    p->setNonRealtime (true);
    p->prepareToPlay (sr, block);
    if (const auto seed = juce::SystemStats::getEnvironmentVariable ("STACKS_LIFE_SEED", {}); seed.isNotEmpty()) p->seedLife (seed.getLargeIntValue());
    p->applyPatch (*patch);
    if (auto* param = p->apvts.getParameter ("life")) param->setValueNotifyingHost (param->convertTo0to1 ((float) level));
    std::vector<float> lowest ((size_t) kNumParams, 1.0e30f), highest ((size_t) kNumParams, -1.0e30f);
    const int window = 5;   // seconds an LFO's speed is counted over
    float prevPhase[2] = { 0.0f, 0.0f }, turned[2] = { 0.0f, 0.0f }, slowest[2] = { 1.0e30f, 1.0e30f }, fastest[2] = { 0.0f, 0.0f };
    juce::AudioBuffer<float> buffer (2, block);
    const int chord[3] = { 48, 55, 64 };
    for (int s = 0; s < seconds; ++s)
    {
        for (int b = 0; b < blocksPerSecond; ++b)
        {
            juce::MidiBuffer midi;
            const int at = s * blocksPerSecond + b, bar = 4 * blocksPerSecond;   // a chord every four seconds, held three and a half
            if (at % bar == 0) for (int n : chord) midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
            if (at % bar == bar - blocksPerSecond / 2) for (int n : chord) midi.addEvent (juce::MidiMessage::noteOff (1, n), 0);
            buffer.clear();
            p->processBlock (buffer, midi);
            for (int i = 0; i < kNumParams; ++i)
                if (p->lifeMoves (i)) { const float v = p->liveValue (i); lowest[(size_t) i] = juce::jmin (lowest[(size_t) i], v); highest[(size_t) i] = juce::jmax (highest[(size_t) i], v); }
            for (int k = 0; k < 2; ++k)
            {
                const float phase = p->lfoDisplayPhase (k);
                float step = phase - prevPhase[k];
                if (step < 0.0f) step += 1.0f;
                if (at > 0) turned[k] += step;
                prevPhase[k] = phase;
            }
        }
        if ((s + 1) % window == 0)
            for (int k = 0; k < 2; ++k)
            {
                const float hz = turned[k] / (float) window;
                slowest[k] = juce::jmin (slowest[k], hz); fastest[k] = juce::jmax (fastest[k], hz);
                turned[k] = 0.0f;
            }
    }
    std::printf ("Life %d, %d seconds, %s\n", level, seconds, file.getFileName().toRawUTF8());
    std::printf ("%-16s %10s %10s %10s\n", "knob", "preset", "lowest", "highest");
    for (int i = 0; i < kNumParams; ++i)
        if (p->lifeMoves (i))
            std::printf ("%-16s %10.3f %10.3f %10.3f\n", spec ((P) i).name, (double) patch->get ((P) i), (double) lowest[(size_t) i], (double) highest[(size_t) i]);
    for (int k = 0; k < 2; ++k)
        std::printf ("LFO %d ran at %.2f to %.2f Hz (counted over %d-second stretches; the preset says %.2f Hz, sync %d)\n", k + 1, (double) slowest[k], (double) fastest[k], window,
                     (double) patch->get (lfoRateParam (k)), (int) patch->get (lfoSyncParam (k)));
    return 0;
}

// The product was called Stacks. A copy that finds the folders Stacks left carries them over to the new
// name the first time it runs, and everything in them is still there: the settings, the library with its
// sounds and ratings, a full path written down under the old name. Run in an EMPTY home: this makes the
// old folders there itself, before anything of the product has looked for them.
//   StacksUiKit --rename-check
static int renameCheck()
{
    using namespace stacks;
    const auto home = juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {});
    if (home.isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: this check makes and renames folders in the home it is given\n");
        return 2;
    }
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
    const auto music = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    const auto support = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support");
    const auto oldLibrary = music.getChildFile ("Stacks Patches"), newLibrary = music.getChildFile ("Cuttlefish Patches");
    const auto oldData = support.getChildFile ("Stacks"), newData = support.getChildFile ("Cuttlefish");
    // (the home may be spelled through a link, /tmp for /private/tmp: it is the same folder if Music sits directly in one of that name)
    if (! juce::File (home).isDirectory() || music.getParentDirectory().getFileName() != juce::File (home).getFileName() || music.getParentDirectory().getNumberOfChildFiles (juce::File::findFilesAndDirectories) > 0 || newLibrary.exists() || newData.exists() || oldLibrary.exists() || oldData.exists())
    {
        std::printf ("the home given is not an empty one of this check's own: nothing done\n  home %s\n  music %s\n  support %s\n", home.toRawUTF8(), music.getFullPathName().toRawUTF8(), support.getFullPathName().toRawUTF8());
        return 2;
    }
    // what a copy called Stacks left behind
    Patch mine; mine.name = "My Old Sound"; mine.category = "Pad";
    oldLibrary.getChildFile ("Mine").createDirectory();
    oldLibrary.getChildFile ("Mine").getChildFile ("My Old Sound.json").replaceWithText (mine.toJson());
    oldLibrary.getChildFile ("Taste").createDirectory();
    oldLibrary.getChildFile ("Taste").getChildFile ("ratings.jsonl").replaceWithText ("{\"key\":\"k\",\"verdict\":5,\"category\":\"Pad\",\"recipe\":\"r\",\"features\":[]}\n");
    oldData.createDirectory();
    oldData.getChildFile ("Stacks.settings").replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n\n<PROPERTIES>\n  <VALUE name=\"calm\" val=\"1\"/>\n  <VALUE name=\"libraryFolder\" val=\""
                                                             + oldLibrary.getChildFile ("Mine").getFullPathName() + "\"/>\n</PROPERTIES>\n");
    oldData.getChildFile ("models").createDirectory();
    oldData.getChildFile ("models").getChildFile ("a-model.gguf").replaceWithText ("not really a model");

    auto p = std::make_unique<StacksAudioProcessor>();
    check (newLibrary.isDirectory() && ! oldLibrary.exists(), "the library folder has its new name, and the old one is gone (renamed, not copied)");
    check (newData.isDirectory() && ! oldData.exists(), "so has the folder of settings and models");
    check (newLibrary.getChildFile ("Mine").getChildFile ("My Old Sound.json").existsAsFile() && newLibrary.getChildFile ("Taste").getChildFile ("ratings.jsonl").existsAsFile(),
           "the player's sound and ratings are in it");
    check (newData.getChildFile ("Cuttlefish.settings").existsAsFile() && ! newData.getChildFile ("Stacks.settings").exists() && p->calmMode(),
           "the settings file was renamed with it and its settings still hold (calm mode was on)");
    check (newData.getChildFile ("models").getChildFile ("a-model.gguf").loadFileAsString() == "not really a model" && ModelManager::locateModelFile ("a-model.gguf") == newData.getChildFile ("models").getChildFile ("a-model.gguf"),
           "the downloaded model is found where it now is");
    check (StacksAudioProcessor::libraryRoot() == newLibrary && p->libraryFolder() == newLibrary.getChildFile ("Mine"),
           "the folder the player last saved into, written down under the old name, is followed to where it is now");
    check (product::adoptPath (oldLibrary.getChildFile ("Samples").getChildFile ("kick.wav").getFullPathName()) == newLibrary.getChildFile ("Samples").getChildFile ("kick.wav").getFullPathName()
           && product::adoptPath ("/somewhere/else/Stacks Patches/x.wav") == "/somewhere/else/Stacks Patches/x.wav",
           "a full path into the old library is read as the same place in the new one; any other path is left alone");
    check (p->loadLibraryPatch (newLibrary.getChildFile ("Mine").getChildFile ("My Old Sound.json")) && p->currentPatch().name == "My Old Sound", "and the old sound loads");
    p.reset();
    std::printf ("%s\n", failures == 0 ? "RENAME CHECK PASSED" : "RENAME CHECK FAILED");
    return failures == 0 ? 0 : 1;
}

// What Life Speed costs and whether it keeps the pace it is asked for. Plays a held chord in real time
// (blocks of audio at the rate a host asks for them, the keyframes made on Life's own thread between them)
// at several speeds and prints, for each: the keyframes a second oscillator A's table was asked to go
// through and went through, what the audio thread and the rest of the process used of one core, and
// whether the sound has any clicks (its sharpest corner against its usual sharp corners: a click stands
// far out).
//   StacksUiKit --life-speed [patch.json] [seconds each 6] [block 512]
static int lifeSpeed (const juce::File& file, int seconds, int block)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
    const auto patch = file.existsAsFile() ? Patch::fromJson (file.loadFileAsString()) : std::optional<Patch>();
    const double sr = 48000.0;
    auto cpuSeconds = []
    {
        struct rusage u {};
        getrusage (RUSAGE_SELF, &u);
        return (double) u.ru_utime.tv_sec + (double) u.ru_utime.tv_usec * 1.0e-6 + (double) u.ru_stime.tv_sec + (double) u.ru_stime.tv_usec * 1.0e-6;
    };
    std::printf ("%s, blocks of %d samples, a held chord, Life at 5, %d seconds at each speed, in real time\n", patch ? file.getFileName().toRawUTF8() : "a new sound", block, seconds);
    std::printf ("  Speed   keyframes a second: asked  went     a new table every   audio thread   the rest (Life's maker)   sharpest corner / usual\n");
    double topWent = 0.0, topAsked = 0.0, topCorner = 0.0, plainCorner = 0.0, topAudio = 0.0;
    for (float speed : { 1.0f, 8.0f, 30.0f, 80.0f })
    {
        auto p = std::make_unique<StacksAudioProcessor>();
        p->prepareToPlay (sr, block);
        p->seedLife (4242);
        if (patch) p->applyPatch (*patch);
        auto set = [&] (P param, float real) { if (auto* q = p->apvts.getParameter (paramId (param))) q->setValueNotifyingHost (q->convertTo0to1 (real)); };
        set (P::life, 5.0f);
        set (P::life_speed, speed);
        const int wave = juce::jlimit (0, WavetableBank::kNumBuiltIn - 1, (int) p->apvts.getRawParameterValue (paramId (P::oscA_wave))->load());
        const int frames = p->builtInWavetables().ref (wave).frames;
        const double asked = juce::jmin (LifeShapes::maxKeysPerSecond (frames), (double) Life::pace (5) * (double) speed / Tables::walkStep (frames));
        juce::AudioBuffer<float> buffer (2, block);
        std::vector<float> mono;
        const int warm = (int) (2.0 * sr / block), total = warm + (int) ((double) seconds * sr / block);
        double firstKey = -1.0, lastKey = -1.0, audio = 0.0, cpu0 = 0.0, wall0 = 0.0;
        const double began = juce::Time::getMillisecondCounterHiRes();
        for (int b = 0; b < total; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0) for (int n : { 48, 55, 64 }) midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
            buffer.clear();
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            p->processBlock (buffer, midi);
            const double t1 = juce::Time::getMillisecondCounterHiRes();
            if (b == warm) { cpu0 = cpuSeconds(); wall0 = t1; audio = 0.0; }
            if (b >= warm)
            {
                audio += t1 - t0;
                for (int i = 0; i < block; ++i) mono.push_back (0.5f * (buffer.getSample (0, i) + buffer.getSample (1, i)));
                const auto view = p->lifeShown (0);
                if (view.idea[0] != LifeShapes::kNone)
                {
                    const double key = (double) view.idea[0] + (double) view.t;
                    if (firstKey < 0.0) firstKey = key;
                    lastKey = key;
                }
            }
            const double due = began + 1000.0 * (double) (b + 1) * (double) block / sr;   // the next block when a host would ask for it
            while (juce::Time::getMillisecondCounterHiRes() < due) juce::Thread::sleep (1);
        }
        const double wall = (juce::Time::getMillisecondCounterHiRes() - wall0) / 1000.0, cpu = cpuSeconds() - cpu0;
        const double went = (lastKey - firstKey) / wall;
        // corners: the second difference of the sound. A click is one corner far sharper than the sharp corners the sound has all the time.
        std::vector<float> corners;
        float sharpest = 0.0f;
        for (size_t i = 2; i < mono.size(); ++i) { const float c = std::abs (mono[i] - 2.0f * mono[i - 1] + mono[i - 2]); corners.push_back (c); sharpest = juce::jmax (sharpest, c); }
        std::sort (corners.begin(), corners.end());
        const float usual = corners.empty() ? 1.0f : juce::jmax (1.0e-9f, corners[(size_t) ((double) (corners.size() - 1) * 0.999)]);
        std::printf ("  %5.1f   %24.1f  %6.1f   %14.1f ms   %10.1f%%   %20.1f%%   %18.1f\n", (double) speed, asked, went, went > 0.0 ? 1000.0 / went : 0.0,
                     100.0 * audio / 1000.0 / wall, 100.0 * juce::jmax (0.0, cpu - audio / 1000.0) / wall, (double) (sharpest / usual));
        if (speed == 1.0f) plainCorner = sharpest / usual;
        if (speed == 80.0f) { topWent = went; topAsked = asked; topCorner = sharpest / usual; topAudio = 100.0 * audio / 1000.0 / wall; }
    }
    check (topWent > 0.9 * topAsked, "at the top speed the table goes through at least nine tenths of the keyframes asked of it, in real time");
    check (topCorner < 3.0 * juce::jmax (2.0, plainCorner), "and the sound has no clicks: its sharpest corner stands no further out than at Speed 1");
    check (topAudio < 25.0, "with the audio thread under a quarter of one core for a three-note chord");
    std::printf ("%s\n", failures == 0 ? "LIFE SPEED CHECK PASSED" : "LIFE SPEED CHECK FAILED");
    return failures == 0 ? 0 : 1;
}

// Whether Life leaves the two ears alike. Plays a patch with Life on and prints, second by second, how
// much louder the right ear is than the left, with every effect in and with the reverb, the delay or
// the chorus taken out in turn (the same journey every time): a balance that swings with an effect in
// and not with it out is that effect's doing.
//   StacksUiKit --life-ears <patch.json> [level 5] [seconds 120]
static int lifeEars (const juce::File& file, int level, int seconds)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    const auto patch = file.existsAsFile() ? Patch::fromJson (file.loadFileAsString()) : std::optional<Patch>();
    const double sr = 48000.0;
    const int block = 512, blocksPerSecond = (int) (sr / block);
    struct Ears { std::vector<float> left, right, reverb, delay, chorus; };
    auto play = [&] (int lifeLevel, int without)   // without: the effect to leave out (-1: none)
    {
        auto p = std::make_unique<StacksAudioProcessor>();
        p->setNonRealtime (true);
        p->prepareToPlay (sr, block);
        p->seedLife (juce::SystemStats::getEnvironmentVariable ("STACKS_LIFE_SEED", "4242").getLargeIntValue());
        if (patch) p->applyPatch (*patch);
        auto set = [&] (P param, float real) { if (auto* q = p->apvts.getParameter (paramId (param))) q->setValueNotifyingHost (q->convertTo0to1 (real)); };
        set (P::life, (float) lifeLevel);
        if (without >= 0) set (fxOnParam (without), 0.0f);
        juce::AudioBuffer<float> buffer (2, block);
        const int chord[3] = { 48, 55, 64 };
        Ears e;
        for (int s = 0; s < seconds; ++s)
        {
            double l = 0.0, r = 0.0;
            for (int b = 0; b < blocksPerSecond; ++b)
            {
                juce::MidiBuffer midi;
                const int at = s * blocksPerSecond + b, bar = 4 * blocksPerSecond;   // a chord every four seconds, held three and a half
                if (at % bar == 0) for (int n : chord) midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
                if (at % bar == bar - blocksPerSecond / 2) for (int n : chord) midi.addEvent (juce::MidiMessage::noteOff (1, n), 0);
                buffer.clear();
                p->processBlock (buffer, midi);
                for (int i = 0; i < block; ++i) { const double x = buffer.getSample (0, i), y = buffer.getSample (1, i); l += x * x; r += y * y; }
            }
            e.left.push_back ((float) (10.0 * std::log10 (l / sr + 1.0e-12))); e.right.push_back ((float) (10.0 * std::log10 (r / sr + 1.0e-12)));
            e.reverb.push_back (p->liveValue ((int) P::reverb_mix)); e.delay.push_back (p->liveValue ((int) P::delay_mix)); e.chorus.push_back (p->liveValue ((int) P::chorus_mix));
        }
        return e;
    };
    auto swing = [] (const Ears& e, float& lowest, float& highest, int& worstAt)
    {
        lowest = 1.0e9f; highest = -1.0e9f; worstAt = 0; float worst = 0.0f;
        for (size_t s = 0; s < e.left.size(); ++s)
        {
            if (e.left[s] < -70.0f && e.right[s] < -70.0f) continue;   // silence has no balance
            const float d = e.right[s] - e.left[s];
            lowest = juce::jmin (lowest, d); highest = juce::jmax (highest, d);
            if (std::abs (d) > worst) { worst = std::abs (d); worstAt = (int) s; }
        }
    };
    std::printf ("%s, %d seconds; right ear minus left ear, dB, the second it leans furthest\n", patch ? file.getFileName().toRawUTF8() : "a new sound", seconds);
    const char* names[] = { "Life off, every effect", "Life on, every effect", "Life on, no reverb", "Life on, no delay", "Life on, no chorus" };
    const int lifeOf[] = { 0, level, level, level, level }, without[] = { -1, -1, 6, 5, 2 };
    Ears all;
    for (int c = 0; c < 5; ++c)
    {
        const auto e = play (lifeOf[c], without[c]);
        if (c == 1) all = e;
        float lo = 0.0f, hi = 0.0f; int at = 0;
        swing (e, lo, hi, at);
        std::printf ("  %-24s  %+6.2f to %+6.2f   (second %3d: left %6.1f dB, right %6.1f dB; reverb mix %.3f, delay mix %.3f, chorus mix %.3f)\n",
                     names[c], (double) lo, (double) hi, at, (double) e.left[(size_t) at], (double) e.right[(size_t) at],
                     (double) e.reverb[(size_t) at], (double) e.delay[(size_t) at], (double) e.chorus[(size_t) at]);
    }
    if (juce::SystemStats::getEnvironmentVariable ("STACKS_EARS_SERIES", {}).isNotEmpty())
        for (size_t s = 0; s < all.left.size(); ++s)
            std::printf ("    %3d  L %6.1f  R %6.1f  R-L %+5.2f  reverb %.3f  delay %.3f  chorus %.3f\n", (int) s, (double) all.left[s], (double) all.right[s],
                         (double) (all.right[s] - all.left[s]), (double) all.reverb[s], (double) all.delay[s], (double) all.chorus[s]);
    return 0;
}

// The reverb on its own in each ear, Life off: one held note at a time, the output with the reverb
// minus the output without it. A reverb's two outputs are meant to differ in detail and match in level.
//   StacksUiKit --reverb-ears [patch.json]
static int reverbEars (const juce::File& file)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    const auto patch = file.existsAsFile() ? Patch::fromJson (file.loadFileAsString()) : std::optional<Patch>();
    const double sr = 48000.0;
    const int block = 512;
    auto render = [&] (int note, bool reverb, std::vector<float>& left, std::vector<float>& right)
    {
        auto p = std::make_unique<StacksAudioProcessor>();
        p->setNonRealtime (true);
        p->prepareToPlay (sr, block);
        if (patch) p->applyPatch (*patch);
        auto set = [&] (P param, float real) { if (auto* q = p->apvts.getParameter (paramId (param))) q->setValueNotifyingHost (q->convertTo0to1 (real)); };
        set (P::life, 0.0f);
        set (fxOnParam (7), 0.0f);   // nothing after the reverb that would answer to it
        if (! reverb) set (fxOnParam (6), 0.0f);
        juce::AudioBuffer<float> buffer (2, block);
        left.clear(); right.clear();
        for (int b = 0; b < (int) (6.0 * sr / block); ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0) midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 0);
            buffer.clear();
            p->processBlock (buffer, midi);
            for (int i = 0; i < block; ++i) { left.push_back (buffer.getSample (0, i)); right.push_back (buffer.getSample (1, i)); }
        }
    };
    std::printf ("%s; a held note, seconds 3 to 6; dB\n  note   dry      wet left  wet right  right-left |  whole left  whole right  right-left\n", patch ? file.getFileName().toRawUTF8() : "a new sound");
    double sumL = 0.0, sumR = 0.0; float widest = 0.0f;
    for (int note = 36; note <= 84; note += 4)
    {
        std::vector<float> l1, r1, l0, r0;
        render (note, true, l1, r1);
        render (note, false, l0, r0);
        double wl = 0.0, wr = 0.0, d = 0.0, al = 0.0, ar = 0.0; int n = 0;
        for (size_t i = (size_t) (3.0 * sr); i < l1.size(); ++i, ++n)
        {
            wl += (double) (l1[i] - l0[i]) * (l1[i] - l0[i]); wr += (double) (r1[i] - r0[i]) * (r1[i] - r0[i]);
            d += 0.5 * ((double) l0[i] * l0[i] + (double) r0[i] * r0[i]); al += (double) l1[i] * l1[i]; ar += (double) r1[i] * r1[i];
        }
        auto db = [n] (double x) { return 10.0 * std::log10 (x / (double) juce::jmax (1, n) + 1.0e-14); };
        std::printf ("  %3d  %6.1f   %7.1f   %7.1f    %+6.2f    |  %7.1f     %7.1f     %+6.2f\n", note, db (d), db (wl), db (wr), db (wr) - db (wl), db (al), db (ar), db (ar) - db (al));
        sumL += wl; sumR += wr; widest = juce::jmax (widest, (float) std::abs (db (ar) - db (al)));
    }
    std::printf ("  over all the notes the reverb's right output is %+.2f dB against its left; the whole sound leans by up to %.2f dB on one note\n", 10.0 * std::log10 (sumR / sumL), (double) widest);
    return 0;
}

// What Life is changing has to be plain to see, and only that. With Life on: every knob it moves
// wears Life's green (its name, and a dot where the engine has it now) whether or not the knob has a
// modulation ring, in the main panel and on the LFO tabs; the wave displays wear Life's mark; nothing
// else on the screen is green. With Life off there is no green at all. Checked on the pixels of the
// real editor, since a marker that is computed and never drawn is how this went wrong before.
//   StacksUiKit --marker-check [folder for pictures]
static bool lifeColoured (juce::Colour c)
{
    const auto l = stacks::colours::life;
    const int dr = (int) c.getRed() - (int) l.getRed(), dg = (int) c.getGreen() - (int) l.getGreen(), db = (int) c.getBlue() - (int) l.getBlue();
    return c.getAlpha() > 200 && dr * dr + dg * dg + db * db < 45 * 45;
}

static int lifePixels (const juce::Image& image, juce::Rectangle<int> area)
{
    area = area.getIntersection (image.getBounds());
    int n = 0;
    for (int y = area.getY(); y < area.getBottom(); ++y)
        for (int x = area.getX(); x < area.getRight(); ++x)
            if (lifeColoured (image.getPixelAt (x, y))) ++n;
    return n;
}

static int markerCheck (const juce::File& pictures)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
    const double sr = 48000.0;
    const int block = 512;
    auto p = std::make_unique<StacksAudioProcessor>();
    p->setNonRealtime (true);
    p->prepareToPlay (sr, block);
    p->seedLife (4242);
    auto set = [&] (P param, float real) { if (auto* q = p->apvts.getParameter (paramId (param))) q->setValueNotifyingHost (q->convertTo0to1 (real)); };
    set (P::lfo1_sync, 0.0f); set (P::lfo1_rate, 2.0f);
    set (P::lfo2_sync, 0.0f);
    set (P::life, 5.0f);
    juce::AudioBuffer<float> buffer (2, block);
    bool first = true;
    auto blocks = [&] (int n)
    {
        for (int b = 0; b < n; ++b)
        {
            juce::MidiBuffer midi;
            if (first) { for (int note : { 48, 55, 64 }) midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 0); first = false; }
            buffer.clear();
            p->processBlock (buffer, midi);
        }
    };
    blocks ((int) (60.0 * sr / block));   // a minute into the journey

    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto* e = dynamic_cast<StacksAudioProcessorEditor*> (editor.get());
    if (e == nullptr) return 1;
    e->setSize (1500, 860);   // the design size
    e->showSynth (-1);
    auto pump = [&] (int n) { for (int i = 0; i < n; ++i) { blocks (4); juce::MessageManager::getInstance()->runDispatchLoopUntil (40); } };
    const float scale = 2.0f;
    auto shoot = [&] (const char* name)
    {
        auto image = e->createComponentSnapshot (e->getLocalBounds(), true, scale);
        if (pictures != juce::File())
        {
            pictures.createDirectory();
            const auto file = pictures.getChildFile (juce::String (name) + ".png");
            file.deleteFile();
            juce::FileOutputStream out (file);
            if (out.openedOk()) juce::PNGImageFormat().writeImageToStream (image, out);
        }
        return image;
    };
    auto inPicture = [&] (juce::Component& c) { return (e->getLocalArea (&c, c.getLocalBounds()).toFloat() * scale).toNearestInt(); };
    std::vector<ParamKnob*> knobs;
    std::vector<WaveDisplay*> waves;
    std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
    {
        if (! c.isVisible()) return;
        if (auto* k = dynamic_cast<ParamKnob*> (&c)) { if (k->parameterIndex() >= 0) knobs.push_back (k); return; }
        if (auto* w = dynamic_cast<WaveDisplay*> (&c)) { waves.push_back (w); return; }
        for (auto* child : c.getChildren()) walk (*child);
    };

    pump (40);
    auto on = shoot ("life on");
    for (auto* child : e->getChildren()) walk (*child);   // the editor itself is on no screen here
    int marked = 0, drawn = 0, strays = 0, unmarkedTargets = 0, ringless = 0;
    juce::StringArray missing, stray;
    for (auto* k : knobs)
    {
        const bool target = Life::isTarget (k->parameterIndex()) && k->isEnabled();
        const int green = lifePixels (on, inPicture (*k));
        if (target)
        {
            ++marked;
            if (k->liveShown() >= 0.0f && green >= 12) ++drawn; else { ++unmarkedTargets; missing.add (spec ((P) k->parameterIndex()).name); }
        }
        else if (green > 0) { ++strays; stray.add (spec ((P) k->parameterIndex()).name); }
    }
    for (auto* k : knobs) if (Life::isTarget (k->parameterIndex()) && k->parameterIndex() == (int) P::filter_res) ringless += lifePixels (on, inPicture (*k));   // Resonance has no ring on a new sound
    std::printf ("       Life at 5: %d knobs on the screen are Life's, %d of them drawn in green; %d other knobs show green\n", marked, drawn, strays);
    if (! missing.isEmpty()) std::printf ("       not drawn: %s\n", missing.joinIntoString (", ").toRawUTF8());
    if (! stray.isEmpty()) std::printf ("       green where Life moves nothing: %s\n", stray.joinIntoString (", ").toRawUTF8());
    check (marked == 16, "the screen shows 16 of the 17 knobs Life moves (LFO 2's Rate is on its own tab)");
    {
        bool effectsLeftAlone = true;
        for (auto* k : knobs)
            if (k->parameterIndex() == (int) P::delay_mix || k->parameterIndex() == (int) P::reverb_mix)
                effectsLeftAlone = effectsLeftAlone && lifePixels (on, inPicture (*k)) == 0;   // (a macro's ring may still show its own white marker there)
        check (effectsLeftAlone && ! Life::isTarget ((int) P::delay_mix) && ! Life::isTarget ((int) P::reverb_mix), "Delay Mix and Reverb Mix are not Life's: no green on them");
    }
    check (unmarkedTargets == 0, "every one of them is drawn in Life's green: its name and the dot where the engine has it");
    check (ringless >= 12, "a knob with no modulation ring (Resonance) is drawn too: that was the one that never showed");
    check (strays == 0, "no knob Life leaves alone shows any green");
    int aliveWaves = 0, greenWaves = 0;
    for (auto* w : waves) { if (w->shownAlive()) ++aliveWaves; if (lifePixels (on, inPicture (*w)) >= 12) ++greenWaves; }
    check (waves.size() == 3 && aliveWaves >= 1 && greenWaves == aliveWaves, "the wave displays of the tables Life is reshaping wear Life's mark (" + juce::String (aliveWaves) + " of " + juce::String ((int) waves.size()) + " sounding)");
    {
        // LFO 2's Rate is not on the screen while the LFO 1 tab is open: its tab carries the dot.
        ModulatorsPanel* panel = nullptr;
        std::function<void (juce::Component&)> findPanel = [&] (juce::Component& c) { if (auto* m = dynamic_cast<ModulatorsPanel*> (&c)) { panel = m; return; } for (auto* child : c.getChildren()) if (panel == nullptr) findPanel (*child); };
        findPanel (*e);
        check (panel != nullptr, "the modulators area is on the screen");
        if (panel != nullptr)
        {
            auto area = inPicture (*panel);
            area = area.withHeight ((int) (24.0f * scale)).withWidth ((int) (160.0f * scale));   // the LFO 1 and LFO 2 tabs
            check (lifePixels (on, area) >= 20, "the LFO 1 and LFO 2 tabs carry Life's dot, so LFO 2's speed shows whichever tab is open");
        }
    }

    // The player's choice (right-click a knob): the cutoff taken from Life loses its green and stops moving,
    // A Fine given to it gains it; every copy open hears of it at once; and back to the usual ones again.
    {
        auto second = std::make_unique<StacksAudioProcessor>();
        ParamKnob* cutoff = nullptr; ParamKnob* fine = nullptr; ParamKnob* speed = nullptr;
        for (auto* k : knobs)
        {
            if (k->parameterIndex() == (int) P::filter_cutoff) cutoff = k;
            if (k->parameterIndex() == (int) P::oscA_fine) fine = k;
            if (k->parameterIndex() == (int) P::life_speed) speed = k;
        }
        check (cutoff != nullptr && fine != nullptr && speed != nullptr, "the Cutoff, A Fine and Life Speed knobs are on the screen");
        if (cutoff != nullptr && fine != nullptr && speed != nullptr)
        {
            check (lifePixels (on, inPicture (*speed)) == 0 && ! p->lifeCanMove ((int) P::life_speed), "Life's own Speed is not a knob it can be given");
            p->setLifeMoves ((int) P::filter_cutoff, false);
            p->setLifeMoves ((int) P::oscA_fine, true);
            pump (25);
            auto chosen = shoot ("life on, the player's knobs");
            const float cutoffNow = p->liveValue ((int) P::filter_cutoff), set = p->apvts.getRawParameterValue ("filter_cutoff")->load();
            check (lifePixels (chosen, inPicture (*cutoff)) == 0 && std::abs (cutoffNow - set) < 1.0e-3f * set, "taken from Life, the Cutoff has no green and sits exactly where it is set");
            check (lifePixels (chosen, inPicture (*fine)) >= 12 && fine->liveShown() >= 0.0f, "given to Life, A Fine is drawn in green with its dot");
            check (! second->lifeMoves ((int) P::filter_cutoff) && second->lifeMoves ((int) P::oscA_fine) && ! p->lifeKnobsAreUsual(), "another open copy has the same choice at once");
            auto third = std::make_unique<StacksAudioProcessor>();
            check (! third->lifeMoves ((int) P::filter_cutoff) && third->lifeMoves ((int) P::oscA_fine), "and a copy opened later starts with it");
            p->resetLifeKnobs();
            pump (25);
            auto usual = shoot ("life on, the usual knobs again");
            check (p->lifeKnobsAreUsual() && second->lifeKnobsAreUsual() && lifePixels (usual, inPicture (*cutoff)) >= 12 && lifePixels (usual, inPicture (*fine)) == 0,
                   "back to the usual knobs: the Cutoff is Life's again, A Fine is not");
        }
    }

    // Tempo-synced, an LFO ignores its Rate: Life is not moving it, and it says so.
    set (P::lfo1_sync, 3.0f);
    pump (12);
    {
        auto synced = shoot ("life on, lfo 1 synced");
        ParamKnob* rate = nullptr;
        for (auto* k : knobs) if (k->parameterIndex() == (int) P::lfo1_rate) rate = k;
        check (rate != nullptr && rate->liveShown() < 0.0f && lifePixels (synced, inPicture (*rate)) == 0, "a tempo-synced LFO ignores its Rate: no green on that knob");
    }
    set (P::lfo1_sync, 0.0f);

    // The engine writing a value shows on a knob without a ring too (the same early return hid it).
    {
        ParamKnob* plain = nullptr;
        for (auto* k : knobs) if (k->parameterIndex() == (int) P::oscB_level) plain = k;
        if (plain != nullptr)
        {
            auto before = plain->createComponentSnapshot (plain->getLocalBounds(), true, scale);
            plain->showWritten (0.9f);
            juce::Thread::sleep (30);
            auto after = plain->createComponentSnapshot (plain->getLocalBounds(), true, scale);
            int changed = 0;
            for (int y = 0; y < after.getHeight(); ++y) for (int x = 0; x < after.getWidth(); ++x) if (after.getPixelAt (x, y) != before.getPixelAt (x, y)) ++changed;
            plain->clearWritten();
            check (changed > 40, "a value the engine writes shows its travelling marker on a knob with no ring");
        }
    }

    set (P::life, 0.0f);
    pump (60);
    auto off = shoot ("life off");
    check (lifePixels (off, off.getBounds()) == 0, "Life off: no green anywhere on the screen");

    editor.reset();
    std::printf ("%s\n", failures == 0 ? "MARKER CHECK PASSED" : "MARKER CHECK FAILED");
    return failures == 0 ? 0 : 1;
}

// The simple screen, worked the way a player works it: the sidebar of kept sounds, a kind picked and five
// sounds grown, one heard and five more grown from it, Pluck and Pad, a sound kept and found again, the
// starter sounds, the big dials, and across to the advanced screen and back. It runs on the engine that
// needs no downloaded data. Run in an empty home.
//   StacksUiKit --simple-check [folder for pictures]
static int simpleCheck (const juce::File& pictures)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };

    // a few starter sounds, as an installed copy has (this bare tool carries none)
    const auto repo = juce::File (__FILE__).getParentDirectory().getParentDirectory();
    const auto library = StacksAudioProcessor::libraryRoot();
    for (const char* kind : { "Pad", "Bass", "Bell" })
    {
        auto files = repo.getChildFile ("Factory").getChildFile (kind).findChildFiles (juce::File::findFiles, false, "*.json");
        files.sort();
        library.getChildFile ("Factory").getChildFile (kind).createDirectory();
        for (int i = 0; i < 2 && i < files.size(); ++i)
            files[i].copyFileTo (library.getChildFile ("Factory").getChildFile (kind).getChildFile (files[i].getFileName()));
    }

    const double sr = 48000.0;
    const int block = 512;
    auto p = std::make_unique<StacksAudioProcessor>();
    p->prepareToPlay (sr, block);
    p->seedLife (4242);
    p->setEngine ({ EngineKind::Random, {} });
    std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
    auto* e = dynamic_cast<StacksAudioProcessorEditor*> (editor.get());
    if (e == nullptr) return 1;
    e->setSize (1500, 860);
    auto& home = e->simpleScreen();

    juce::AudioBuffer<float> buffer (2, block);
    bool first = true;
    auto pump = [&] (int n)
    {
        for (int i = 0; i < n; ++i)
        {
            for (int b = 0; b < 4; ++b)
            {
                juce::MidiBuffer midi;
                if (first) { for (int note : { 48, 55, 64 }) midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 0); first = false; }
                buffer.clear();
                p->processBlock (buffer, midi);
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
        }
    };
    auto grown = [&]
    {
        const double deadline = juce::Time::getMillisecondCounterHiRes() + 60.0 * 1000.0;
        bool started = false;
        while (juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            started = started || p->lab().generating;
            if (started && ! p->lab().generating) break;
        }
        pump (8);
    };
    const float scale = 2.0f;
    auto shoot = [&] (const char* name)
    {
        auto image = e->createComponentSnapshot (e->getLocalBounds(), true, scale);
        if (pictures != juce::File())
        {
            pictures.createDirectory();
            const auto file = pictures.getChildFile (juce::String (name) + ".png");
            file.deleteFile();
            juce::FileOutputStream out (file);
            if (out.openedOk()) juce::PNGImageFormat().writeImageToStream (image, out);
        }
        return image;
    };
    auto inPicture = [&] (juce::Component& c) { return (e->getLocalArea (&c, c.getLocalBounds()).toFloat() * scale).toNearestInt(); };
    auto real = [&] (P param) { return p->apvts.getRawParameterValue (paramId (param))->load(); };
    std::function<void (juce::Component&, std::vector<juce::TextButton*>&)> buttonsIn = [&] (juce::Component& c, std::vector<juce::TextButton*>& out)
    {
        if (! c.isVisible()) return;
        if (auto* b = dynamic_cast<juce::TextButton*> (&c)) out.push_back (b);
        for (auto* child : c.getChildren()) buttonsIn (*child, out);
    };
    auto buttonNamed = [&] (const juce::String& text) -> juce::TextButton*
    {
        std::vector<juce::TextButton*> all;
        for (auto* child : e->getChildren()) buttonsIn (*child, all);
        for (auto* b : all) if (b->getButtonText() == text) return b;
        return nullptr;
    };

    // ---- it opens on the simple screen, with the player's sounds beside it
    pump (6);
    check (home.isVisible() && buttonNamed ("Simple") != nullptr && buttonNamed ("Simple")->getToggleState() && buttonNamed ("Advanced") != nullptr && ! buttonNamed ("Advanced")->getToggleState(),
           "it opens on the simple screen; the header switches between Simple and Advanced");
    check (buttonNamed ("MACROS") == nullptr, "there is no macros page any more: this screen is it");
    library.getChildFile ("Regrown").getChildFile ("Bass").createDirectory();   // review copies a tuning session left in the library
    { Patch r; r.name = "Review Copy"; r.category = "Bass"; library.getChildFile ("Regrown").getChildFile ("Bass").getChildFile ("Review Copy.json").replaceWithText (r.toJson()); }
    home.rescanSounds();
    check (home.soundsListed() == 0 && home.soundsListed (true) == 0, "nothing kept yet: Your sounds is empty, says how to fill it, and shows no built-in sounds or review copies");
    shoot ("1 simple - first open");
    home.showBuiltIn (true);
    check (home.soundsListed (true) == 6 && home.soundsListed() == 0, "the built-in sounds are a view of their own, under their kinds (" + juce::String (home.soundsListed (true)) + " here)");
    home.showKind ("Bass");
    check (home.soundsListed (true) == 2, "the Bass button narrows them to the basses (" + juce::String (home.soundsListed (true)) + " here)");
    home.showKind ("");
    pump (2);
    shoot ("1b simple - built-in sounds");
    home.showBuiltIn (false);

    // ---- keep the sound that is playing
    const auto firstName = p->currentPatchName();
    home.keepThisSound();
    pump (4);
    const auto kept = library.getChildFile ("My Sounds").findChildFiles (juce::File::findFiles, false, "*.json");
    check (home.soundsListed() == 1 && home.soundListed (0) == firstName && kept.size() == 1, "Keep this sound puts \"" + firstName + "\" in My sounds, as a file in the library's My Sounds folder");
    home.keepThisSound();
    pump (4);
    check (home.soundsListed() == 1, "kept again without a change, it is not kept twice");

    // ---- 1: pick a kind; 2: five grow
    home.pickKind ("Pad");
    grown();
    check ((int) p->lab().candidates.size() == StacksAudioProcessor::kAiPatchesPerBatch && home.showingResults(), "pick Pad and five new sounds grow in the tree");
    shoot ("2 simple - five pads");
    p->audition (2);
    pump (4);
    const auto heard = p->currentPatchName();
    check (heard == p->lab().candidates[2].name, "a click on a block plays that sound (\"" + heard + "\")");

    // ---- 3: five more like it
    home.growMore();
    grown();
    check (p->lab().history.size() == 1 && (int) p->lab().candidates.size() == StacksAudioProcessor::kAiPatchesPerBatch && p->lab().seedIsPatch && p->lab().seed.name == heard,
           "Grow five more like this grows a second generation from the one that was playing");
    p->audition (0);
    pump (4);
    shoot ("3 simple - a second generation");

    // ---- make it yours: Pluck, Pad, undo
    home.makeItA ("pad");
    pump (2);
    check (real (P::aenv_attack) > 0.4f && real (P::aenv_sustain) > 0.8f && real (P::aenv_release) > 1.2f, "Pad: a slow start, held, a long tail (attack " + juce::String (real (P::aenv_attack), 2) + " s, release " + juce::String (real (P::aenv_release), 2) + " s)");
    home.makeItA ("pluck");
    pump (2);
    check (real (P::aenv_attack) < 0.01f && real (P::aenv_sustain) < 0.05f && real (P::aenv_decay) < 0.5f, "Pluck: a quick start and a short ring, nothing held (decay " + juce::String (real (P::aenv_decay), 2) + " s)");
    p->undo();
    pump (2);
    check (real (P::aenv_sustain) > 0.8f, "one undo takes the pluck back to the pad");

    // ---- the big dials are the real controls
    {
        int bound = 0;
        for (P param : { P::macro1, P::macro2, P::macro3, P::reverb_mix, P::delay_mix, P::master_gain, P::life_speed })
            if (auto* knob = home.dial ((int) param))
            {
                if (auto* q = p->apvts.getParameter (paramId (param))) q->setValueNotifyingHost (q->convertTo0to1 (param == P::life_speed ? 4.0f : param == P::master_gain ? -3.0f : 0.37f));
                pump (1);
                for (auto* child : knob->getChildren())
                    if (auto* slider = dynamic_cast<juce::Slider*> (child))
                        if (std::abs ((float) slider->getValue() - real (param)) < 1.0e-3f) ++bound;
            }
        check (bound == 7, "the six dials (Bright, Movement, Grit, Reverb, Delay, Volume) and Life's Speed each show the real setting (" + juce::String (bound) + " of 7)");
    }

    // ---- a changed sound is kept as a new one, and found again in the list
    home.keepThisSound();
    pump (4);
    check (home.soundsListed() == 2 && home.soundListed (0) != firstName, "a new sound kept goes to the top of the list (\"" + home.soundListed (0) + "\")");
    const auto newest = home.soundListed (0);
    home.pickListedSound (1);
    pump (4);
    check (p->currentPatchName() == firstName && juce::File (p->currentPatchFile()).getFileNameWithoutExtension() == firstName, "a click in the list plays that sound (\"" + firstName + "\")");
    home.pickListedSound (0);
    pump (4);
    check (juce::File (p->currentPatchFile()).getFileNameWithoutExtension() == newest && home.showingResults(), "and the one grown comes back with its family tree");
    home.showBuiltIn (true);
    home.pickListedSound (0, true);
    pump (4);
    check (juce::File (p->currentPatchFile()).isAChildOf (library.getChildFile ("Factory")), "a built-in sound plays from the list (\"" + p->currentPatchName() + "\")");
    home.keepThisSound();
    pump (4);
    check (home.soundsListed() == 3, "and can be kept as one of the player's own");

    // ---- Life on this screen: what it moves shows in green here too
    if (auto* q = p->apvts.getParameter ("life")) q->setValueNotifyingHost (q->convertTo0to1 (5.0f));
    pump (25);
    auto plain = shoot ("4 simple - life on");
    auto* reverb = home.dial ((int) P::reverb_mix);
    auto* bright = home.dial ((int) P::macro1);
    check (reverb != nullptr && bright != nullptr && lifePixels (plain, inPicture (*reverb)) == 0, "Life leaves the Reverb dial alone unless it is given to it: no green");
    p->setLifeMoves ((int) P::reverb_mix, true);
    pump (25);
    auto given = shoot ("5 simple - reverb given to life");
    check (reverb != nullptr && bright != nullptr && lifePixels (given, inPicture (*reverb)) >= 12 && lifePixels (given, inPicture (*bright)) == 0, "given to Life (a right-click), the Reverb dial shows green here as on the advanced screen");
    p->resetLifeKnobs();
    if (auto* q = p->apvts.getParameter ("life")) q->setValueNotifyingHost (0.0f);
    pump (30);

    // ---- across to the advanced screen and back: the same sound
    const auto before = p->currentPatchName();
    e->showSynth (-1);
    pump (6);
    shoot ("6 advanced");
    check (! home.isVisible() && buttonNamed ("Advanced") != nullptr && buttonNamed ("Advanced")->getToggleState() && p->currentPatchName() == before, "Advanced shows every knob of the same sound");
    {
        ModulatorsPanel* mods = nullptr;
        std::function<void (juce::Component&)> findPanel = [&] (juce::Component& c) { if (auto* m = dynamic_cast<ModulatorsPanel*> (&c)) { mods = m; return; } for (auto* child : c.getChildren()) if (mods == nullptr) findPanel (*child); };
        findPanel (*e);
        bool macroKnob = false;
        if (mods != nullptr)
        {
            mods->showSource (SrcMacro1 + 3);   // Space: not one of the simple screen's dials
            pump (2);
            std::function<void (juce::Component&)> findKnob = [&] (juce::Component& c)
            {
                if (auto* k = dynamic_cast<ParamKnob*> (&c)) { if (k->parameterIndex() == (int) P::macro4 && k->isVisible() && ! k->getBounds().isEmpty()) macroKnob = true; return; }
                for (auto* child : c.getChildren()) findKnob (*child);
            };
            findKnob (*mods);
        }
        check (macroKnob, "every macro's knob is still within reach there: picked under MORE in the modulators, it sits beside its wiring");
        shoot ("7 advanced - a macro under MORE");
    }
    e->showSimple();
    pump (6);
    check (home.isVisible() && p->currentPatchName() == before, "and Simple brings the same sound back");

    editor.reset();
    p.reset();
    std::printf ("%s\n", failures == 0 ? "SIMPLE CHECK PASSED" : "SIMPLE CHECK FAILED");
    return failures == 0 ? 0 : 1;
}

// The wave display has to move like something growing, not tick like a machine. A table Life is
// reshaping is drawn 60 times a second with every point easing toward where the table is; before, it
// jumped there 12 times a second. This plays a patch with Life on and compares the two: how far the
// drawn wave moves in one frame, and what a frame costs.
//   StacksUiKit --wave-motion [patch.json] [level 5] [seconds 60]
static int waveMotion (const juce::File& file, int level, int seconds)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
    const double sr = 48000.0;
    const int block = 160;   // five blocks to a frame at 60 a second
    auto p = std::make_unique<StacksAudioProcessor>();
    p->setNonRealtime (true);
    p->prepareToPlay (sr, block);
    p->seedLife (4242);
    if (file.existsAsFile()) { if (const auto patch = Patch::fromJson (file.loadFileAsString())) p->applyPatch (*patch); }
    if (auto* param = p->apvts.getParameter ("life")) param->setValueNotifyingHost (param->convertTo0to1 ((float) level));

    StacksLookAndFeel lnf;
    juce::LookAndFeel::setDefaultLookAndFeel (&lnf);
    {
        WaveDisplay fluid (*p, 0, colours::rowSound), stepped (*p, 0, colours::rowSound);
        fluid.setSize (236, 52); stepped.setSize (236, 52);
        juce::AudioBuffer<float> buffer (2, block);
        const int chord[3] = { 48, 55, 64 };
        std::vector<float> perFrame, perTick, steppedPerFrame;
        double advanceMs = 0.0;
        int paintsBefore = 0, busiest = 0, inThisSecond = 0;
        const int frames = seconds * 60, warmUp = 15 * 60;   // the journey has to be under way before anything is counted
        for (int f = 0; f < frames + warmUp; ++f)
        {
            for (int b = 0; b < 5; ++b)
            {
                juce::MidiBuffer midi;
                const int at = f * 5 + b, bar = 4 * 300;   // a chord every four seconds, held three and a half
                if (at % bar == 0) for (int n : chord) midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
                if (at % bar == bar - 150) for (int n : chord) midi.addEvent (juce::MidiMessage::noteOff (1, n), 0);
                buffer.clear();
                p->processBlock (buffer, midi);
            }
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            const float moved = fluid.advance (1.0f / 60.0f);
            advanceMs += juce::Time::getMillisecondCounterHiRes() - t0;
            float jump = 0.0f;
            if (f % 5 == 0) jump = stepped.advance (0.0f);   // the display as it was: all the way, 12 times a second
            if (f == warmUp) paintsBefore = inThisSecond = fluid.paintsAsked();
            if (f > warmUp && (f - warmUp) % 60 == 0) { busiest = juce::jmax (busiest, fluid.paintsAsked() - inThisSecond); inThisSecond = fluid.paintsAsked(); }
            if (f >= warmUp)
            {
                perFrame.push_back (moved);
                steppedPerFrame.push_back (jump);
                if (f % 5 == 0) perTick.push_back (jump);
            }
        }
        auto stats = [] (std::vector<float> v, float& mean, float& p99, float& top)
        {
            std::sort (v.begin(), v.end());
            double sum = 0.0; for (float x : v) sum += x;
            mean = v.empty() ? 0.0f : (float) (sum / (double) v.size());
            p99 = v.empty() ? 0.0f : v[(size_t) ((double) (v.size() - 1) * 0.99)];
            top = v.empty() ? 0.0f : v.back();
        };
        // how evenly it moves: the largest frame against the typical one. A display that jumps every fifth frame is all peaks.
        auto unevenness = [] (const std::vector<float>& v)
        {
            double sum = 0.0, sq = 0.0; for (float x : v) { sum += x; sq += (double) x * x; }
            const double mean = sum / (double) juce::jmax ((size_t) 1, v.size());
            return mean > 0.0 ? std::sqrt (juce::jmax (0.0, sq / (double) v.size() - mean * mean)) / mean : 0.0;
        };
        float fm = 0, f99 = 0, ft = 0, tm = 0, t99 = 0, tt = 0;
        stats (perFrame, fm, f99, ft);
        stats (perTick, tm, t99, tt);
        // one frame's paint, at the size and the 2x scale of a Retina screen
        // (drawn the way the plug-in's window is drawn on a Mac: by the system's own renderer)
        juce::Image image (juce::Image::ARGB, 472, 104, true, juce::NativeImageType());
        const double p0 = juce::Time::getMillisecondCounterHiRes();
        for (int i = 0; i < 200; ++i)
        {
            juce::Graphics g (image);
            g.addTransform (juce::AffineTransform::scale (2.0f));
            fluid.paint (g);
        }
        const double paintMs = (juce::Time::getMillisecondCounterHiRes() - p0) / 200.0;
        std::printf ("Life %d, %d seconds counted, %s\n", level, seconds, file.existsAsFile() ? file.getFileName().toRawUTF8() : "a new sound");
        std::printf ("  how far the drawn wave moves at once, as a share of its height:\n");
        std::printf ("    before (jumps 12 times a second):  typical %.2f%%, 99 in 100 under %.2f%%, the largest %.2f%%\n", 100.0 * tm, 100.0 * t99, 100.0 * tt);
        std::printf ("    now (eases 60 times a second):     typical %.2f%%, 99 in 100 under %.2f%%, the largest %.2f%%\n", 100.0 * fm, 100.0 * f99, 100.0 * ft);
        std::printf ("  how unevenly it moves from frame to frame (0 = perfectly even): before %.2f, now %.2f\n", unevenness (steppedPerFrame), unevenness (perFrame));
        const double workMs = advanceMs / (double) (frames + warmUp);
        const double paintsASecond = (double) (fluid.paintsAsked() - paintsBefore) / (double) seconds;
        const double typicalCore = 3.0 * (60.0 * workMs + paintsASecond * paintMs) / 10.0, worstCore = 3.0 * 60.0 * (workMs + paintMs) / 10.0;
        std::printf ("  a step costs %.3f ms to work out, 60 times a second; a paint costs %.3f ms, and it asked for %.1f a second (%d in its busiest second)\n",
                     workMs, paintMs, paintsASecond, busiest);
        std::printf ("  for the three displays that is %.1f%% of one core as played here, %.1f%% if every refresh were painted\n", typicalCore, worstCore);
        check (fluid.shownAlive(), "the display is drawing what Life has made of the table");
        check (tt > 0.0f && ft < 0.5f * tt && f99 < 0.5f * t99, "the largest move in one frame, and 99 in 100 of them, are less than half the old display's jumps");
        check (unevenness (perFrame) < 0.5 * unevenness (steppedPerFrame), "it moves less than half as unevenly from frame to frame");
        check (typicalCore < 6.0 && worstCore < 12.0, "three displays take under 6% of one core as played here, and under 12% painted on every refresh");
    }
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    std::printf ("%s\n", failures == 0 ? "WAVE MOTION CHECK PASSED" : "WAVE MOTION CHECK FAILED");
    return failures == 0 ? 0 : 1;
}

// The keys and the sound stay together: a key is drawn down exactly when the engine has it down, whatever
// played it; no press is ever lost between the screen and the engine; no note goes on sounding once its key
// is up; and keys that are down keep sounding through a new sound or the arpeggiator switching.
static int keysCheck()
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: a new copy of Cuttlefish sets up its library\n");
        return 2;
    }
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
    std::printf ("Keys check\n");
    auto p = std::make_unique<StacksAudioProcessor>();
    p->prepareToPlay (48000.0, 512);
    Patch plain;   // a plain saw with a short release
    plain.set (P::aenv_attack, 0.005f); plain.set (P::aenv_sustain, 1.0f); plain.set (P::aenv_release, 0.05f);
    plain.set (P::reverb_mix, 0.0f); plain.set (P::delay_mix, 0.0f); plain.set (P::chorus_mix, 0.0f);
    p->applyPatch (plain);
    juce::AudioBuffer<float> buffer (2, 512);
    auto blocks = [&] (int count, std::initializer_list<juce::MidiMessage> first = {})
    {
        float peak = 0.0f;
        for (int b = 0; b < count; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0) for (const auto& m : first) midi.addEvent (m, 0);
            buffer.clear();
            p->processBlock (buffer, midi);
            if (b == count - 1) peak = buffer.getMagnitude (0, 512);
        }
        return peak;
    };
    blocks (8);

    // from the host
    blocks (4, { juce::MidiMessage::noteOn (1, 60, 0.8f) });
    check (p->keyIsDown (60) && p->voiceSounding (60, true), "a note from the host: its key is down on screen and it sounds");
    blocks (4, { juce::MidiMessage::noteOff (1, 60) });
    check (! p->keyIsDown (60) && ! p->voiceSounding (60, true), "let go: the key is up and nothing holds the note");

    // from the screen (the mouse, the computer keyboard)
    p->keyboardState.noteOn (1, 62, 0.85f);
    check (! p->keyIsDown (62), "a key clicked on screen is not drawn down before the engine has it");
    const float heard = blocks (4);
    check (p->keyIsDown (62) && p->voiceSounding (62, true) && heard > 0.001f, "one block later it is down, and it sounds");
    p->keyboardState.noteOff (1, 62, 0.0f);
    blocks (4);
    check (! p->keyIsDown (62) && ! p->voiceSounding (62, true), "let go on screen: up, and nothing holds the note");

    // nothing is lost while the audio stalls: a key let go, then more than half a second, then another key
    p->keyboardState.noteOn (1, 64, 0.85f);
    blocks (4);
    p->keyboardState.noteOff (1, 64, 0.0f);
    juce::Thread::sleep (650);
    p->keyboardState.noteOn (1, 67, 0.85f);
    blocks (40);
    check (! p->keyIsDown (64) && ! p->voiceSounding (64), "audio stalled for 650 ms between letting one key go and pressing the next: the first note is not left sounding");
    check (p->keyIsDown (67) && p->voiceSounding (67, true), "and the second key is down and sounding");
    p->keyboardState.noteOff (1, 67, 0.0f);
    blocks (40);
    check (! p->keyIsDown (67) && ! p->voiceSounding (67), "then that one too is let go");

    // played while the audio was not running at all, then let go before it came back: no burst of old notes
    for (int n : { 70, 72, 74 }) { p->keyboardState.noteOn (1, n, 0.85f); p->keyboardState.noteOff (1, n, 0.0f); }
    p->keyboardState.noteOn (1, 76, 0.85f);
    juce::Thread::sleep (450);
    blocks (2);
    check (! p->voiceSounding (70) && ! p->voiceSounding (72) && ! p->voiceSounding (74) && p->keyIsDown (76) && p->voiceSounding (76, true),
           "keys tapped while no audio ran are not replayed when it returns; the one still held is down and sounds");
    p->keyboardState.noteOff (1, 76, 0.0f);
    blocks (40);

    // a note-off that arrives while its voice is still handing over from the note it was taken from
    for (int n = 30; n < 46; ++n) blocks (1, { juce::MidiMessage::noteOn (1, n, 0.8f) });   // all sixteen voices held
    blocks (1, { juce::MidiMessage::noteOn (1, 90, 0.8f), juce::MidiMessage::noteOff (1, 90) });   // a seventeenth, struck and let go in the same instant
    blocks (200);
    check (! p->voiceSounding (90), "a note struck and let go in the same instant on a voice taken from another note does not go on sounding");
    check (! p->keyIsDown (90), "and its key is up");
    {
        juce::MidiBuffer off;
        for (int n = 30; n < 46; ++n) off.addEvent (juce::MidiMessage::noteOff (1, n), 0);
        buffer.clear(); p->processBlock (buffer, off);
    }
    blocks (60);
    bool anyLeft = false;
    for (int n = 0; n < 128; ++n) anyLeft = anyLeft || p->voiceSounding (n) || p->keyIsDown (n);
    check (! anyLeft, "everything let go: no key down, no voice sounding");

    // a new sound picked while a key is held: the key keeps sounding, with the new sound
    blocks (4, { juce::MidiMessage::noteOn (1, 57, 0.8f) });
    Patch other = plain;
    other.set (P::oscA_wave, (float) juce::jmax (0, waveNames().indexOf ("Pulse")));
    p->applyPatch (other);
    p->hardCut();
    blocks (6);
    check (p->keyIsDown (57) && p->voiceSounding (57, true), "a new sound picked under a held key: the key is still down and sounding");

    // the arpeggiator switched on and off under a held key
    if (auto* arp = p->apvts.getParameter ("arp_mode")) arp->setValueNotifyingHost (arp->convertTo0to1 (1.0f));
    float loudest = 0.0f;
    for (int i = 0; i < 100; ++i) loudest = juce::jmax (loudest, blocks (1));
    check (p->keyIsDown (57) && loudest > 0.001f, "the arpeggiator switched on under it: the key is down and the arpeggio plays it");
    if (auto* arp = p->apvts.getParameter ("arp_mode")) arp->setValueNotifyingHost (0.0f);
    blocks (6);
    check (p->keyIsDown (57) && p->voiceSounding (57, true), "switched off again: the key sounds as itself");
    blocks (4, { juce::MidiMessage::noteOff (1, 57) });
    blocks (60);
    check (! p->keyIsDown (57) && ! p->voiceSounding (57), "let go: up and silent");

    // a preview never lets go of a key the player holds
    blocks (4, { juce::MidiMessage::noteOn (1, 48, 0.8f), juce::MidiMessage::noteOn (1, 60, 0.8f) });
    p->playPreview (other);
    blocks (400);   // the preview's phrase has come and gone
    check (p->voiceSounding (48, true) && p->voiceSounding (60, true) && p->keyIsDown (48) && p->keyIsDown (60), "a preview played and ended over held keys: they are still down and sounding");
    blocks (4, { juce::MidiMessage::noteOff (1, 48), juce::MidiMessage::noteOff (1, 60) });

    std::printf ("%s\n", failures == 0 ? "KEYS CHECK PASSED" : "KEYS CHECK FAILED");
    return failures == 0 ? 0 : 1;
}

// The fixes of the whole-instrument audit that need a whole processor (the engine-side ones are in
// StacksTests): a saved state from the builds that numbered the modulation targets differently, undo
// steps for edits that had none, the library's guard against files that are not sounds, imports that
// share a name, and the lab's bookkeeping.
static int auditCheck()
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first: this check saves sounds, samples and a theme file into the library of the home it is given\n");
        return 2;
    }
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
    const auto library = StacksAudioProcessor::libraryRoot();
    if (library.getChildFile ("My Sounds").exists() || library.getChildFile ("theme.json").exists() || StacksAudioProcessor::samplesDirectory().getChildFile ("Kick.wav").exists())
    {
        std::printf ("the home given has been used before: give this check a fresh empty one\n  %s\n", library.getFullPathName().toRawUTF8());
        return 2;
    }

    const double sr = 48000.0;
    const int block = 512;
    auto p = std::make_unique<StacksAudioProcessor>();
    p->prepareToPlay (sr, block);
    p->seedLife (4242);
    p->setEngine ({ EngineKind::Random, {} });
    auto real = [] (StacksAudioProcessor& of, P param) { return of.apvts.getRawParameterValue (paramId (param))->load(); };
    auto setReal = [] (StacksAudioProcessor& of, P param, float v) { if (auto* q = of.apvts.getParameter (paramId (param))) q->setValueNotifyingHost (q->convertTo0to1 (v)); };
    auto wait = [] (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); };
    auto grown = [&]
    {
        const double deadline = juce::Time::getMillisecondCounterHiRes() + 60.0 * 1000.0;
        bool started = false;
        while (juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            wait (50);
            started = started || p->lab().generating;
            if (started && ! p->lab().generating) break;
        }
        wait (200);
    };
    juce::AudioBuffer<float> buffer (2, block);
    auto play = [&] (int blocks, bool noteOn)
    {
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0 && noteOn) midi.addEvent (juce::MidiMessage::noteOn (1, 57, 0.8f), 0);
            buffer.clear();
            p->processBlock (buffer, midi);
        }
    };

    //------------------------------------------------------------------------------------------
    std::printf ("saved states\n");
    {
        std::function<juce::XmlElement* (juce::XmlElement&, const juce::String&)> paramElement = [&] (juce::XmlElement& e, const juce::String& id) -> juce::XmlElement*
        {
            if (e.hasTagName ("PARAM") && e.getStringAttribute ("id") == id) return &e;
            for (auto* child : e.getChildIterator())
                if (auto* found = paramElement (*child, id)) return found;
            return nullptr;
        };
        std::function<bool (juce::XmlElement&, const juce::String&)> removeParam = [&] (juce::XmlElement& e, const juce::String& id)
        {
            for (auto* child : e.getChildIterator())
            {
                if (child->hasTagName ("PARAM") && child->getStringAttribute ("id") == id) { e.removeChildElement (child, true); return true; }
                if (removeParam (*child, id)) return true;
            }
            return false;
        };
        auto destOf = [&] (StacksAudioProcessor& of, int slot) { return juce::roundToInt (of.apvts.getRawParameterValue (paramId (modDestParam (slot)))->load()); };
        auto asBinary = [] (const juce::XmlElement& xml) { juce::MemoryBlock data; juce::AudioProcessor::copyXmlToBinary (xml, data); return data; };

        const int cutoff = modTargetForParam ((int) P::filter_cutoff), delayMix = modTargetForParam ((int) P::delay_mix);
        const int distDrive = modTargetForParam ((int) P::dist_drive), reverbMix = modTargetForParam ((int) P::reverb_mix);
        const int a = p->addModulation (SrcLfo3, delayMix, 0.4f);
        const int b = p->addModulation (SrcLfo3, cutoff, 0.2f);
        const int c = p->addModulation (SrcLfo4, distDrive, 0.25f);
        const int d = p->addModulation (SrcLfo4, reverbMix, 0.25f);
        setReal (*p, P::life_speed, 5.0f);
        juce::MemoryBlock now;
        p->getStateInformation (now);
        auto xml = juce::AudioProcessor::getXmlFromBinary (now.getData(), (int) now.getSize());
        const bool readable = xml != nullptr && a >= 0 && b >= 0 && c >= 0 && d >= 0 && paramElement (*xml, paramId (modDestParam (a))) != nullptr;
        check (readable && xml->hasAttribute ("targets"), "a saved state says which numbering its connections' targets are in");
        if (readable)
        {
            // as the builds with Life Speed in the middle of the target list saved it: no mark, and
            // every target from Dist Drive on is one higher (Life Speed itself had Dist Drive's number)
            juce::XmlElement between (*xml);
            between.removeAttribute ("targets");
            for (int slot : { a, b, c })
                if (auto* e = paramElement (between, paramId (modDestParam (slot))))
                    e->setAttribute ("value", (double) (destOf (*p, slot) >= distDrive ? destOf (*p, slot) + 1 : destOf (*p, slot)));
            if (auto* e = paramElement (between, paramId (modDestParam (d)))) e->setAttribute ("value", (double) distDrive);   // a connection to Life Speed, which is no target now
            auto q = std::make_unique<StacksAudioProcessor>();
            const auto data = asBinary (between);
            q->setStateInformation (data.getData(), (int) data.getSize());
            check (destOf (*q, a) == delayMix && destOf (*q, c) == distDrive && destOf (*q, b) == cutoff,
                   "a state from those builds comes back with every connection on the knob it was on (Delay Mix " + juce::String (destOf (*q, a)) + ", Dist Drive " + juce::String (destOf (*q, c)) + ", Cutoff " + juce::String (destOf (*q, b)) + ")");
            check (destOf (*q, d) == 0, "and its connection to Life Speed, which is not a target any more, comes back switched off");
            check (std::abs (real (*q, P::life_speed) - 5.0f) < 0.01f, "with the Life Speed it was saved with");

            // as the builds before Life Speed saved it: no mark, no Life Speed, the numbers of today
            juce::XmlElement before (*xml);
            before.removeAttribute ("targets");
            const bool removed = removeParam (before, "life_speed");
            auto r = std::make_unique<StacksAudioProcessor>();
            setReal (*r, P::life_speed, 7.0f);
            const auto old = asBinary (before);
            r->setStateInformation (old.getData(), (int) old.getSize());
            check (removed && destOf (*r, a) == delayMix && destOf (*r, c) == distDrive && destOf (*r, b) == cutoff && destOf (*r, d) == reverbMix,
                   "a state from before Life Speed existed is left exactly as it is");
            check (std::abs (real (*r, P::life_speed) - 1.0f) < 0.01f, "and a knob it does not mention goes to its default (Life Speed 1), not to whatever this copy had");

            // as it is saved now
            auto s = std::make_unique<StacksAudioProcessor>();
            s->setStateInformation (now.getData(), (int) now.getSize());
            check (destOf (*s, a) == delayMix && destOf (*s, c) == distDrive && destOf (*s, d) == reverbMix, "and today's state comes back as saved");
        }
        for (int slot : { a, b, c, d }) if (slot >= 0) p->clearModulation (slot);
        setReal (*p, P::life_speed, 1.0f);
    }

    //------------------------------------------------------------------------------------------
    std::printf ("undo\n");
    std::vector<float> laneA (16, 0.0f), laneB (16, 0.0f);
    laneA[0] = 0.5f; laneB[0] = -0.75f; laneB[3] = 0.25f;
    {
        const auto untouched = p->currentPatch().seqSteps;
        p->pushUndoSnapshot(); p->setSequence (laneA);   // as the step lane does when the mouse comes up
        const auto afterA = p->currentPatch().seqSteps;
        p->pushUndoSnapshot(); p->setSequence (laneB);
        const auto afterB = p->currentPatch().seqSteps;
        p->undo();
        check (afterA != untouched && afterB != afterA && p->currentPatch().seqSteps == afterA, "two strokes in the step lane are two undo steps: one undo takes back the second only");
        p->undo();
        check (p->currentPatch().seqSteps == untouched, "and the next undo takes back the first");

        setReal (*p, P::life, 3.0f);
        play (40, true);
        p->setLifeFrozen (true);
        const bool held = p->lifeFrozen();
        p->undo();
        check (held && ! p->lifeFrozen() && juce::roundToInt (real (*p, P::life)) == 3, "Freeze is an undo step of its own: undo lets the tables move again and changes nothing else");
    }

    //------------------------------------------------------------------------------------------
    std::printf ("keeping a sound\n");
    const auto mine = library.getChildFile ("My Sounds");
    juce::File kept;
    {
        kept = p->savePreset ("Audit Sound", mine, true);
        check (kept.existsAsFile() && ! p->currentIsEdited(), "a sound just kept reads as unchanged");
        p->setLifeFrozen (true);
        check (p->currentIsEdited(), "frozen since then, it reads as changed, so Keep this sound saves it (it used to light the row and write nothing)");
        p->setLifeFrozen (false);
        check (! p->currentIsEdited(), "let go again, it is the kept sound once more");
        p->pushUndoSnapshot(); p->setSequence (laneB);
        check (p->currentIsEdited(), "a change of the step lane alone counts as a change too");
        p->undo();
    }

    //------------------------------------------------------------------------------------------
    std::printf ("the library\n");
    {
        const auto theme = library.getChildFile ("theme.json");
        const juce::String themeText = "{\n  \"accent\": \"#ff8800\",\n  \"life\": \"#6dff8e\"\n}\n";
        theme.replaceWithText (themeText);
        const auto themeOnDisk = theme.loadFileAsString();   // (as written: the line ends are the system's)
        check (! p->loadLibraryPatch (theme), "the theme file does not open as a sound");
        p->toggleFavouriteFile (theme);
        check (themeOnDisk.contains ("#ff8800") && theme.loadFileAsString() == themeOnDisk, "and a click on its heart leaves the file exactly as it was (it used to be written back as an Init sound)");
        const auto stray = mine.getChildFile ("notes.json");
        const juce::String strayText = "{ \"todo\": [\"more bass\"], \"name\": \"not a sound\" }";
        stray.replaceWithText (strayText);
        p->toggleFavouriteFile (stray);
        check (! p->loadLibraryPatch (stray) && stray.loadFileAsString() == strayText, "nor is any other JSON that is not a sound opened or rewritten");
        for (const char* name : { "Samples", "Taste", "skin" }) library.getChildFile (name).createDirectory();
        bool offered = false;
        for (const auto& f : p->libraryFolders()) offered = offered || f.getFileName() == "Samples" || f.getFileName() == "Taste" || f.getFileName() == "skin";
        check (! offered, "the sample, ratings and skin folders are not offered as places to save a sound");
        const auto before = kept.loadFileAsString();
        p->toggleFavouriteFile (kept);
        check (kept.loadFileAsString() != before && p->loadLibraryPatch (kept) && p->currentPatch().favourite, "a sound's heart still flips in its file, and the sound still opens");
        check (StacksAudioProcessor::fileNameFor ("~Lead") == "Lead" && StacksAudioProcessor::fileNameFor (".hidden") == "hidden"
               && StacksAudioProcessor::fileNameFor ("") == "Patch" && StacksAudioProcessor::fileNameFor ("A/B: C?") == "AB C", "a name becomes a file name that stays in its folder: no leading ~ or dot, nothing the system forbids");
        const auto tilde = p->savePreset ("~Lead", mine, true);
        check (tilde.existsAsFile() && tilde.getParentDirectory() == mine && tilde.getFileName() == "Lead.json" && p->currentPatchName() == "~Lead",
               "a sound named \"~Lead\" is saved inside its folder, under its own name (the save used to fail)");
    }

    //------------------------------------------------------------------------------------------
    std::printf ("imports\n");
    {
        auto wav = [] (const juce::File& file, int samples, double hz)   // 16-bit mono, 44.1 kHz
        {
            file.getParentDirectory().createDirectory();
            juce::MemoryOutputStream out;
            const int dataBytes = samples * 2;
            out.write ("RIFF", 4); out.writeInt (36 + dataBytes); out.write ("WAVEfmt ", 8); out.writeInt (16);
            out.writeShort (1); out.writeShort (1); out.writeInt (44100); out.writeInt (44100 * 2); out.writeShort (2); out.writeShort (16);
            out.write ("data", 4); out.writeInt (dataBytes);
            for (int i = 0; i < samples; ++i)
                out.writeShort ((short) juce::roundToInt (12000.0 * std::sin (juce::MathConstants<double>::twoPi * hz * (double) i / 44100.0)));
            file.replaceWithData (out.getData(), out.getDataSize());
        };
        const auto scratch = library.getParentDirectory().getChildFile ("audit packs");
        const auto kickA = scratch.getChildFile ("Pack A").getChildFile ("Kick.wav");
        const auto kickB = scratch.getChildFile ("Pack B").getChildFile ("Kick.wav");
        const auto kickC = scratch.getChildFile ("Pack C").getChildFile ("Kick.wav");
        wav (kickA, 4410, 110.0);
        wav (kickB, 6000, 220.0);   // another length
        wav (kickC, 4410, 330.0);   // the same length as the first, other audio
        const auto store = StacksAudioProcessor::samplesDirectory();
        auto stored = [&] { return store.getChildFile (p->currentPatch().sampleFile); };
        juce::String error;
        const bool first = p->importSample (kickA, error) && p->currentPatch().sampleFile == "Kick.wav" && stored().hasIdenticalContentTo (kickA);
        check (first, "(a first Kick.wav is imported under its own name" + (error.isEmpty() ? juce::String() : ": " + error) + ")");
        const bool second = p->importSample (kickB, error);
        const auto nameB = p->currentPatch().sampleFile;
        check (second && nameB != "Kick.wav" && stored().hasIdenticalContentTo (kickB) && store.getChildFile ("Kick.wav").hasIdenticalContentTo (kickA),
               "another pack's Kick.wav goes in beside it as \"" + nameB + "\": the first one, which earlier sounds name, is untouched");
        const bool third = p->importSample (kickC, error);
        const auto nameC = p->currentPatch().sampleFile;
        check (third && nameC != "Kick.wav" && nameC != nameB && stored().hasIdenticalContentTo (kickC) && store.getChildFile ("Kick.wav").hasIdenticalContentTo (kickA),
               "so does one of exactly the same length (the old audio used to load under the new file's name)");
        const int count = store.getNumberOfChildFiles (juce::File::findFiles, "*.wav");
        const bool again = p->importSample (kickB, error);
        check (again && p->currentPatch().sampleFile == nameB && store.getNumberOfChildFiles (juce::File::findFiles, "*.wav") == count, "the same file imported again is not copied twice");
    }

    //------------------------------------------------------------------------------------------
    std::printf ("the lab\n");
    {
        p->requestNewBatch ("pad", 0.5f, "Pad ideas");
        const bool began = p->lab().generating;
        const auto seedName = p->lab().seed.name;
        const int serial = p->lab().treeSerial;
        p->requestNewBatch ("bass", 0.5f, "Bass ideas");
        check (began && p->lab().generating && p->lab().seed.name == seedName && p->lab().treeSerial == serial,
               "a second request while a batch grows changes nothing (it used to wipe the tree the batch was filling)");
        grown();
        check ((int) p->lab().candidates.size() == StacksAudioProcessor::kAiPatchesPerBatch && p->lab().generation == 1, "and that batch arrives whole, as generation 1");

        check (p->loadLibraryPatch (kept) && p->currentPatch().favourite && p->currentPatch().filePath == kept.getFullPathName(), "(a hearted sound from the library is loaded)");
        p->requestEvolve ("", 0.3f);
        grown();
        bool fresh = ! p->lab().candidates.empty();
        for (const auto& child : p->lab().candidates) fresh = fresh && child.filePath.isEmpty() && ! child.favourite;
        check (fresh, "the sounds grown from it are new sounds: no file of their own yet (Save does not offer to overwrite the parent) and no heart");

        if (p->lab().candidates.size() >= 2)
        {
            p->audition (0);
            p->audition (1);
            const bool second = p->lab().auditioned == 1;
            p->undo();
            check (second && p->lab().auditioned == 0 && p->currentPatchName() == p->lab().candidates[0].name, "after an undo, the block marked as playing is the one whose sound is loaded again");
        }
        else check (false, "(two blocks to audition)");

        p->requestNewBatch ("keys", 0.5f, "Keys ideas");
        const bool growing = p->lab().generating;
        p->clearLab();
        wait (1500);
        bool savedAsZero = false;
        for (const auto& f : StacksAudioProcessor::historyRoot().findChildFiles (juce::File::findDirectories, false)) savedAsZero = savedAsZero || f.getFileName().startsWith ("Gen 0 ");
        check (growing && p->lab().candidates.empty() && ! p->lab().generating && p->lab().generation == 0 && ! savedAsZero,
               "Start over during a batch: nothing of that batch arrives afterwards, and no \"Gen 0\" folder is saved for it");

        // a family tree of 46 generations, each grown from the one before
        Patch seed; seed.name = "Root";
        juce::Array<juce::var> history;
        auto oneSound = [] (const juce::String& name) { Patch c; c.name = name; juce::Array<juce::var> list; list.add (c.toVar()); return juce::var (list); };
        auto parentsOf = [] (int generation) { juce::Array<juce::var> refs; if (generation >= 0) { juce::Array<juce::var> pair; pair.add (generation); pair.add (0); refs.add (juce::var (pair)); } return juce::var (refs); };
        for (int i = 0; i < 45; ++i)
        {
            auto* h = new juce::DynamicObject();
            h->setProperty ("candidates", oneSound ("G" + juce::String (i)));
            h->setProperty ("seed", seed.toVar());
            h->setProperty ("seedIsPatch", i > 0);
            h->setProperty ("generation", i + 1);
            h->setProperty ("parents", parentsOf (i - 1));
            history.add (juce::var (h));
        }
        auto* tree = new juce::DynamicObject();
        tree->setProperty ("generation", 46);
        tree->setProperty ("auditioned", -1);
        tree->setProperty ("candidates", oneSound ("Newest"));
        tree->setProperty ("seed", seed.toVar());
        tree->setProperty ("seedIsPatch", true);
        tree->setProperty ("parents", parentsOf (44));
        tree->setProperty ("history", history);
        p->loadLabJsonForTools (juce::JSON::toString (juce::var (tree)));
        const bool loaded = (int) p->lab().history.size() == 45 && p->patchAt (44, 0) != nullptr && p->patchAt (44, 0)->name == "G44";
        juce::MemoryBlock saved;
        p->getStateInformation (saved);
        p->clearLab();
        p->setStateInformation (saved.getData(), (int) saved.getSize());
        const auto& lab = p->lab();
        const bool linked = (int) lab.history.size() == 40 && lab.currentParents.size() == 1 && lab.currentParents[0] == std::pair<int, int> (39, 0)
                         && p->patchAt (39, 0) != nullptr && p->patchAt (39, 0)->name == "G44"
                         && lab.history[1].parents.size() == 1 && lab.history[1].parents[0] == std::pair<int, int> (0, 0)
                         && p->patchAt (0, 0) != nullptr && p->patchAt (0, 0)->name == "G5";
        check (loaded && linked, "a family tree longer than the 40 generations a save keeps comes back with every link on its parent (" + juce::String ((int) lab.history.size()) + " generations back"
                                 + (lab.currentParents.empty() ? juce::String() : ", the newest grown from generation " + juce::String (lab.currentParents[0].first)) + ")");
        p->clearLab();
    }

    //------------------------------------------------------------------------------------------
    std::printf ("the engine\n");
    {
        // A per-note LFO shaking the level, and the mod wheel connected to that LFO's Rate.
        Patch tremolo;
        tremolo.name = "Rate check";
        tremolo.set (P::oscA_level, 1.0f); tremolo.set (P::oscB_level, 0.0f); tremolo.set (P::oscC_level, 0.0f);
        tremolo.set (P::reverb_mix, 0.0f); tremolo.set (P::delay_mix, 0.0f); tremolo.set (P::chorus_mix, 0.0f);
        tremolo.set (P::aenv_attack, 0.001f); tremolo.set (P::aenv_sustain, 1.0f); tremolo.set (P::filter_cutoff, 20000.0f);
        tremolo.set (P::lfo1_mode, 1.0f); tremolo.set (P::lfo1_shape, (float) ShapeSine); tremolo.set (P::lfo1_sync, 0.0f); tremolo.set (P::lfo1_rate, 2.0f);
        tremolo.set (modSourceParam (0), (float) SrcLfo1);     tremolo.set (modDestParam (0), (float) TargetAmp);                               tremolo.set (modAmountParam (0), 0.8f);
        tremolo.set (modSourceParam (1), (float) SrcModWheel); tremolo.set (modDestParam (1), (float) modTargetForParam ((int) P::lfo1_rate)); tremolo.set (modAmountParam (1), 0.5f);
        p->applyPatch (tremolo);
        setReal (*p, P::life, 0.0f);
        wait (50);
        // how many times the level swells in two seconds of a held note
        auto swells = [&] (int wheel)
        {
            std::vector<float> level;
            const int blocks = (int) (2.0 * sr / block);
            for (int b = 0; b < blocks + 20; ++b)
            {
                juce::MidiBuffer midi;
                if (b == 0) { midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, wheel), 0); midi.addEvent (juce::MidiMessage::allNotesOff (1), 0); }
                if (b == 20) midi.addEvent (juce::MidiMessage::noteOn (1, 57, 0.8f), 0);   // (after the wheel has arrived and the note before has gone)
                buffer.clear();
                p->processBlock (buffer, midi);
                if (b >= 20)
                    for (int start = 0; start + 128 <= block; start += 128)
                        level.push_back (buffer.getRMSLevel (0, start, 128));
            }
            float lo = 1.0e9f, hi = 0.0f;
            for (size_t i = level.size() / 10; i < level.size(); ++i) { lo = juce::jmin (lo, level[i]); hi = juce::jmax (hi, level[i]); }
            const float up = lo + 0.65f * (hi - lo), down = lo + 0.35f * (hi - lo);
            int count = 0; bool above = false;
            for (size_t i = level.size() / 10; i < level.size(); ++i)
            {
                if (! above && level[i] > up) { above = true; ++count; }
                else if (above && level[i] < down) above = false;
            }
            return hi > 1.0e-4f ? count : -1;
        };
        const int slow = swells (0), fast = swells (127);
        check (slow >= 2 && slow <= 6 && fast >= 2 * slow,
               "a per-note LFO follows what is connected to its Rate: " + juce::String (slow) + " swells in two seconds with the wheel down, " + juce::String (fast) + " with it up (it used to be the same)");
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::controllerEvent (1, 1, 0), 0);
        off.addEvent (juce::MidiMessage::allNotesOff (1), 0);
        buffer.clear();
        p->processBlock (buffer, off);
    }

    //------------------------------------------------------------------------------------------
    std::printf ("the mix\n");
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
        if (auto* e = dynamic_cast<StacksAudioProcessorEditor*> (editor.get()))
        {
            e->setSize (1500, 860);
            auto& home = e->simpleScreen();
            home.pickKind ("Pad");
            grown();
            home.addToMix (0, 0);
            home.addToMix (0, 1);
            const bool two = home.mixCount() == 2;
            home.pickKind ("Bass");
            check (two && home.mixCount() == 0, "two blocks ticked for the mix are not ticked on the next sound's tree (\"Grow five from these 2\" used to stay, over sounds nobody chose)");
            grown();
            home.addToMix (0, 2);
            const bool one = home.mixCount() == 1;
            p->clearLab();
            check (one && home.mixCount() == 0, "nor after Start over");

            // The "..." pop-out of a section: it lives inside the plug-in's own picture, one at a time,
            // and closing the window with it open takes it down cleanly.
            std::printf ("the pop-out\n");
            e->showSynth (-1);
            wait (100);
            const auto dots = juce::String::fromUTF8 ("\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2");
            std::vector<juce::TextButton*> more;
            std::function<void (juce::Component&)> findMore = [&] (juce::Component& c)
            {
                if (! c.isVisible()) return;   // (this window is not on a screen, so "showing" is asked level by level)
                if (auto* b = dynamic_cast<juce::TextButton*> (&c); b != nullptr && b->getButtonText() == dots) more.push_back (b);
                for (auto* child : c.getChildren()) findMore (*child);
            };
            for (auto* child : e->getChildren()) findMore (*child);   // (the window itself is only made visible by a host)
            auto boxes = [&]
            {
                std::vector<juce::CallOutBox*> found;
                std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
                {
                    if (auto* box = dynamic_cast<juce::CallOutBox*> (&c); box != nullptr && box->isVisible()) found.push_back (box);
                    for (auto* child : c.getChildren()) walk (*child);
                };
                walk (*e);
                return found;
            };
            if (more.size() >= 2)
            {
                more[0]->onClick();
                wait (50);
                const auto first = boxes();
                const bool inside = first.size() == 1 && e->isParentOf (first[0]) && first[0]->getParentComponent() != e && first[0]->getNumChildComponents() > 0;
                more[1]->onClick();
                wait (50);
                const auto second = boxes();
                check (inside && second.size() == 1, "a section's \"...\" opens its pop-out inside the plug-in's own picture (scaled and styled with it), and the next one replaces it");
                editor.reset();   // the window closes with the pop-out open
                wait (50);
                check (true, "closing the window with it open takes it down with the window");
            }
            else check (false, "(sections with a \"...\" button are on screen: " + juce::String ((int) more.size()) + ")");
        }
        else check (false, "(the window opens)");
        editor.reset();
    }

    p.reset();
    std::printf ("%s\n", failures == 0 ? "AUDIT CHECK PASSED" : "AUDIT CHECK FAILED");
    return failures == 0 ? 0 : 1;
}

// `--state-check <file>`: a plug-in state saved by any earlier build (the standalone app keeps one in its
// settings file, as "filterState"; a raw state file works too) loaded into this build: every setting it
// holds comes back, and the sound plays.
static int stateCheck (const juce::File& file)
{
    using namespace stacks;
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty())
    {
        std::printf ("set CFFIXED_USER_HOME to an empty folder first\n");
        return 2;
    }
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8()); if (! ok) ++failures; };
    juce::MemoryBlock state;
    if (auto xml = juce::XmlDocument::parse (file))
    {
        for (auto* v : xml->getChildWithTagNameIterator ("VALUE"))
            if (v->getStringAttribute ("name") == "filterState")
                state.fromBase64Encoding (v->getStringAttribute ("val"));
    }
    if (state.getSize() == 0)
        file.loadFileAsData (state);
    check (state.getSize() > 0, "a saved state was found (" + juce::String ((int) state.getSize()) + " bytes)");
    auto saved = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    check (saved != nullptr, "it is a plug-in state this build can read");
    if (saved == nullptr) { std::printf ("STATE CHECK FAILED\n"); return 1; }

    std::map<juce::String, double> values;
    std::function<void (const juce::XmlElement&)> collect = [&] (const juce::XmlElement& e)
    {
        if (e.hasTagName ("PARAM")) values[e.getStringAttribute ("id")] = e.getDoubleAttribute ("value");
        for (auto* c : e.getChildIterator()) collect (*c);
    };
    collect (*saved);
    std::printf ("     root <%s>, %d settings%s\n", saved->getTagName().toRawUTF8(), (int) values.size(), saved->hasAttribute ("targets") ? "" : ", from a build before targets were marked");

    auto p = std::make_unique<StacksAudioProcessor>();
    p->prepareToPlay (48000.0, 512);
    p->setStateInformation (state.getData(), (int) state.getSize());
    int same = 0, differ = 0, unknown = 0;
    for (const auto& [id, v] : values)
    {
        const int index = paramIndexForId (id);
        if (index < 0) { ++unknown; continue; }
        const auto& s = paramSpecs()[(size_t) index];
        const float now = p->apvts.getRawParameterValue (id)->load();
        const float expected = juce::jlimit (s.min, s.kind == ParamKind::Choice ? (float) (s.choices().size() - 1) : s.max, (float) v);
        if (std::abs (now - expected) <= 1.0e-3f * juce::jmax (1.0f, std::abs (expected))) ++same;
        else { ++differ; std::printf ("     %s: saved %g, now %g\n", id.toRawUTF8(), v, (double) now); }
    }
    check (differ == 0 && unknown == 0, juce::String (same) + " settings came back as saved, " + juce::String (differ) + " differ, " + juce::String (unknown) + " unknown to this build");
    int missing = 0;
    for (const auto& sp : paramSpecs())
        if (values.find (sp.id) == values.end())
        {
            ++missing;
            const float now = p->apvts.getRawParameterValue (sp.id)->load();
            if (std::abs (now - sp.def) > 1.0e-3f * juce::jmax (1.0f, std::abs (sp.def))) { std::printf ("     %s (new since): %g, not its default %g\n", sp.id, (double) now, (double) sp.def); ++failures; }
        }
    check (true, juce::String (missing) + " settings added since that build start at their defaults");

    juce::AudioBuffer<float> buffer (2, 512);
    double sum = 0.0; bool finite = true;
    for (int b = 0; b < 200; ++b)
    {
        juce::MidiBuffer midi;
        if (b == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        if (b == 120) midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        buffer.clear();
        p->processBlock (buffer, midi);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < 512; ++i) { const float x = buffer.getSample (c, i); finite = finite && std::isfinite (x); sum += (double) x * x; }
    }
    const double rms = std::sqrt (sum / (200.0 * 512.0 * 2.0));
    check (finite && rms > 1.0e-4, "it plays: a held note is audible and finite (rms " + juce::String (rms, 4) + ")");
    juce::MemoryBlock again;
    p->getStateInformation (again);
    auto q = std::make_unique<StacksAudioProcessor>();
    q->setStateInformation (again.getData(), (int) again.getSize());
    bool round = true;
    for (const auto& sp : paramSpecs()) round = round && std::abs (q->apvts.getRawParameterValue (sp.id)->load() - p->apvts.getRawParameterValue (sp.id)->load()) < 1.0e-4f;
    check (round, "saved again by this build, it comes back the same");
    p.reset(); q.reset();
    std::printf ("%s\n", failures == 0 ? "STATE CHECK PASSED" : "STATE CHECK FAILED");
    return failures == 0 ? 0 : 1;
}

int main (int argc, char** argv)
{
    if (argc < 2 || (argc == 2 && juce::String (argv[1]) != "--smoke" && juce::String (argv[1]) != "--taste-check" && juce::String (argv[1]) != "--freeze-check" && juce::String (argv[1]) != "--keys-check" && juce::String (argv[1]) != "--marker-check" && juce::String (argv[1]) != "--wave-motion" && juce::String (argv[1]) != "--life-speed" && juce::String (argv[1]) != "--rename-check" && juce::String (argv[1]) != "--simple-check" && juce::String (argv[1]) != "--audit-check"))
    {
        std::printf ("usage: StacksUiKit <output directory> [scale] [preset.json]   (screens labeled with skin file names)\n"
                     "       StacksUiKit --export-skin <output directory> [scale]\n"
                     "       StacksUiKit --plain <output directory> [scale]  (screens without the file-name labels)\n"
                     "       StacksUiKit --tree-shot <output directory> [--fake] [--annotate]   (screens with a grown family tree)\n"
                     "       StacksUiKit --smoke                              (first-launch test: grow five pads, play, save)\n"
                     "       StacksUiKit --taste-check                        (a rating is part of the profile at once; needs CFFIXED_USER_HOME set to an empty folder)\n"
                     "       StacksUiKit --freeze-check                       (Life makes new shapes, Freeze holds and restores them; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --keys-check                         (the on-screen keys and the sound stay together; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --marker-check [folder for pictures] (everything Life is moving is drawn in Life's green, and nothing else; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --simple-check [folder for pictures] (the simple screen worked as a player works it; needs CFFIXED_USER_HOME set to an empty folder)\n"
                     "       StacksUiKit --state-check <file>                 (a plug-in state saved by an earlier build, or a standalone app's settings file holding one, loads into this build whole; needs CFFIXED_USER_HOME)\n"
                     "       StacksUiKit --audit-check                        (the fixes of the whole-instrument audit that need a whole processor: saved states, undo, the library, imports, the lab; needs CFFIXED_USER_HOME set to an EMPTY folder)\n"
                     "       StacksUiKit --wave-motion [patch.json] [level] [seconds]                     (how smoothly a wave display follows a table Life is reshaping; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --life-knobs <patch.json> [level] [seconds]                      (where Life takes each of its knobs, and how fast LFO 1 and 2 really ran; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --rename-check                       (the folders a copy called Stacks left are carried over to the new name; needs CFFIXED_USER_HOME set to an EMPTY folder)\n"
                     "       StacksUiKit --life-speed [patch.json] [seconds each] [block]                 (Life Speed in real time: the pace it keeps, what it costs, whether it clicks; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --life-ears <patch.json> [level] [seconds]                       (how far the sound leans to one ear with Life on, with each effect taken out in turn; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --reverb-ears <patch.json>                                       (the reverb's level in each ear, a held note at a time; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --life-probe <patch.json> [level] [seconds] [freeze at second]   (how loud and bright a patch stays with Life on; needs CFFIXED_USER_HOME too)\n"
                     "       StacksUiKit --life-harmonics <patch.json> [level] [seconds] [note]           (where Life takes each harmonic of a held note; needs CFFIXED_USER_HOME too)\n");
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI init;
    if (juce::String (argv[1]) == "--smoke")
        return smokeTest();
    if (juce::String (argv[1]) == "--taste-check")
        return tasteCheck();
    if (juce::String (argv[1]) == "--freeze-check")
        return freezeCheck();
    if (juce::String (argv[1]) == "--keys-check")
        return keysCheck();
    if (juce::String (argv[1]) == "--life-harmonics" && argc > 2)
        return lifeHarmonics (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), argc > 3 ? juce::String (argv[3]).getIntValue() : 5,
                              argc > 4 ? juce::String (argv[4]).getIntValue() : 40, argc > 5 ? juce::String (argv[5]).getIntValue() : 48);
    if (juce::String (argv[1]) == "--marker-check")
        return markerCheck (argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]) : juce::File());
    if (juce::String (argv[1]) == "--simple-check")
        return simpleCheck (argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]) : juce::File());
    if (juce::String (argv[1]) == "--wave-motion")
        return waveMotion (argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]) : juce::File(), argc > 3 ? juce::String (argv[3]).getIntValue() : 5,
                           argc > 4 ? juce::String (argv[4]).getIntValue() : 60);
    if (juce::String (argv[1]) == "--rename-check")
        return renameCheck();
    if (juce::String (argv[1]) == "--audit-check")
        return auditCheck();
    if (juce::String (argv[1]) == "--state-check" && argc > 2)
        return stateCheck (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
    if (juce::String (argv[1]) == "--life-speed")
        return lifeSpeed (argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]) : juce::File(), argc > 3 ? juce::String (argv[3]).getIntValue() : 6,
                          argc > 4 ? juce::String (argv[4]).getIntValue() : 512);
    if (juce::String (argv[1]) == "--reverb-ears" && argc > 2)
        return reverbEars (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
    if (juce::String (argv[1]) == "--life-ears" && argc > 2)
        return lifeEars (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), argc > 3 ? juce::String (argv[3]).getIntValue() : 5,
                         argc > 4 ? juce::String (argv[4]).getIntValue() : 120);
    if (juce::String (argv[1]) == "--life-knobs" && argc > 2)
        return lifeKnobs (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), argc > 3 ? juce::String (argv[3]).getIntValue() : 5,
                          argc > 4 ? juce::String (argv[4]).getIntValue() : 180);
    if (juce::String (argv[1]) == "--life-probe" && argc > 2)
        return lifeProbe (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), argc > 3 ? juce::String (argv[3]).getIntValue() : 5,
                          argc > 4 ? juce::String (argv[4]).getIntValue() : 120, argc > 5 ? juce::String (argv[5]).getIntValue() : 0);
    if (juce::String (argv[1]) == "--tree-shot" && argc > 2)
    {
        // Two batches (a kind, then a mix of two of its sounds), then every screen rendered with the tree in place.
        using namespace stacks;
        const auto out = juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]);
        auto processor = std::make_unique<StacksAudioProcessor>();
        processor->prepareToPlay (48000.0, 512);
        auto wait = [&]
        {
            const double deadline = juce::Time::getMillisecondCounterHiRes() + 15.0 * 60.0 * 1000.0;
            bool started = false;
            while (juce::Time::getMillisecondCounterHiRes() < deadline)
            {
                juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
                started = started || processor->lab().generating;
                if (started && ! processor->lab().generating) break;
            }
        };
        if (argc > 3 && juce::String (argv[3]) == "--fake")
        {
            // Three generations from factory presets, no engine: instant, for layout work.
            const auto repo = juce::File (__FILE__).getParentDirectory().getParentDirectory();
            auto files = repo.getChildFile ("Factory").findChildFiles (juce::File::findFiles, true, "*.json");
            files.sort();
            auto batch = [&] (int from)
            {
                juce::Array<juce::var> arr;
                for (int i = from; i < from + 5 && i < files.size(); ++i)
                    if (auto p = Patch::fromJson (files[i].loadFileAsString())) arr.add (p->toVar());
                return juce::var (arr);
            };
            auto refs = [] (std::initializer_list<std::pair<int, int>> rs)
            {
                juce::Array<juce::var> arr;
                for (const auto& r : rs) { juce::Array<juce::var> pair; pair.add (r.first); pair.add (r.second); arr.add (juce::var (pair)); }
                return juce::var (arr);
            };
            auto gen = [&] (int from, int number, const juce::var& parents, const juce::String& seedName)
            {
                auto* h = new juce::DynamicObject();
                h->setProperty ("candidates", batch (from));
                Patch seed; seed.name = seedName;
                h->setProperty ("seed", seed.toVar());
                h->setProperty ("seedIsPatch", false);
                h->setProperty ("generation", number);
                h->setProperty ("parents", parents);
                return juce::var (h);
            };
            auto* root = new juce::DynamicObject();
            root->setProperty ("generation", 3);
            root->setProperty ("auditioned", 1);
            root->setProperty ("candidates", batch (10));
            Patch seed; seed.name = "Mix";
            root->setProperty ("seed", seed.toVar());
            root->setProperty ("seedIsPatch", false);
            root->setProperty ("parents", refs ({ { 1, 1 }, { 1, 3 } }));
            juce::Array<juce::var> hist;
            hist.add (gen (0, 1, refs ({}), "Pad ideas"));
            hist.add (gen (5, 2, refs ({ { 0, 2 } }), "Grown"));
            root->setProperty ("history", juce::var (hist));
            processor->loadLabJsonForTools (juce::JSON::toString (juce::var (root)));
            std::printf ("fake tree: 3 generations from factory presets\n");
        }
        else
        {
            processor->requestFromKind ("Pad");
            wait();
            std::printf ("batch 1: %d sounds\n", (int) processor->lab().candidates.size());
            if (processor->lab().candidates.size() >= 2)
            {
                processor->requestGrowFrom ({ { 0, 0 }, { 0, 1 } }, 0.8f);
                wait();
                std::printf ("batch 2 (mix of two): %d sounds\n", (int) processor->lab().candidates.size());
            }
        }
        processor->audition (0);
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor->createEditor());
        if (auto* e = dynamic_cast<StacksAudioProcessorEditor*> (editor.get()))
        {
            e->setSize (1500, 860);
            e->showHomeResults();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1500);   // let the blocks drop in
            bool annotate = false;
            for (int i = 3; i < argc; ++i) annotate = annotate || juce::String (argv[i]) == "--annotate";
            e->renderScreens (out, 2.0f, annotate);
            std::printf ("screens written to %s\n", out.getFullPathName().toRawUTF8());
        }
        editor.reset();
        processor.reset();
        return 0;
    }
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const bool plain = juce::String (argv[1]) == "--plain" && argc > 2;   // screens without the file-name labels
    if (juce::String (argv[1]) == "--export-skin" && argc > 2)
    {
        stacks::StacksLookAndFeel lnf;
        Exporter e;
        e.dir = cwd.getChildFile (argv[2]);
        e.k = argc > 3 ? (float) juce::String (argv[3]).getDoubleValue() : 2.0f;
        if (e.k <= 0.0f) e.k = 2.0f;
        e.run (lnf);
        std::printf ("%d skin files written to %s\n", e.written, e.dir.getFullPathName().toRawUTF8());
        return 0;
    }
    const int first = plain ? 2 : 1;
    const auto outDir = cwd.getChildFile (argv[first]);
    const float scale = argc > first + 1 ? (float) juce::String (argv[first + 1]).getDoubleValue() : 2.0f;
    const auto repo = juce::File (__FILE__).getParentDirectory().getParentDirectory();
    const auto preset = argc > first + 2 ? cwd.getChildFile (argv[first + 2]) : repo.getChildFile ("Factory/Pad/Warm Analog.json");

    auto processor = std::make_unique<stacks::StacksAudioProcessor>();
    processor->prepareToPlay (48000.0, 512);
    if (preset.existsAsFile())
        processor->loadLibraryPatch (preset);

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor->createEditor());
    auto* stacksEditor = dynamic_cast<stacks::StacksAudioProcessorEditor*> (editor.get());
    if (stacksEditor == nullptr)
        return 1;
    stacksEditor->setSize (1500, 860);
    stacksEditor->renderScreens (outDir, scale > 0.0f ? scale : 2.0f, ! plain);
    std::printf ("screens written to %s\n", outDir.getFullPathName().toRawUTF8());
    editor.reset();
    processor.reset();
    return 0;
}
