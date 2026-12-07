#include "PluginEditor.h"
#include "Product.h"
#include "Skin.h"

namespace stacks
{

namespace
{
    constexpr int kHeaderHeight = 44;
    constexpr int kKeyboardHeight = 58;
    constexpr int kLabWidth = 392;
    constexpr int kMargin = 6;

    // The tuning rig's pill: how many sounds were rated this session, the last
    // verdict flashing for a moment, and a click that opens the ratings folder.
    class TuningBadge : public juce::Component,
                        public juce::SettableTooltipClient,
                        private juce::Timer
    {
    public:
        explicit TuningBadge (StacksAudioProcessor& p) : processor (p)
        {
            setTooltip ("While a sound plays, press 1 (trash) to 5 (whoa); 3 is fine. Your ratings steer the sounds Cuttlefish makes for you. Click to rate with the mouse, to see what it has learned, or to start over.");
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
            startTimerHz (10);
        }

        void paint (juce::Graphics& g) override
        {
            const auto last = processor.lastRating();
            const double age = juce::Time::getMillisecondCounterHiRes() - last.atMs;
            const bool flash = last.verdict > 0 && age < 1500.0;
            const auto colour = ! flash ? colours::muted : last.verdict <= 2 ? colours::rowFilter : last.verdict >= 4 ? colours::rowMacro : colours::text;
            auto r = getLocalBounds().toFloat();
            g.setColour (colours::card);
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            g.setColour (colour.withAlpha (flash ? 0.9f : 0.5f));
            g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);
            g.setColour (colour);
            g.setFont (StacksLookAndFeel::font (10.0f, true).withExtraKerningFactor (0.08f));
            static const char* const words[] = { "", "TRASH", "MEH", "FINE", "GOOD", "WHOA" };
            const int rated = processor.tasteProfile().rated;
            const auto text = flash ? juce::String (words[juce::jlimit (0, 5, last.verdict)]) + " " + juce::String (last.verdict)
                                    : rated == 0 ? juce::String ("RATE IT 1-5") : juce::String (rated) + " RATED";
            g.drawText (text, getLocalBounds(), juce::Justification::centred, false);
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            // What the ratings have taught this copy, in plain words, and the way back to day one.
            juce::PopupMenu m;
            juce::StringArray sentences;
            for (const auto& part : juce::StringArray::fromTokens (processor.tasteProfile().summary(), ".", ""))
                if (part.trim().isNotEmpty()) sentences.add (part.trim() + ".");
            for (const auto& line : sentences)
                m.addItem (juce::PopupMenu::Item (line).setEnabled (false));
            m.addSeparator();
            // Rating without the keyboard: some hosts keep the number keys for themselves.
            m.addSectionHeader ("Rate the sound that is playing");
            static const char* const labels[] = { "1  Trash", "2  Meh", "3  Fine", "4  Good", "5  Whoa" };
            for (int v = 1; v <= 5; ++v) m.addItem (10 + v, labels[v - 1]);
            m.addSeparator();
            m.addItem (1, "Start over: forget my ratings...", processor.tasteProfile().rated > 0);
            m.addItem (2, "Show the ratings folder");
            juce::Component::SafePointer<TuningBadge> safe (this);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int r)
            {
                if (safe == nullptr) return;
                if (r == 2) { auto folder = StacksAudioProcessor::ratingsFolder(); folder.createDirectory(); folder.revealToUser(); }
                if (r == 1) safe->confirmForget();
                if (r > 10 && r <= 15) safe->processor.rateCurrent (r - 10);
            });
        }

        void confirmForget()
        {
            juce::Component::SafePointer<TuningBadge> safe (this);
            juce::NativeMessageBox::showAsync (juce::MessageBoxOptions()
                                                   .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                                   .withTitle ("Forget your ratings?")
                                                   .withMessage ("Cuttlefish goes back to generating as it did on the first day. Your ratings move to a Forgotten folder in your library, so nothing is lost.")
                                                   .withButton ("Forget")
                                                   .withButton ("Keep")
                                                   .withAssociatedComponent (this),
                                               [safe] (int result) { if (safe != nullptr && result == 0) safe->processor.forgetRatings(); });   // 0 is the first button
        }

    private:
        void timerCallback() override
        {
            const auto last = processor.lastRating();
            const bool flash = last.verdict > 0 && juce::Time::getMillisecondCounterHiRes() - last.atMs < 1500.0;
            if (flash || wasFlashing || shownCount != processor.ratingsThisSession()) repaint();
            wasFlashing = flash;
            shownCount = processor.ratingsThisSession();
        }
        StacksAudioProcessor& processor;
        bool wasFlashing = false;
        int shownCount = -1;
    };
}

// Two chores of the whole window.
//  - After a click anywhere but in a text box, the keys belong to the window again. A clicked button
//    used to keep the keyboard focus, so Return or Enter (transport keys in a host) pressed it once
//    more: Evolve turned into Stop, Undo undid twice. And a name being typed stayed open when the
//    next click was on a dial, with the note keys typing into it.
//  - The undo and redo arrows follow what can be undone. Nothing tells the window when a knob move
//    adds a step, so they are looked at a few times a second.
struct StacksAudioProcessorEditor::Upkeep : public juce::MouseListener,
                                            private juce::Timer
{
    explicit Upkeep (StacksAudioProcessorEditor& e) : editor (e) { startTimerHz (5); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        for (auto* c = e.originalComponent; c != nullptr; c = c->getParentComponent())
            if (dynamic_cast<juce::TextEditor*> (c) != nullptr || c == &editor.keyboard)
                return;   // typing goes on; the on-screen keyboard looks after its own keys
        if (editor.isShowing())
            editor.grabKeyboardFocus();
    }

    void timerCallback() override
    {
        editor.undoButton.setEnabled (editor.synthProcessor.canUndo());
        editor.redoButton.setEnabled (editor.synthProcessor.canRedo());
    }

    StacksAudioProcessorEditor& editor;
};

StacksAudioProcessorEditor::StacksAudioProcessorEditor (StacksAudioProcessor& p)
    : AudioProcessorEditor (&p),
      synthProcessor (p),
      masterKnob (p.apvts, spec (P::master_gain), true),
      scope (p),
      tuner (p),
      synthPanel (p),
      labPanel (p),
      homeView (p),
      keyboard (p.keyboardState),
      lifeButton (p.apvts, true)
{
    skin::load();   // PNG pieces replace the drawn look wherever a file exists (see Design/Skin spec.md)
    setLookAndFeel (&lookAndFeel);

    patchName.setFont (StacksLookAndFeel::font (15.0f, true));
    patchName.setColour (juce::Label::textColourId, colours::text);
    patchName.setEditable (false, true, false);
    patchName.setTooltip ("The sound you're hearing. Double-click to rename it.");
    patchName.onTextChange = [this] { synthProcessor.setCurrentPatchName (patchName.getText()); };
    content.addAndMakeVisible (patchName);

    masterKnob.setAccent (colours::accent);
    content.addAndMakeVisible (masterKnob);
    content.addAndMakeVisible (scope);
    content.addAndMakeVisible (tuner);

    settingsButton.setButtonText (juce::String::fromUTF8 ("\xe2\x9a\x99"));   // gear
    settingsButton.setTooltip ("Settings: calm mode, MPE and microtuning");
    settingsButton.onClick = [this]
    {
        if (settingsWindow != nullptr) { settingsWindow->toFront (true); return; }
        settingsWindow = SettingsPanel::show (synthProcessor, this);
    };
    content.addAndMakeVisible (settingsButton);

    undoButton.setButtonText (juce::String::fromUTF8 ("\xe2\x86\xb6"));   // undo arrow
    undoButton.setTooltip ("Undo (Cmd+Z): back to the sound before the last load, drag, tweak or knob move");
    undoButton.onClick = [this] { synthProcessor.undo(); };
    content.addAndMakeVisible (undoButton);
    redoButton.setButtonText (juce::String::fromUTF8 ("\xe2\x86\xb7"));
    redoButton.setTooltip ("Redo (Shift+Cmd+Z)");
    redoButton.onClick = [this] { synthProcessor.redo(); };
    content.addAndMakeVisible (redoButton);
    {
        tuningBadge = std::make_unique<TuningBadge> (synthProcessor);
        content.addAndMakeVisible (*tuningBadge);
    }
    helpButton.setButtonText ("?");
    helpButton.setTooltip ("Help is on: point at anything to see what it does. Click to turn it off.");
    helpButton.setClickingTogglesState (false);
    helpButton.onClick = [this] { synthProcessor.setHelpTips (! synthProcessor.helpTips()); applyHelpTips(); };
    content.addAndMakeVisible (helpButton);
    content.addAndMakeVisible (lifeButton);
    lifeButton.enableFreeze ([this] { return synthProcessor.lifeFrozen(); }, [this] (bool on) { synthProcessor.setLifeFrozen (on); });
    for (auto* b : { &settingsButton, &undoButton, &redoButton, &helpButton })
    {
        styleAsTab (*b);
        b->getProperties().set ("bright", true);
    }
    applyHelpTips();
    // Keys reach the editor itself (undo/redo shortcuts) and otherwise pass on to
    // the host, so Logic's musical typing keeps working; no child is focused
    // until it is clicked.
    setWantsKeyboardFocus (true);
    setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
    content.addAndMakeVisible (synthPanel);
    content.addAndMakeVisible (labPanel);
    content.addAndMakeVisible (homeView);
    homeView.onOpenSynth = [this] { setHome (false); };
    // Two screens over one sound: Simple is the big picture (kinds of sound, the family tree, a few big
    // dials, Life); Advanced is every knob.
    simpleButton.setTooltip ("Simple: pick a kind of sound, grow it, and shape it with a few big dials");
    advancedButton.setTooltip ("Advanced: the same sound, with every knob");
    simpleButton.onClick = [this] { setHome (true); };
    advancedButton.onClick = [this] { setHome (false); };
    for (auto* b : { &simpleButton, &advancedButton })
    {
        b->setColour (juce::TextButton::buttonOnColourId, colours::accentDim);
        b->setWantsKeyboardFocus (false);
        b->setMouseClickGrabsKeyboardFocus (false);
        content.addAndMakeVisible (*b);
    }
    simpleButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    advancedButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    setHome (true);
    keyboard.showKeysFrom ([this] (int note) { return synthProcessor.keyIsDown (note); });   // a key is drawn down when the engine has it down
    content.addAndMakeVisible (keyboard);

    synthProcessor.labBroadcaster.addChangeListener (this);
    changeListenerCallback (nullptr);
    upkeep = std::make_unique<Upkeep> (*this);
    content.addMouseListener (upkeep.get(), true);   // every click inside the window, whatever it lands on

    content.addChildComponent (tour);   // added last so it sits over everything
    juce::Timer::callAfterDelay (700, [safe = juce::Component::SafePointer<StacksAudioProcessorEditor> (this)]
    {
        if (safe != nullptr) safe->maybeStartTour();
    });

    addAndMakeVisible (content);
    layingOut = true;   // the limits below resize us to the minimum first; that must not be remembered as the user's choice
    setResizable (true, true);
    // No fixed aspect ratio: a host wraps the editor in its own chrome and would fight it.
    // The picture keeps its shape by letterboxing inside whatever size it is given.
    setResizeLimits (juce::roundToInt (kDesignW * 0.6f), juce::roundToInt (kDesignH * 0.6f), juce::roundToInt (kDesignW * 1.5f), juce::roundToInt (kDesignH * 1.5f));
    applyStoredScale();
    layingOut = false;
}

float StacksAudioProcessorEditor::uiScale() const
{
    if (getWidth() <= 0 || getHeight() <= 0) return 1.0f;
    return juce::jmin ((float) getWidth() / (float) kDesignW, (float) getHeight() / (float) kDesignH);
}

// The remembered scale, or one that fits the screen this window is on (a 13 inch
// MacBook gets about 85 percent), in steps of five percent.
void StacksAudioProcessorEditor::applyStoredScale()
{
    float k = synthProcessor.uiScale();
    if (k <= 0.0f)
    {
        auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr
                        ? juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea : juce::Rectangle<int> (1500, 900);
        if (auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds()))
            area = display->userArea;
        k = juce::jmin (1.0f, (float) (area.getHeight() - 160) / (float) kDesignH, (float) (area.getWidth() - 80) / (float) kDesignW);
        k = std::floor (k * 20.0f) / 20.0f;
    }
    k = juce::jlimit (0.6f, 1.5f, k);
    setSize (juce::roundToInt (kDesignW * k), juce::roundToInt (kDesignH * k));
}

StacksAudioProcessorEditor::~StacksAudioProcessorEditor()
{
    if (upkeep != nullptr) content.removeMouseListener (upkeep.get());
    upkeep.reset();
    letGoOfKeys();                    // a key or a mouse button still down on the keyboard: with the window gone nothing would end its note
    settingsWindow.deleteAndZero();   // it talks to the processor; it must not outlive the editor
    synthProcessor.labBroadcaster.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void StacksAudioProcessorEditor::letGoOfKeys()
{
    keyboard.releaseHeld();
    heldRatingKey = 0;
}

// Another window or the host takes the keys (a click outside, Cmd-Tab): the key-up of a note being
// held goes there, so it is let go here.
void StacksAudioProcessorEditor::focusLost (FocusChangeType)                    { if (! hasKeyboardFocus (true)) letGoOfKeys(); }
void StacksAudioProcessorEditor::focusOfChildComponentChanged (FocusChangeType) { if (! hasKeyboardFocus (true)) letGoOfKeys(); }

void StacksAudioProcessorEditor::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (! patchName.isBeingEdited())   // any update used to close the box and throw away what was being typed
        patchName.setText (synthProcessor.currentPatchName(), juce::dontSendNotification);
    undoButton.setEnabled (synthProcessor.canUndo());
    redoButton.setEnabled (synthProcessor.canRedo());
    if (! layingOut)
    {
        const float wanted = synthProcessor.uiScale();
        if (wanted <= 0.0f || std::abs (wanted - (float) getWidth() / (float) kDesignW) > 0.005f)
        {
            layingOut = true;
            applyStoredScale();
            if (wanted <= 0.0f) synthProcessor.setUiScale ((float) getWidth() / (float) kDesignW);   // "fit the screen" settles into a number
            layingOut = false;
        }
    }
}

void StacksAudioProcessorEditor::maybeStartTour()
{
    if (tour.isRunning() || ! isShowing())
        return;
    auto in = [this] (juce::Component& c, juce::Rectangle<int> r) { return std::function<juce::Rectangle<int>()> ([this, &c, r] { return content.getLocalArea (&c, r); }); };
    auto whole = [this] (juce::Component& c) { return std::function<juce::Rectangle<int>()> ([this, &c] { return content.getLocalArea (c.getParentComponent(), c.getBounds()); }); };
    std::vector<TourOverlay::Step> steps;
    juce::String screen;
    if (showingHome && ! synthProcessor.tourSeen ("simple"))
    {
        screen = "simple";
        steps = { { in (homeView, homeView.tourArea ("tiles")), "Start here: pick a kind of sound. Cuttlefish makes five new ones just for you." },
                  { in (homeView, homeView.tourArea ("blocks")), "They grow here. Click a block to hear it, then play the keys." },
                  { in (homeView, homeView.tourArea ("grow")), "Like one? Grow five more like it, as often as you want." },
                  { in (homeView, homeView.tourArea ("dials")), "Turn these to make it yours: brighter, more movement, more reverb or delay, louder." },
                  { in (homeView, homeView.tourArea ("shape")), "Pluck makes every note short. Pad makes it long and soft." },
                  { in (homeView, homeView.tourArea ("life")), "Life keeps the sound changing while you play. Freeze keeps what you find." },
                  { in (homeView, homeView.tourArea ("keep")), "Keep this sound puts it at the top of Your sounds, here every time you come back. The buttons above the list show one kind at a time." },
                  { whole (keyboard), "Play notes here, or use your own MIDI keyboard." },
                  { whole (advancedButton), "Advanced shows every knob of the same sound. Simple always brings you back here." },
                  { [this] { return undoButton.getBounds().getUnion (redoButton.getBounds()); }, "Undo and redo any change." },
                  { whole (helpButton), "? turns on help. With it on, point at anything to see what it does." } };
        if (tuningBadge != nullptr)
            steps.push_back ({ whole (*tuningBadge), "Press 1 (trash) to 5 (whoa) while a sound plays. Your ratings steer the sounds Cuttlefish makes for you; the pill tells you what it has learned." });
    }
    else if (! showingHome && ! synthProcessor.tourSeen ("synth"))
    {
        screen = "synth";
        steps = { { in (synthPanel, synthPanel.tourArea ("tabs")), "All shows every section. Sections hides the ones you don't need; the rest grow to fill the space." },
                  { in (synthPanel, synthPanel.tourArea ("knob")), "Drag a knob up or down. Hover over it to see its value. Right-click it to say whether Life may move it." },
                  { in (labPanel, labPanel.tourArea ("evolve")), "Evolve makes five new sounds from the one you hear now." },
                  { in (labPanel, labPanel.tourArea ("library")), "Library holds every preset and the sounds you save." },
                  { whole (simpleButton), "Simple takes you back to the big picture." } };
    }
    if (screen.isEmpty())
        return;
    synthProcessor.markTourSeen (screen);   // once, even if another instance is open too
    tour.setBounds (content.getLocalBounds());   // the overlay lives in the design-size picture, not in window pixels
    tour.toFront (false);
    tour.start (std::move (steps), {});
}

namespace
{
    // Tab still walks the controls, but when the window comes to the front no
    // child is chosen automatically.
    struct NoAutoFocusTraverser : public juce::KeyboardFocusTraverser
    {
        juce::Component* getDefaultComponent (juce::Component*) override { return nullptr; }
    };
}

std::unique_ptr<juce::ComponentTraverser> StacksAudioProcessorEditor::createKeyboardFocusTraverser()
{
    return std::make_unique<NoAutoFocusTraverser>();
}

bool StacksAudioProcessorEditor::keyPressed (const juce::KeyPress& key)
{
    if (key.getKeyCode() == juce::KeyPress::escapeKey && tour.isRunning()) { tour.finish(); return true; }
    const bool cmd = key.getModifiers().isCommandDown();
    if (cmd && key.getKeyCode() == 'Z' && key.getModifiers().isShiftDown()) { synthProcessor.redo(); return true; }
    if (cmd && key.getKeyCode() == 'Z')  { synthProcessor.undo(); return true; }
    if (cmd && key.getKeyCode() == 'Y')  { synthProcessor.redo(); return true; }
    // The tuning rig: 1 to 5 rate the playing sound (main row or number pad).
    if (! key.getModifiers().isAnyModifierKeyDown())
    {
        const auto text = key.getTextCharacter();
        const int code = key.getKeyCode();
        static const int pads[] = { juce::KeyPress::numberPad1, juce::KeyPress::numberPad2, juce::KeyPress::numberPad3, juce::KeyPress::numberPad4, juce::KeyPress::numberPad5 };
        int verdict = text >= '1' && text <= '5' ? (int) (text - '0') : code >= '1' && code <= '5' ? code - '0' : 0;
        for (int d = 0; d < 5 && verdict == 0; ++d) if (code == pads[d]) verdict = d + 1;
        if (verdict > 0)
        {
            // A held key repeats: that is one rating, not one per repeat. (If its key-up never
            // reached this window, the same key counts again after a pause.)
            const auto now = juce::Time::getMillisecondCounter();
            const bool repeat = heldRatingKey == code && now - heldRatingMs < 2500;
            heldRatingKey = code;
            heldRatingMs = now;
            if (! repeat)
                synthProcessor.rateCurrent (verdict);
            return true;
        }
    }
    // Note keys and Z / X belong to the on-screen keyboard wherever the focus
    // is (a text box that has focus takes its letters first and never gets
    // here). Swallowing them keeps a host from reading them as its own key
    // commands while the player is typing notes.
    if (keyboard.handlesKey (key))
    {
        keyboard.noteKeyPressed (key);
        return true;
    }
    return false;
}

bool StacksAudioProcessorEditor::keyStateChanged (bool isKeyDown)
{
    if (heldRatingKey != 0 && ! juce::KeyPress::isKeyCurrentlyDown (heldRatingKey))
        heldRatingKey = 0;   // the rating key came up: its next press is a new rating
    if (keyboard.hasKeyboardFocus (false))
        return false;   // it handles its own keys
    return keyboard.keyStateChanged (isKeyDown);
}

void StacksAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    g.addTransform (content.getTransform());
    if (skin::has ("background")) skin::drawStretched (g, "background", juce::Rectangle<float> ((float) kDesignW, (float) kDesignH));
    if (skin::has ("header"))     skin::drawStretched (g, "header", headerBounds.toFloat());

    // Header: the wordmark, and a hairline under the whole strip.
    auto h = headerBounds;
    g.setColour (colours::text);
    const auto wordmarkFont = StacksLookAndFeel::font (17.0f, true).withExtraKerningFactor (0.22f);
    g.setFont (wordmarkFont);
    auto logo = h.removeFromLeft (kWordmarkWidth).withTrimmedLeft (10);
    const juce::String wordmark = juce::String (product::name).toUpperCase();
    g.drawText (wordmark, logo, juce::Justification::centredLeft);
    g.setColour (colours::accent);
    g.fillEllipse ((float) logo.getX() + juce::GlyphArrangement::getStringWidth (wordmarkFont, wordmark) + 6.0f, (float) logo.getCentreY() - 1.5f + 4.0f, 4.0f, 4.0f);   // the dot after the name
    if (! skin::has ("header"))
    {
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.fillRect (headerBounds.getX(), headerBounds.getBottom(), headerBounds.getWidth(), 1);
    }
}

void StacksAudioProcessorEditor::resized()
{
    // The window is a scaled picture of the 1500 x 860 design, centred when the host's shape differs.
    const float k = uiScale();
    content.setBounds (0, 0, kDesignW, kDesignH);
    content.setTransform (juce::AffineTransform::scale (k).translated (std::floor (((float) getWidth() - kDesignW * k) * 0.5f),
                                                                       std::floor (((float) getHeight() - kDesignH * k) * 0.5f)));
    // The remembered scale follows the width only: a host that trims a few pixels
    // of height (the standalone's options bar) must not shrink the window a
    // little more on every launch.
    const float remembered = (float) getWidth() / (float) kDesignW;
    if (! layingOut && std::abs (synthProcessor.uiScale() - remembered) > 0.005f && synthProcessor.uiScale() > 0.0f)
    {
        // A dragged corner is remembered, once the size has settled; hosts resize us a few times on the way in.
        juce::Timer::callAfterDelay (900, [safe = juce::Component::SafePointer<StacksAudioProcessorEditor> (this), remembered]
        {
            if (safe == nullptr || safe->layingOut || std::abs ((float) safe->getWidth() / (float) kDesignW - remembered) > 0.005f) return;
            safe->layingOut = true;
            safe->synthProcessor.setUiScale (remembered);
            safe->layingOut = false;
        });
    }
    auto r = juce::Rectangle<int> (kDesignW, kDesignH);

    auto header = r.removeFromTop (kHeaderHeight);
    headerBounds = header;
    header = header.reduced (kMargin, 0);
    masterKnob.setBounds (header.removeFromRight (44).reduced (0, 2));
    header.removeFromRight (2);
    settingsButton.setBounds (header.removeFromRight (28).withSizeKeepingCentre (26, 26));
    redoButton.setBounds (header.removeFromRight (26).withSizeKeepingCentre (24, 26));
    undoButton.setBounds (header.removeFromRight (26).withSizeKeepingCentre (24, 26));
    helpButton.setBounds (header.removeFromRight (26).withSizeKeepingCentre (24, 26));
    header.removeFromRight (10);
    tuner.setBounds (header.removeFromRight (230).reduced (0, 8));
    header.removeFromRight (8);
    lifeButton.setBounds (header.removeFromRight (62 + LifeSwitch::kFreezeWidth).withSizeKeepingCentre (60 + LifeSwitch::kFreezeWidth, 24));
    header.removeFromRight (10);
    header.removeFromLeft (kWordmarkWidth);   // the wordmark, painted
    {
        auto two = header.removeFromLeft (148).withSizeKeepingCentre (146, 24);
        simpleButton.setBounds (two.removeFromLeft (64));
        advancedButton.setBounds (two);
    }
    header.removeFromLeft (8);
    patchName.setBounds (header.removeFromLeft (juce::jmin (360, header.getWidth() / 3)).reduced (0, 8));
    header.removeFromLeft (10);
    if (tuningBadge != nullptr)
    {
        tuningBadge->setBounds (header.removeFromRight (132).withSizeKeepingCentre (128, 22));
        header.removeFromRight (8);
    }
    scope.setBounds (header.reduced (0, 7));

    r.removeFromTop (kMargin);
    r = r.reduced (kMargin, 0);
    keyboard.setBounds (r.removeFromBottom (kKeyboardHeight));
    r.removeFromBottom (kMargin);

    homeView.setBounds (r);
    labPanel.setBounds (r.removeFromRight (kLabWidth));
    r.removeFromRight (kMargin);
    synthPanel.setBounds (r);
    tour.setBounds (content.getLocalBounds());
}

namespace
{
    using Piece = std::pair<juce::String, juce::Rectangle<int>>;

    // Walks the tree for the standard controls; each file name is reported once.
    void collectPieces (juce::Component& root, juce::Component& c, std::vector<Piece>& out, juce::Rectangle<int> header)
    {
        if (! c.isVisible() || c.getWidth() <= 0 || c.getHeight() <= 0) return;   // isShowing() needs a window; the tool has none
        const auto r = root.getLocalArea (&c, c.getLocalBounds());
        auto add = [&] (const juce::String& name)
        {
            for (const auto& p : out) if (p.first == name) return;
            out.emplace_back (name, r);
        };
        if (dynamic_cast<stacks::ParamKnob*> (&c) != nullptr)
            add (header.contains (r.getCentre()) ? "knob-master.png" : "knob.png");
        else if (auto* b = dynamic_cast<juce::TextButton*> (&c))
        {
            if ((bool) b->getProperties()["tab"]) { if (! header.contains (r.getCentre()) && b->getToggleState()) add ("tab-on.png"); }   // a selected page tab, not a header icon
            else if (b->findColour (juce::TextButton::buttonColourId).getPerceivedBrightness() > 0.45f) add ("button-bright.png");
            else add ("button.png");
        }
        else if (dynamic_cast<juce::ToggleButton*> (&c) != nullptr) add ("toggle-on.png");
        else if (dynamic_cast<juce::ComboBox*> (&c) != nullptr) add ("combo.png");
        else if (auto* s = dynamic_cast<juce::Slider*> (&c))
        {
            if (! s->isRotary()) add ("slider-track.png");
        }
        else if (dynamic_cast<juce::TextEditor*> (&c) != nullptr) add ("texteditor.png");
        for (auto* child : c.getChildren())
            collectPieces (root, *child, out, header);
    }
}

// Boxes one example of every skinned piece on screen and writes its file name
// beside it. Labels are placed where they hit neither another label nor a
// boxed piece, trying above, below, right and left in turn.
void StacksAudioProcessorEditor::drawAnnotations (juce::Image& image, float scale)
{
    std::vector<Piece> pieces;
    // The two whole-window surfaces, labelled at a corner: the header strip, and the window background
    // (pointed at the gap above the keyboard, which is plain background on every screen).
    pieces.emplace_back ("header.png", juce::Rectangle<int> (headerBounds.getRight() - 560, headerBounds.getBottom() - 2, 1, 1));
    pieces.emplace_back ("background.png", juce::Rectangle<int> (8, keyboard.getY() - 20, 1, 1));
    jassert (std::abs (uiScale() - 1.0f) < 0.01f);   // the labels are measured in design space; the tool renders at 100 percent
    for (auto* child : content.getChildren())   // not from the editor itself: headless, it reports itself invisible
        collectPieces (content, *child, pieces, headerBounds);
    auto addFrom = [&] (juce::Component& panel, const std::vector<Piece>& list)
    {
        if (! panel.isVisible()) return;
        for (const auto& p : list)
        {
            bool seen = false;
            for (const auto& q : pieces) seen = seen || q.first == p.first;
            if (! seen) pieces.emplace_back (p.first, content.getLocalArea (&panel, p.second));
        }
    };
    addFrom (synthPanel, synthPanel.skinPieces());
    addFrom (labPanel, labPanel.skinPieces());
    addFrom (homeView, homeView.skinPieces());
    pieces.emplace_back ("key-white.png", content.getLocalArea (&keyboard, keyboard.getRectangleForKey (48).toNearestInt()));
    pieces.emplace_back ("key-black.png", content.getLocalArea (&keyboard, keyboard.getRectangleForKey (49).toNearestInt()));

    if (juce::SystemStats::getEnvironmentVariable ("STACKS_DEBUG_PIECES", {}).isNotEmpty())
        for (const auto& p : pieces) std::fprintf (stderr, "piece %s %d,%d %dx%d\n", p.first.toRawUTF8(), p.second.getX(), p.second.getY(), p.second.getWidth(), p.second.getHeight());
    juce::Graphics g (image);
    g.addTransform (juce::AffineTransform::scale (scale));
    const juce::Colour ink (0xffffd166);
    const auto font = StacksLookAndFeel::font (12.0f, true);
    g.setFont (font);

    // Big surfaces get a label only, no box: a box round the whole window says nothing.
    auto labelOnly = [] (const juce::String& n) { return n == "header.png" || n == "lab.png" || n == "background.png"; };
    std::vector<juce::Rectangle<int>> taken;
    for (const auto& p : pieces)
        if (! labelOnly (p.first)) taken.push_back (p.second.expanded (3));

    auto place = [&] (const juce::Rectangle<int>& r, int w) -> juce::Rectangle<int>
    {
        const int h = 18, gap = 6;
        const juce::Rectangle<int> options[] = {
            { r.getX(), r.getY() - h - gap, w, h }, { r.getX(), r.getBottom() + gap, w, h },
            { r.getRight() + gap, r.getCentreY() - h / 2, w, h }, { r.getX() - w - gap, r.getCentreY() - h / 2, w, h },
            { r.getRight() - w, r.getY() - h - gap, w, h }, { r.getRight() - w, r.getBottom() + gap, w, h } };
        const auto screen = content.getLocalBounds().reduced (2);
        for (int push = 0; push < 12; ++push)
            for (auto o : options)
            {
                o = o.translated (0, (o.getY() < r.getY() ? -1 : 1) * push * (h + 2));
                if (! screen.contains (o)) continue;
                bool clear = true;
                for (const auto& t : taken) clear = clear && ! t.intersects (o);
                if (clear) return o;
            }
        return { juce::jlimit (2, kDesignW - w - 2, r.getX()), juce::jlimit (2, kDesignH - h - 2, r.getY() - h - gap), w, h };
    };

    for (const auto& p : pieces)
    {
        auto r = p.second;
        if (r.isEmpty()) continue;
        const bool boxed = ! labelOnly (p.first);
        if (! boxed && r.getWidth() > 1) r = juce::Rectangle<int> (r.getX() + 8, r.getY() + 4, 1, 1);   // point at the surface's top-left
        if (boxed)
        {
            g.setColour (ink);
            g.drawRect (r.expanded (2), 2);
        }
        const int w = (int) font.getStringWidthFloat (p.first) + 12;
        const auto label = boxed ? place (r, w) : juce::Rectangle<int> (juce::jlimit (2, kDesignW - w - 2, r.getX()), r.getY(), w, 18);
        taken.push_back (label.expanded (2));
        // a leader from the label to the nearest point of the piece
        const auto from = label.getConstrainedPoint (r.getCentre()).toFloat();
        const auto to = r.getConstrainedPoint (label.getCentre()).toFloat();
        g.setColour (ink);
        if (boxed && from.getDistanceFrom (to) > 2.0f) g.drawLine ({ from, to }, 1.5f);
        g.setColour (juce::Colours::black.withAlpha (0.88f));
        g.fillRoundedRectangle (label.toFloat(), 4.0f);
        g.setColour (ink);
        g.drawRoundedRectangle (label.toFloat(), 4.0f, 1.0f);
        g.drawText (p.first, label, juce::Justification::centred);
    }
}

void StacksAudioProcessorEditor::renderScreens (const juce::File& directory, float scale, bool annotate)
{
    layingOut = true;                 // tools render the design size, whatever scale the user remembered
    setSize (kDesignW, kDesignH);
    directory.createDirectory();
    int shot = 0;
    auto shoot = [&] (const juce::String& name)
    {
        resized();
        auto image = createComponentSnapshot (getLocalBounds(), true, scale);
        if (annotate) drawAnnotations (image, scale);
        const auto file = directory.getChildFile (juce::String (++shot).paddedLeft ('0', 2) + " " + name + ".png");
        file.deleteFile();
        juce::FileOutputStream out (file);
        if (out.openedOk())
            juce::PNGImageFormat().writeImageToStream (image, out);
    };

    setHome (true);
    shoot ("home");
    setHome (false);
    synthPanel.setView (-1); shoot ("synth - all");
    static const char* rowNames[] = { "sound", "filter", "effects", "modulators" };
    for (int r = 0; r < synthPanel.numRows(); ++r)
    {
        synthPanel.setView (r);
        shoot ("synth - only " + juce::String (r < 4 ? rowNames[r] : "row " + juce::String (r)));   // ALL with one section left on
    }
    if (auto* mods = synthPanel.modulatorsPanel())
    {
        static const char* tabNames[] = { "lfo 1", "lfo 2", "lfo 3", "lfo 4", "mod env", "seq", "sources" };
        synthPanel.setView (synthPanel.numRows() - 1);
        for (int t = 0; t < ModulatorsPanel::kNumTabs; ++t)
        {
            mods->showTab (t);
            shoot ("modulators - " + juce::String (tabNames[t]));
        }
        mods->showTab (0);
    }
    synthPanel.setView (-1);
    labPanel.showView (LabPanel::View::tree);    shoot ("lab - tree");
    labPanel.showView (LabPanel::View::ideas);   shoot ("lab - list");
    labPanel.showView (LabPanel::View::library); shoot ("lab - library");
    labPanel.showView (LabPanel::View::garden);
    setHome (true);
}

void StacksAudioProcessorEditor::setHome (bool home)
{
    showingHome = home;
    homeView.setVisible (home);
    synthPanel.setVisible (! home);
    labPanel.setVisible (! home);
    lifeButton.setVisible (! home);   // Simple has Life, its speed and Freeze in its own panel: one of each on screen
    simpleButton.setToggleState (home, juce::dontSendNotification);
    advancedButton.setToggleState (! home, juce::dontSendNotification);
    resized();
    if (tour.isRunning()) tour.finish();   // a tour belongs to the screen it was started on
    juce::Timer::callAfterDelay (350, [safe = juce::Component::SafePointer<StacksAudioProcessorEditor> (this)]
    {
        if (safe != nullptr) safe->maybeStartTour();
    });
}

} // namespace stacks

namespace stacks {
void StacksAudioProcessorEditor::applyHelpTips()
{
    const bool on = synthProcessor.helpTips();
    helpButton.setToggleState (on, juce::dontSendNotification);
    if (on && tooltips == nullptr) tooltips = std::make_unique<juce::TooltipWindow> (this, 600);
    else if (! on) tooltips.reset();
}
} // namespace stacks
