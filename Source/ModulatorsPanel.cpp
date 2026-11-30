#include "ModulatorsPanel.h"
#include "StacksLookAndFeel.h"

namespace stacks
{

namespace
{
    constexpr int kRowH = 20;

    int sourceForTab (int tab)
    {
        switch (tab)
        {
            case 0: return SrcLfo1;
            case 1: return SrcLfo2;
            case 2: return SrcLfo3;
            case 3: return SrcLfo4;
            case 4: return SrcModEnv;
            case 5: return SrcSeq;
            default: return SrcVelocity;
        }
    }

    const char* tabName (int tab)
    {
        static const char* names[] = { "LFO 1", "LFO 2", "LFO 3", "LFO 4", "MOD ENV", "SEQ", "MORE" };
        return names[juce::jlimit (0, 6, tab)];
    }
}

//==============================================================================
LfoDisplay::LfoDisplay (StacksAudioProcessor& p, int lfoIndex, juce::Colour c)
    : processor (p), lfo (lfoIndex), colour (c)
{
    setMouseCursor (juce::MouseCursor::CrosshairCursor);
    setTooltip ("Click to add a point, drag to move it, double-click to remove. Drawing switches the shape to Custom.");
    startTimerHz (30);
}

LfoDisplay::~LfoDisplay()
{
    stopTimer();
}

juce::Point<float> LfoDisplay::toNorm (juce::Point<float> s) const
{
    const auto r = getLocalBounds().toFloat().reduced (4.0f);
    return { juce::jlimit (0.0f, 1.0f, (s.x - r.getX()) / r.getWidth()),
             juce::jlimit (-1.0f, 1.0f, 1.0f - 2.0f * (s.y - r.getY()) / r.getHeight()) };
}

juce::Point<float> LfoDisplay::toScreen (juce::Point<float> n) const
{
    const auto r = getLocalBounds().toFloat().reduced (4.0f);
    return { r.getX() + n.x * r.getWidth(), r.getY() + (1.0f - n.y) * 0.5f * r.getHeight() };
}

int LfoDisplay::hitPoint (juce::Point<float> s) const
{
    for (int i = 0; i < (int) points.points.size(); ++i)
        if (toScreen (points.points[(size_t) i]).getDistanceFrom (s) < 9.0f)
            return i;
    return -1;
}

void LfoDisplay::beginEditing()
{
    points = processor.lfoPoints (lfo);
    const int shape = (int) processor.apvts.getRawParameterValue (paramId (lfoShapeParam (lfo)))->load();
    if (points.points.empty() || shape != ShapeCustom)
        points = defaultPointsForShape (shape == ShapeRandom ? ShapeSine : shape);
}

void LfoDisplay::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        juce::PopupMenu menu;
        juce::Component::SafePointer<LfoDisplay> safe (this);   // the display is rebuilt with its tab, and the menu can outlive it
        menu.addItem ("Reset to the selected shape", [safe]
        {
            if (safe == nullptr) return;
            safe->processor.pushUndoSnapshot();
            safe->processor.setLfoPoints (safe->lfo, {});
        });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this));
        return;
    }

    processor.pushUndoSnapshot();   // one undo step for the whole stroke
    beginEditing();
    const auto pos = e.position;
    dragIndex = hitPoint (pos);
    if (dragIndex < 0)
    {
        points.points.push_back (toNorm (pos));
        points.sort();
        dragIndex = hitPoint (pos);
    }
    processor.setLfoPoints (lfo, points);
}

void LfoDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (dragIndex < 0 || dragIndex >= (int) points.points.size())
        return;

    auto n = toNorm (e.position);
    auto& pts = points.points;
    // keep x between the neighbours so the order never flips
    const float lo = dragIndex > 0 ? pts[(size_t) dragIndex - 1].x + 0.002f : 0.0f;
    const float hi = dragIndex + 1 < (int) pts.size() ? pts[(size_t) dragIndex + 1].x - 0.002f : 1.0f;
    n.x = juce::jlimit (lo, juce::jmax (lo, hi), n.x);
    pts[(size_t) dragIndex] = n;
    processor.setLfoPoints (lfo, points);
}

void LfoDisplay::mouseUp (const juce::MouseEvent&)
{
    dragIndex = -1;
}

void LfoDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    beginEditing();
    const int hit = hitPoint (e.position);
    if (hit >= 0 && points.points.size() > 2)
    {
        points.points.erase (points.points.begin() + hit);
        processor.setLfoPoints (lfo, points);
    }
}

void LfoDisplay::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    StacksLookAndFeel::drawInset (g, r);

    // grid
    g.setColour (juce::Colours::white.withAlpha (0.05f));
    const auto inner = r.reduced (4.0f);
    for (int i = 1; i < 4; ++i)
        g.drawVerticalLine ((int) (inner.getX() + inner.getWidth() * (float) i / 4.0f), inner.getY(), inner.getBottom());
    g.setColour (juce::Colours::white.withAlpha (0.1f));
    g.drawHorizontalLine ((int) inner.getCentreY(), inner.getX(), inner.getRight());

    // shape - or, while a sound grows, the shape the engine just wrote for this LFO
    const auto& table = processor.lfoTable (lfo);
    const int shape = (int) processor.apvts.getRawParameterValue (paramId (lfoShapeParam (lfo)))->load();
    const int written = (int) processor.writtenOr ((int) lfoShapeParam (lfo), (float) shape);
    const bool previewing = written != shape && written != ShapeCustom && written != ShapeRandom;
    const auto preview = previewing ? defaultPointsForShape (written) : LfoPoints();
    juce::Path path;
    const int steps = 128;
    for (int i = 0; i <= steps; ++i)
    {
        const float x = (float) i / (float) steps;
        const float y = previewing ? preview.at (x) : shape == ShapeRandom ? 0.0f : table.at (x);
        const auto s = toScreen ({ x, y });
        if (i == 0) path.startNewSubPath (s); else path.lineTo (s);
    }
    juce::Path fill (path);
    fill.lineTo (toScreen ({ 1.0f, 0.0f }));
    fill.lineTo (toScreen ({ 0.0f, 0.0f }));
    fill.closeSubPath();
    const auto line = previewing ? colours::accent : colour;
    g.setColour (line.withAlpha (0.12f));
    g.fillPath (fill);
    g.setColour (line);
    g.strokePath (path, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (shape == ShapeRandom)
    {
        g.setColour (colours::muted);
        g.setFont (StacksLookAndFeel::font (10.5f));
        g.drawText ("new value every cycle", inner, juce::Justification::centred);
    }

    // points when custom
    if (shape == ShapeCustom)
    {
        const auto pts = processor.lfoPoints (lfo);
        for (const auto& p : pts.points)
        {
            const auto s = toScreen (p);
            g.setColour (colours::text);
            g.fillEllipse (s.x - 3.0f, s.y - 3.0f, 6.0f, 6.0f);
        }
    }

    // playhead
    if (processor.calmMode()) return;
    const float phase = processor.lfoDisplayPhase (lfo) + processor.apvts.getRawParameterValue (paramId (lfoPhaseParam (lfo)))->load();
    const float px = inner.getX() + (phase - std::floor (phase)) * inner.getWidth();
    g.setColour (colours::text.withAlpha (0.45f));
    g.drawVerticalLine ((int) px, inner.getY(), inner.getBottom());
}

//==============================================================================
//==============================================================================
StepEditor::StepEditor (StacksAudioProcessor& p, juce::Colour c) : processor (p), colour (c)
{
    setTooltip ("The sequencer lane: drag to draw a value per step (up is positive). Steps and Rate set how many play and how fast; Slew glides between them.");
    steps = processor.sequence();
    startTimerHz (20);
}

StepEditor::~StepEditor() { stopTimer(); }

int StepEditor::stepCount() const
{
    return juce::jlimit (2, StacksAudioProcessor::kSeqMaxSteps, (int) processor.apvts.getRawParameterValue (paramId (P::seq_steps))->load());
}

void StepEditor::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    g.setColour (colours::background);
    g.fillRoundedRectangle (r, 4.0f);
    if (! dirty) steps = processor.sequence();
    const int count = stepCount();
    const int playing = processor.sequencerStep();
    const float w = r.getWidth() / (float) count;
    const float mid = r.getCentreY();
    g.setColour (colours::muted.withAlpha (0.3f));
    g.drawHorizontalLine ((int) mid, r.getX(), r.getRight());
    for (int i = 0; i < count; ++i)
    {
        const float v = i < (int) steps.size() ? steps[(size_t) i] : 0.0f;
        const float x = r.getX() + (float) i * w;
        const float h = std::abs (v) * (r.getHeight() * 0.5f - 3.0f);
        juce::Rectangle<float> bar (x + 2.0f, v >= 0.0f ? mid - h : mid, w - 4.0f, juce::jmax (2.0f, h));
        g.setColour (i == playing ? colour : colour.withAlpha (0.55f));
        g.fillRoundedRectangle (bar, 2.0f);
        if (i == playing)
        {
            g.setColour (colour.withAlpha (0.12f));
            g.fillRect (x, r.getY(), w, r.getHeight());
        }
    }
}

void StepEditor::edit (const juce::MouseEvent& e)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    const int count = stepCount();
    const int i = juce::jlimit (0, count - 1, (int) ((e.position.x - r.getX()) / (r.getWidth() / (float) count)));
    const float v = juce::jlimit (-1.0f, 1.0f, (r.getCentreY() - e.position.y) / (r.getHeight() * 0.5f - 3.0f));
    if (steps.size() < (size_t) StacksAudioProcessor::kSeqMaxSteps) steps.resize ((size_t) StacksAudioProcessor::kSeqMaxSteps, 0.0f);
    steps[(size_t) i] = std::abs (v) < 0.06f ? 0.0f : v;
    dirty = true;
    repaint();
}

void StepEditor::mouseUp (const juce::MouseEvent&)
{
    if (dirty)
    {
        processor.pushUndoSnapshot();   // the lane as it was before this stroke
        processor.setSequence (steps);
        dirty = false;
    }
}

ModulatorsPanel::ModulatorsPanel (StacksAudioProcessor& p) : processor (p)
{
    for (int t = 0; t < kNumTabs; ++t)
    {
        auto& b = tabButtons[t];
        b.setButtonText (tabName (t));
        b.source = sourceForTab (t);
        b.setTooltip (t == TabSources ? "Velocity, key, wheel, aftertouch, random" : t == TabSeq ? "A 16-step lane in time with the host. Draw it, then drag the tab onto any knob." : "Click to edit. Drag onto any knob to connect it.");
        styleAsTab (b);
        b.setColour (juce::TextButton::buttonOnColourId, modSourceColour (sourceForTab (t)));
        b.onClick = [this, t] { showTab (t); };
        addAndMakeVisible (b);
    }

    for (int k = 0; k < kNumMacros; ++k)
        sourcePicker.addItem (macroNames()[k] + " (macro)", SrcMacro1 + k);
    sourcePicker.addItem ("Velocity", SrcVelocity);
    sourcePicker.addItem ("Key", SrcKey);
    sourcePicker.addItem ("Mod Wheel", SrcModWheel);
    sourcePicker.addItem ("Aftertouch", SrcAftertouch);
    sourcePicker.addItem ("Slide (MPE, CC74)", SrcSlide);
    sourcePicker.addItem ("Random (per note)", SrcRandom);
    sourcePicker.addItem ("Filter Env", SrcFilterEnv);
    sourcePicker.setSelectedId (SrcVelocity, juce::dontSendNotification);
    sourcePicker.onChange = [this] { if (currentTab == TabSources) showTab (TabSources); else refreshConnections(); };   // a macro brings its knob with it
    addChildComponent (sourcePicker);

    assignButton.setButtonText ("Assign");
    assignButton.setTooltip ("Then click any knob to modulate it (click here again to cancel)");
    assignButton.onClick = [this]
    {
        if (assigningSource >= 0) { if (onAssignCancel) onAssignCancel(); }
        else if (onAssignRequest) onAssignRequest (currentSource());
    };
    addAndMakeVisible (assignButton);

    virtualButton.setButtonText ("Pitch / Amp / Pan");
    virtualButton.setTooltip ("Targets that aren't knobs");
    virtualButton.onClick = [this] { addVirtualTargetMenu(); };
    addAndMakeVisible (virtualButton);

    emptyLabel.setText ("no connections", juce::dontSendNotification);
    emptyLabel.setFont (StacksLookAndFeel::font (10.5f));
    emptyLabel.setColour (juce::Label::textColourId, colours::muted.withAlpha (0.7f));
    emptyLabel.setJustificationType (juce::Justification::centred);
    emptyLabel.setInterceptsMouseClicks (false, false);
    addChildComponent (emptyLabel);

    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (6);
    addAndMakeVisible (viewport);

    processor.labBroadcaster.addChangeListener (this);
    showTab (TabLfo1);
    startTimerHz (30);
}

ModulatorsPanel::~ModulatorsPanel()
{
    stopTimer();
    processor.labBroadcaster.removeChangeListener (this);
}

// Life moves the Rate of LFO 1 and 2 like the knobs of the main panel, and those show where the
// engine has them: so do these. A tempo-synced LFO ignores its Rate, so nothing is shown on it.
void ModulatorsPanel::timerCallback()
{
    refreshEnabled();
    const bool lifeOn = (int) processor.apvts.getRawParameterValue (paramId (P::life))->load() > 0;
    const bool live = ! processor.calmMode() && processor.audioRunning();
    for (auto& c : content)
        if (auto* knob = dynamic_cast<ParamKnob*> (c.get()))
        {
            const bool byLife = lifeOn && knob->isEnabled() && processor.lifeMoves (knob->parameterIndex());
            knob->setMovedByLife (byLife);
            if (byLife && live) knob->setLiveValue (processor.liveValue (knob->parameterIndex()));
            else                knob->clearLiveValue();
        }

    // The tabs of the LFOs whose speed Life is moving carry Life's dot, so it shows whichever tab is open.
    int marked = 0;
    for (int k = 0; k < kNumLfos; ++k)
        if (lifeOn && processor.lifeMoves ((int) lfoRateParam (k)) && (int) processor.apvts.getRawParameterValue (paramId (lfoSyncParam (k)))->load() == 0)
            marked |= 1 << k;
    if (marked != lifeTabs)
    {
        lifeTabs = marked;
        for (int k = 0; k < kNumLfos; ++k)
            tabButtons[k].setTooltip (juce::String ("Click to edit. Drag onto any knob to connect it.") + ((marked >> k) & 1 ? "\nLife is moving this LFO's speed a little (the green dot)." : ""));
        repaint();
    }
}

void ModulatorsPanel::paintOverChildren (juce::Graphics& g)
{
    for (int k = 0; k < kNumLfos; ++k)
        if ((lifeTabs >> k) & 1)
        {
            const auto b = tabButtons[k].getBounds().toFloat();
            const juce::Point<float> at (b.getCentreX() + 25.0f, b.getCentreY() - 4.0f);
            g.setColour (colours::life.withAlpha (0.22f));
            g.fillEllipse (at.x - 5.0f, at.y - 5.0f, 10.0f, 10.0f);
            g.setColour (colours::life);
            g.fillEllipse (at.x - 2.5f, at.y - 2.5f, 5.0f, 5.0f);
        }
}

int ModulatorsPanel::currentSource() const
{
    return currentTab == TabSources ? sourcePicker.getSelectedId() : sourceForTab (currentTab);
}

void ModulatorsPanel::setAssigning (int source)
{
    assigningSource = source;
    const bool on = source >= 0;
    assignButton.setButtonText (on ? "Click a knob..." : "Assign");
    assignButton.setColour (juce::TextButton::buttonColourId, on ? modSourceColour (source) : juce::Colour (0xff23272d));
    assignButton.setColour (juce::TextButton::textColourOffId, on ? juce::Colours::black : colours::text);
}

void ModulatorsPanel::showTab (int tab)
{
    currentTab = tab;
    for (int t = 0; t < kNumTabs; ++t)
        tabButtons[t].setToggleState (t == tab, juce::dontSendNotification);

    content.clear();
    display.reset();
    stepEditor.reset();
    sourcePicker.setVisible (tab == TabSources);

    const auto colour = modSourceColour (currentSource());
    auto& apvts = processor.apvts;

    if (tab <= TabLfo4)
    {
        const int k = tab;
        display = std::make_unique<LfoDisplay> (processor, k, colour);
        addAndMakeVisible (*display);

        auto add = [&] (P param, bool knob)
        {
            const auto& spec = stacks::spec (param);
            std::unique_ptr<juce::Component> c;
            if (knob) { auto kn = std::make_unique<ParamKnob> (apvts, spec); kn->setAccent (colour); c = std::move (kn); }
            else      { c = std::make_unique<ParamChoice> (apvts, spec); }
            addAndMakeVisible (*c);
            content.push_back (std::move (c));
        };
        add (lfoShapeParam (k), false);
        add (lfoSyncParam (k), false);
        add (lfoModeParam (k), false);
        add (lfoRateParam (k), true);
        add (lfoPhaseParam (k), true);
    }
    else if (tab == TabSeq)
    {
        stepEditor = std::make_unique<StepEditor> (processor, colour);
        addAndMakeVisible (*stepEditor);
        auto choice = std::make_unique<ParamChoice> (apvts, stacks::spec (P::seq_rate));
        addAndMakeVisible (*choice);
        content.push_back (std::move (choice));
        for (auto param : { P::seq_steps, P::seq_slew })
        {
            auto kn = std::make_unique<ParamKnob> (apvts, stacks::spec (param));
            kn->setAccent (colour);
            addAndMakeVisible (*kn);
            content.push_back (std::move (kn));
        }
    }
    else if (tab == TabModEnv)
    {
        for (auto param : { P::menv_attack, P::menv_decay, P::menv_sustain, P::menv_release })
        {
            auto kn = std::make_unique<ParamKnob> (apvts, stacks::spec (param));
            kn->setAccent (colour);
            addAndMakeVisible (*kn);
            content.push_back (std::move (kn));
        }
    }
    else if (tab == TabSources && isMacroSource (sourcePicker.getSelectedId()))
    {
        // A macro is a knob as well as a source: here it sits beside what it is wired to. (Four of
        // the six are also the simple screen's big dials.)
        auto kn = std::make_unique<ParamKnob> (apvts, stacks::spec (macroParam (sourcePicker.getSelectedId() - SrcMacro1)));
        kn->setAccent (colour);
        addAndMakeVisible (*kn);
        content.push_back (std::move (kn));
    }

    tabButtons[TabSources].source = sourcePicker.getSelectedId();   // dragging the MORE tab connects the source it shows (it always connected Velocity)
    for (auto& c : content)
        if (auto* knob = dynamic_cast<ParamKnob*> (c.get()))
            wireKnob (*knob);

    refreshConnections();
    refreshEnabled();
    resized();
}

void ModulatorsPanel::addVirtualTargetMenu()
{
    juce::PopupMenu menu;
    const int source = currentSource();
    juce::Component::SafePointer<ModulatorsPanel> safe (this);   // the menu can outlive the panel (a window closed with it open)
    auto connect = [safe, source] (int target, float amount) { return [safe, source, target, amount] { if (safe != nullptr) safe->processor.addModulation (source, target, amount); }; };
    menu.addItem ("Pitch (vibrato, pitch drops)", connect (TargetPitch, 0.05f));
    menu.addItem ("Pitch B (osc B only)",         connect (TargetPitchB, 0.1f));
    menu.addItem ("Amp (tremolo, velocity)",       connect (TargetAmp, 0.5f));
    menu.addItem ("Pan",                           connect (TargetPan, 0.5f));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (virtualButton));
}

// The knobs in here are knobs like any other: a modulator's tab dropped on one connects it, and its
// rings show and edit what moves it. (They used to light up for a drop and then ignore it.)
void ModulatorsPanel::wireKnob (ParamKnob& knob)
{
    knob.onModulatorDropped = [this] (int source, int paramIndex) { processor.addModulation (source, modTargetForParam (paramIndex)); };
    knob.onRingDrag = [this] (int slot, float amount) { processor.setModulationAmount (slot, amount); };
    knob.onRemoveModulation = [this] (int slot) { processor.clearModulation (slot); };
    knob.onShowSource = [safe = juce::Component::SafePointer<ModulatorsPanel> (this)] (int source)
    {
        // later, not now: showing another tab rebuilds the very knob that asked
        juce::MessageManager::callAsync ([safe, source] { if (safe != nullptr) safe->showSource (source); });
    };
}

void ModulatorsPanel::refreshConnections()
{
    const int source = currentSource();

    // The rings on this tab's own knobs.
    for (auto& c : content)
        if (auto* knob = dynamic_cast<ParamKnob*> (c.get()))
        {
            std::vector<KnobModulation> mods;
            for (const auto& m : processor.modulationsOnParam (knob->parameterIndex()))
                mods.push_back ({ m.slot, m.source, m.amount });
            knob->setModulations (std::move (mods));
        }

    // The rows are rebuilt only when the connections themselves have changed. This runs on every
    // update of the lab and on every move of a depth, and rebuilding each time destroyed the depth
    // slider under the mouse: it jumped to the click and then stopped following, with the host left
    // in an open automation gesture.
    std::vector<std::pair<int, int>> wanted;
    for (int slot : processor.modulationsFor (source))
        wanted.emplace_back (slot, (int) processor.apvts.getRawParameterValue (paramId (modDestParam (slot)))->load());
    const bool sameRows = source == rowsSource && wanted == rowsShown;
    rowsSource = source;
    rowsShown = wanted;

    if (! sameRows)
        rows.clear();
    for (int slot : sameRows ? std::vector<int>() : processor.modulationsFor (source))
    {
        auto row = std::make_unique<Row>();
        const int target = (int) processor.apvts.getRawParameterValue (paramId (modDestParam (slot)))->load();
        row->name.setText (modTargetNames()[juce::jlimit (0, modTargetNames().size() - 1, target)], juce::dontSendNotification);
        row->name.setFont (StacksLookAndFeel::font (11.0f));
        row->name.setColour (juce::Label::textColourId, colours::text);
        row->name.setInterceptsMouseClicks (false, false);
        row->depth.setSliderStyle (juce::Slider::LinearHorizontal);
        row->depth.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        row->depth.setPopupDisplayEnabled (true, false, this);
        row->depth.setColour (juce::Slider::trackColourId, modSourceColour (source));
        row->depth.setColour (juce::Slider::thumbColourId, colours::text);
        row->depth.setTooltip ("Depth: drag left/right (negative inverts)");
        row->attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, paramId (modAmountParam (slot)), row->depth);
        row->remove.setButtonText (juce::String::fromUTF8 ("\xc3\x97"));   // ×
        row->remove.setTooltip ("Remove this connection");
        styleAsTab (row->remove);
        row->remove.onClick = [this, slot] { processor.clearModulation (slot); };
        list.addAndMakeVisible (row->name);
        list.addAndMakeVisible (row->depth);
        list.addAndMakeVisible (row->remove);
        rows.push_back (std::move (row));
    }

    for (int t = 0; t < kNumTabs; ++t)
    {
        const int count = (int) processor.modulationsFor (sourceForTab (t)).size();
        tabButtons[t].setButtonText (count > 0 && t != TabSources ? juce::String (tabName (t)) + " " + juce::String (count) : juce::String (tabName (t)));
    }

    resized();
}

void ModulatorsPanel::showSource (int source)
{
    if (source >= SrcLfo1 && source <= SrcLfo4)      showTab (TabLfo1 + (source - SrcLfo1));
    else if (source == SrcModEnv)                    showTab (TabModEnv);
    else if (source == SrcSeq)                       showTab (TabSeq);
    else
    {
        sourcePicker.setSelectedId (source, juce::dontSendNotification);
        showTab (TabSources);
    }
}

void ModulatorsPanel::refreshEnabled()
{
    if (currentTab > TabLfo4 || content.size() < 4)
        return;
    const bool synced = (int) processor.apvts.getRawParameterValue (paramId (lfoSyncParam (currentTab)))->load() != 0;
    if (content[3]->isEnabled() == synced)
        content[3]->setEnabled (! synced);   // content[3] is the Rate knob
}

void ModulatorsPanel::paint (juce::Graphics& g)
{
    juce::ignoreUnused (g);
}

void ModulatorsPanel::resized()
{
    auto r = getLocalBounds();
    auto tabs = r.removeFromTop (20);
    const int tabW = juce::jmin (74, tabs.getWidth() / kNumTabs);
    for (auto& b : tabButtons)
        b.setBounds (tabs.removeFromLeft (tabW));
    r.removeFromTop (4);

    auto right = r.removeFromRight (juce::jmin (236, r.getWidth() / 3));
    r.removeFromRight (8);
    auto body = r;

    const int cell = 62, cellH = juce::jmin (70, body.getHeight());
    if (currentTab <= TabLfo4)
    {
        auto knobsArea = body.removeFromRight (2 * cell);
        body.removeFromRight (4);
        auto combos = body.removeFromRight (92);
        body.removeFromRight (6);
        if (display) display->setBounds (body);
        const int comboH = juce::jmin (36, combos.getHeight() / 3);
        for (int i = 0; i < 3 && i < (int) content.size(); ++i)
            content[(size_t) i]->setBounds (combos.removeFromTop (comboH));
        auto knobRow = knobsArea.withSizeKeepingCentre (knobsArea.getWidth(), cellH);
        for (int i = 3; i < (int) content.size(); ++i)
            content[(size_t) i]->setBounds (knobRow.removeFromLeft (cell));
    }
    else if (currentTab == TabSeq)
    {
        auto knobsArea = body.removeFromRight (2 * cell);
        body.removeFromRight (4);
        auto combos = body.removeFromRight (92);
        body.removeFromRight (6);
        if (stepEditor) stepEditor->setBounds (body);
        if (! content.empty()) content[0]->setBounds (combos.removeFromTop (juce::jmin (36, combos.getHeight())));
        auto knobRow = knobsArea.withSizeKeepingCentre (knobsArea.getWidth(), cellH);
        for (int i = 1; i < (int) content.size(); ++i)
            content[(size_t) i]->setBounds (knobRow.removeFromLeft (cell));
    }
    else if (currentTab == TabModEnv)
    {
        auto knobRow = body.withSizeKeepingCentre (body.getWidth(), cellH);
        for (auto& c : content)
            c->setBounds (knobRow.removeFromLeft (cell));
    }
    else
    {
        sourcePicker.setBounds (body.removeFromTop (22).removeFromLeft (180));
        body.removeFromTop (6);
        if (! content.empty()) content[0]->setBounds (body.removeFromLeft (cell).removeFromTop (cellH));   // the picked macro's knob
    }

    auto buttons = right.removeFromTop (22);
    assignButton.setBounds (buttons.removeFromLeft (juce::jmin (96, buttons.getWidth() / 2)));
    buttons.removeFromLeft (4);
    virtualButton.setBounds (buttons);
    right.removeFromTop (4);
    viewport.setBounds (right);
    emptyLabel.setBounds (right);
    emptyLabel.setVisible (rows.empty());

    const int width = viewport.getWidth() - (viewport.isVerticalScrollBarShown() ? viewport.getScrollBarThickness() : 0);
    list.setSize (juce::jmax (1, width), (int) rows.size() * kRowH);
    int y = 0;
    for (auto& row : rows)
    {
        auto rr = juce::Rectangle<int> (0, y, width, kRowH);
        row->remove.setBounds (rr.removeFromRight (22));
        row->name.setBounds (rr.removeFromLeft (juce::jmin (96, rr.getWidth() / 2)));
        row->depth.setBounds (rr);
        y += kRowH;
    }
}

} // namespace stacks
