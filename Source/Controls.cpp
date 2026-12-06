#include "Controls.h"
#include "PluginProcessor.h"
#include "Life.h"
#include "Skin.h"
#include "StacksLookAndFeel.h"

namespace stacks
{

void loadThemeFile (const juce::File& file)
{
    if (! file.existsAsFile())
        return;
    const auto parsed = juce::JSON::parse (file);   // keep the var alive: the object pointer below borrows from it
    auto* obj = parsed.getDynamicObject();
    if (obj == nullptr)
        return;
    auto pick = [obj] (const char* key, juce::Colour& target)
    {
        if (! obj->hasProperty (key))
            return;
        const auto hex = obj->getProperty (key).toString().trim().removeCharacters ("#");
        if (hex.length() == 6)      target = juce::Colour::fromString ("ff" + hex);
        else if (hex.length() == 8) target = juce::Colour::fromString (hex);
    };
    pick ("background",  colours::background);
    pick ("panel",       colours::panel);
    pick ("card",        colours::card);
    pick ("accent",      colours::accent);
    pick ("accentDim",   colours::accentDim);
    pick ("text",        colours::text);
    pick ("muted",       colours::muted);
    pick ("outline",     colours::outline);
    pick ("rowSound",    colours::rowSound);
    pick ("rowFilter",   colours::rowFilter);
    pick ("rowMovement", colours::rowMovement);
    pick ("life",        colours::life);
    pick ("rowSpace",    colours::rowSpace);
    pick ("rowShape",    colours::rowShape);
    pick ("rowMacro",    colours::rowMacro);
    pick ("rowSample",   colours::rowSample);
}

juce::String colours::rowNameFor (juce::Colour c)
{
    struct Row { juce::Colour colour; const char* name; };
    const Row rows[] = { { rowSound, "sound" }, { rowFilter, "filter" }, { rowMovement, "movement" }, { rowSpace, "space" },
                         { rowShape, "shape" }, { rowMacro, "macro" }, { rowSample, "sample" } };
    for (const auto& r : rows)
        if (r.colour.getARGB() == c.getARGB()) return r.name;
    return {};
}

juce::Colour modSourceColour (int source)
{
    switch (source)
    {
        case SrcLfo1:       return juce::Colour (0xff3fd1c4);
        case SrcLfo2:       return juce::Colour (0xff5c9dff);
        case SrcLfo3:       return juce::Colour (0xffa08cf0);
        case SrcLfo4:       return juce::Colour (0xfff08cc0);
        case SrcFilterEnv:  return juce::Colour (0xffff6f61);
        case SrcModEnv:     return juce::Colour (0xfff5a524);
        case SrcVelocity:   return juce::Colour (0xff8fd18f);
        case SrcKey:        return juce::Colour (0xffc8c86a);
        case SrcModWheel:   return juce::Colour (0xffd9a06a);
        case SrcMacro1: case SrcMacro2: case SrcMacro3: case SrcMacro4: case SrcMacro5: case SrcMacro6:
                            return colours::rowMacro;
        case SrcAftertouch: return juce::Colour (0xffc08cf0);
        case SrcRandom:     return juce::Colour (0xffa0a0a0);
        default:            return colours::muted;
    }
}

juce::String modSourceLabel (int source)
{
    const auto& names = modSourceNames();
    if (source < 0 || source >= names.size()) return "?";
    return isMacroSource (source) ? names[source] + " (macro)" : names[source];
}

void styleAsTab (juce::Button& b)
{
    b.getProperties().set ("tab", true);
    b.setClickingTogglesState (false);
}

//==============================================================================
// Sits on top of the slider and only answers to the mouse within a ring band;
// everywhere else it is transparent, so the knob still turns normally.
class ParamKnob::RingOverlay : public juce::Component
{
public:
    explicit RingOverlay (ParamKnob& k) : knob (k) { setInterceptsMouseClicks (true, false); }

    bool hitTest (int x, int y) override
    {
        return ringAt ({ (float) x, (float) y }) >= 0;
    }

    int ringAt (juce::Point<float> p) const
    {
        if (knob.modulations.empty())
            return -1;
        const auto b = knob.knobBounds();
        const auto local = p + getPosition().toFloat();          // overlay space -> knob space
        const float d = local.getDistanceFrom (b.getCentre());
        for (int i = 0; i < (int) knob.modulations.size(); ++i)
            if (std::abs (d - knob.ringRadiusFor (i)) <= 3.0f)
                return i;
        return -1;
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        active = ringAt (e.position);
        dragged = false;
        if (e.mods.isPopupMenu()) { knob.showModulationMenu(); active = -1; return; }
        if (active >= 0)
        {
            startAmount = knob.modulations[(size_t) active].amount;
            setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (active < 0 || active >= (int) knob.modulations.size() || ! knob.onRingDrag)
            return;
        if (e.getDistanceFromDragStart() > 3) dragged = true;
        if (! dragged) return;
        const float amount = juce::jlimit (-1.0f, 1.0f, startAmount - (float) e.getDistanceFromDragStartY() / 150.0f);
        knob.onRingDrag (knob.modulations[(size_t) active].slot, amount);
    }

    // A plain click on a ring opens that source in the modulators area.
    void mouseUp (const juce::MouseEvent&) override
    {
        if (! dragged && active >= 0 && active < (int) knob.modulations.size() && knob.onShowSource)
            knob.onShowSource (knob.modulations[(size_t) active].source);
        active = -1;
        setMouseCursor (juce::MouseCursor::NormalCursor);
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (ringAt (e.position) >= 0 ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
    }

private:
    ParamKnob& knob;
    int active = -1;
    bool dragged = false;
    float startAmount = 0.0f;
};

//==============================================================================
ParamKnob::ParamKnob (juce::AudioProcessorValueTreeState& apvts, const ParamSpec& spec, bool isCompact)
    : paramIndex (paramIndexForId (spec.id)), compact (isCompact), state (apvts)
{
    label.setText (shortName (spec), juce::dontSendNotification);   // the section says whose it is
    label.setJustificationType (juce::Justification::centred);
    label.setFont (StacksLookAndFeel::font (11.0f));
    label.setColour (juce::Label::textColourId, colours::muted);
    label.setInterceptsMouseClicks (false, false);
    label.setVisible (! compact);
    addChildComponent (label);

    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    baseTip = juce::String (spec.aiHint).upToFirstOccurrenceOf (" (User 1-4", false, false);   // the rest is guidance for the designer, not the player
    slider.setTooltip (baseTip);
    slider.onPopup = [this] { showModulationMenu(); };
    slider.onValueChange = [this] { if (showingValue) updateCaption(); if (! modulations.empty() || movedByLife) repaint(); };
    slider.addMouseListener (this, false);   // enter / exit reach the cell, so the caption can switch to the value
    addAndMakeVisible (slider);

    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, spec.id, slider);

    overlay = std::make_unique<RingOverlay> (*this);
    addAndMakeVisible (*overlay);
    overlay->toFront (false);
}

ParamKnob::~ParamKnob()
{
    stopTimer();
    slider.removeMouseListener (this);
}

juce::Rectangle<float> ParamKnob::knobBounds() const
{
    const auto bounds = slider.getBounds().toFloat().reduced (StacksLookAndFeel::kKnobMargin);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    return juce::Rectangle<float> (2.0f * radius, 2.0f * radius).withCentre (bounds.getCentre());
}

float ParamKnob::ringRadiusFor (int which) const
{
    return knobBounds().getWidth() * 0.5f + 2.0f + 3.0f * (float) which;
}

bool ParamKnob::isInterestedInDragSource (const SourceDetails& details)
{
    return details.description.isInt() && isModulatableParam (paramIndex) && onModulatorDropped != nullptr;   // a knob with nobody to make the connection does not light up for one
}

void ParamKnob::itemDragEnter (const SourceDetails& details)
{
    dragOver = true;
    dragColour = modSourceColour ((int) details.description);
    repaint();
}

void ParamKnob::itemDragExit (const SourceDetails&)
{
    dragOver = false;
    repaint();
}

void ParamKnob::itemDropped (const SourceDetails& details)
{
    dragOver = false;
    repaint();
    if (onModulatorDropped)
        onModulatorDropped ((int) details.description, paramIndex);
}

void ParamKnob::setAccent (juce::Colour c)
{
    slider.setColour (juce::Slider::rotarySliderFillColourId, c);
}

void ParamKnob::setModulations (std::vector<KnobModulation> mods)
{
    modulations = std::move (mods);
    if (modulations.empty()) liveNorm = -1.0f;
    updateTooltip();
    repaint();
}

// The tooltip says what moves this knob, so a ring never has to be guessed at.
void ParamKnob::updateTooltip()
{
    juce::String tip = baseTip;
    if (! modulations.empty())
    {
        juce::StringArray parts;
        for (const auto& m : modulations)
            parts.add (modSourceLabel (m.source) + " " + (m.amount >= 0 ? "+" : "") + juce::String (juce::roundToInt (m.amount * 100)) + "%");
        tip << "\n\nModulated by " << parts.joinIntoString (", ")
            << "\nClick a ring to open its source, drag it to set the depth, right-click the knob for the list.";
    }
    if (movedByLife)
        tip << "\n\nLife is moving this. The green dot is where it is right now; the knob stays where you set it. Right-click to take it from Life.";
    slider.setTooltip (tip);
}

// Right-click: what modulates this knob, each one removable, each one a jump to its source.
void ParamKnob::showModulationMenu()
{
    if (paramIndex < 0) return;
    const juce::String name = captionOverride.isNotEmpty() ? captionOverride : juce::String (spec ((P) paramIndex).name);   // the name this knob wears on its screen
    juce::PopupMenu menu;
    if (modulations.empty())
    {
        if (onModulatorDropped != nullptr)   // a knob on a screen without modulators (the simple one) says nothing about them
        {
            menu.addItem (1, "Nothing modulates " + name, false);
            menu.addItem (2, "To add one: press Assign in MODULATORS and click this knob, or drag an LFO tab here", false);
        }
    }
    else
    {
        menu.addSectionHeader ("Modulates " + name);
        for (int i = 0; i < (int) modulations.size(); ++i)
        {
            const auto& m = modulations[(size_t) i];
            const auto amount = juce::String (m.amount >= 0 ? "+" : "") + juce::String (juce::roundToInt (m.amount * 100)) + "%";
            juce::PopupMenu sub;
            sub.addItem (100 + i, "Open " + modSourceLabel (m.source) + " in MODULATORS");
            sub.addItem (200 + i, "Remove this connection");
            menu.addSubMenu (modSourceLabel (m.source) + "   " + amount, sub, true, nullptr, false, 0);
        }
        if (modulations.size() > 1)
        {
            menu.addSeparator();
            menu.addItem (300, "Remove all modulation on " + name);
        }
    }
    // Which knobs Life moves is the player's to say, here: its usual ones can be taken from it, and any
    // other continuous knob given to it. It holds for every sound.
    if (auto* processor = dynamic_cast<StacksAudioProcessor*> (&state.processor); processor != nullptr && processor->lifeCanMove (paramIndex))
    {
        menu.addSeparator();
        menu.addItem (400, "Life may move " + name, true, processor->lifeMoves (paramIndex));
    }
    // What anyone expects of a knob: an exact value typed in, and the way back to where it started.
    menu.addSeparator();
    menu.addItem (401, "Type a value...");
    menu.addItem (402, "Reset to " + slider.getTextFromValue (slider.getDoubleClickReturnValue()) + "   (or double-click the knob)");
    juce::Component::SafePointer<ParamKnob> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int result)
    {
        if (safe == nullptr || result <= 0) return;
        if (result == 400)
        {
            if (auto* processor = dynamic_cast<StacksAudioProcessor*> (&safe->state.processor))
                processor->setLifeMoves (safe->paramIndex, ! processor->lifeMoves (safe->paramIndex));
            return;
        }
        if (result == 401) { safe->typeValue(); return; }
        if (result == 402) { safe->setValueAsGesture (safe->slider.getDoubleClickReturnValue()); return; }
        auto& mods = safe->modulations;
        if (result >= 300)
        {
            if (safe->onRemoveModulation)
                for (const auto& m : std::vector<KnobModulation> (mods)) safe->onRemoveModulation (m.slot);
        }
        else if (result >= 200 && result - 200 < (int) mods.size())
        {
            if (safe->onRemoveModulation) safe->onRemoveModulation (mods[(size_t) (result - 200)].slot);
        }
        else if (result >= 100 && result - 100 < (int) mods.size())
        {
            if (safe->onShowSource) safe->onShowSource (mods[(size_t) (result - 100)].source);
        }
    });
}

void ParamKnob::setMovedByLife (bool on)
{
    if (movedByLife == on) return;
    movedByLife = on;
    if (! on && modulations.empty()) liveNorm = -1.0f;
    updateCaption();
    updateTooltip();
    repaint();
}

void ParamKnob::setLiveValue (float realValue)
{
    if ((modulations.empty() && ! movedByLife) || paramIndex < 0)
        return;
    const float norm = (float) slider.valueToProportionOfLength (juce::jlimit (slider.getMinimum(), slider.getMaximum(), (double) realValue));
    if (std::abs (norm - liveNorm) > 0.002f)
    {
        liveNorm = norm;
        repaint();
    }
}

void ParamKnob::setAssignMode (bool on, juce::Colour sourceColour)
{
    assignMode = on && isModulatableParam (paramIndex);
    assignColour = sourceColour;
    // JUCE hit-testing always descends into children that accept clicks, so in
    // assign mode the slider must step aside for the cell to get the click.
    slider.setInterceptsMouseClicks (! assignMode, ! assignMode);
    setMouseCursor (assignMode ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);

    // While assigning, the whole cell is one "Assign to <name>" button for
    // accessibility too; otherwise the slider speaks for itself.
    slider.setAccessible (! assignMode);
    setAccessible (assignMode);
    setTitle (assignMode ? "Assign to " + juce::String (spec ((P) paramIndex).name) : juce::String());
    invalidateAccessibilityHandler();
    repaint();
}

void ParamKnob::mouseDown (const juce::MouseEvent&)
{
    if (assignMode && onAssignClick)
        onAssignClick (paramIndex);
}

// The caption reads the value while the mouse is on the knob (and while it is
// being dragged), the name otherwise.
void ParamKnob::mouseEnter (const juce::MouseEvent&)
{
    showingValue = true;
    updateCaption();
}

void ParamKnob::mouseExit (const juce::MouseEvent&)
{
    if (slider.isMouseButtonDown())
        return;
    showingValue = false;
    updateCaption();
}

void ParamKnob::updateCaption()
{
    if (compact || paramIndex < 0)
        return;
    const auto& s = spec ((P) paramIndex);
    juce::Colour colour;
    if (showingValue || flashing)
    {
        auto text = slider.getTextFromValue (flashing && writtenNorm >= 0.0f && ! showingValue ? (double) writtenReal : slider.getValue());
        const juce::String unit (s.unit);
        if (unit.isNotEmpty() && ! text.endsWith (unit) && ! text.endsWithChar ('k') && ! text.endsWith ("ms"))
            text << " " << unit;
        label.setText (text, juce::dontSendNotification);
        colour = flashing ? colours::accent : colours::text;
    }
    else
    {
        label.setText (captionOverride.isNotEmpty() ? captionOverride : shortName (s), juce::dontSendNotification);   // the section says whose it is
        colour = movedByLife ? colours::life : large ? colours::text : colours::muted;   // Life's colour on the name of everything it is moving
    }
    label.setColour (juce::Label::textColourId, isEnabled() ? colour : colour.withAlpha (0.35f));
}

// A tweak moved this knob: its value lights up for a couple of seconds.
void ParamKnob::flash()
{
    flashing = true;
    updateCaption();
    startTimer (2200);
}

void ParamKnob::showWritten (float realValue)
{
    writtenReal = juce::jlimit ((float) slider.getMinimum(), (float) slider.getMaximum(), realValue);
    const float target = (float) slider.valueToProportionOfLength ((double) writtenReal);
    writtenFromNorm = writtenNorm >= 0.0f ? writtenNorm : (float) slider.valueToProportionOfLength (slider.getValue());
    writtenNorm = target;
    writtenStartMs = juce::Time::getMillisecondCounterHiRes();
    flashing = true;
    updateCaption();
    startTimerHz (30);
    repaint();
}

void ParamKnob::clearWritten()
{
    if (writtenNorm < 0.0f) return;
    writtenNorm = -1.0f;
    flashing = false;
    stopTimer();
    updateCaption();
    repaint();
}

void ParamKnob::timerCallback()
{
    if (writtenNorm >= 0.0f)
    {
        const double age = juce::Time::getMillisecondCounterHiRes() - writtenStartMs;
        if (age < 420.0) { repaint(); return; }          // the marker is still travelling
        if (age < 2200.0) return;                         // the caption holds the new value for a moment
        flashing = false;
        updateCaption();
        stopTimer();
        repaint();
        return;
    }
    stopTimer();
    flashing = false;
    updateCaption();
}

void ParamKnob::enablementChanged()
{
    updateCaption();
    repaint();
}

std::unique_ptr<juce::AccessibilityHandler> ParamKnob::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::button,
        juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this]
        {
            if (assignMode && onAssignClick)
                onAssignClick (paramIndex);
        }));
}

// One whole change, as a drag is: the host records it and undo takes it back in one step.
void ParamKnob::setValueAsGesture (double realValue)
{
    if (paramIndex < 0)
        return;
    if (auto* param = state.getParameter (paramId ((P) paramIndex)))
    {
        const auto range = param->getNormalisableRange();
        param->beginChangeGesture();
        param->setValueNotifyingHost (range.convertTo0to1 (juce::jlimit (range.start, range.end, (float) realValue)));
        param->endChangeGesture();
    }
}

// A small window with the value as it reads on the knob, to type over ("1.2 kHz", "35", "-6").
void ParamKnob::typeValue()
{
    if (paramIndex < 0)
        return;
    const auto& sp = spec ((P) paramIndex);
    const juce::String unit (sp.unit);
    auto* w = new juce::AlertWindow (sp.name, unit.isNotEmpty() ? "A value in " + unit + ", from " + slider.getTextFromValue (slider.getMinimum()) + " to " + slider.getTextFromValue (slider.getMaximum())
                                                                : "From " + slider.getTextFromValue (slider.getMinimum()) + " to " + slider.getTextFromValue (slider.getMaximum()),
                                     juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("value", slider.getTextFromValue (slider.getValue()));
    w->addButton ("Set", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    // The window can outlive the knob (the plug-in window closes while it is up), so it holds a safe pointer.
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<ParamKnob> (this), w] (int result)
    {
        if (result != 1 || safe == nullptr)
            return;
        const auto text = w->getTextEditorContents ("value").trim();
        if (text.isEmpty() || ! text.containsAnyOf ("0123456789"))
            return;   // nothing that reads as a number: the knob stays where it is
        const double typed = safe->slider.getValueFromText (text);
        if (std::isfinite (typed))
            safe->setValueAsGesture (typed);
    }), true);
}

void ParamKnob::setCaption (const juce::String& text)
{
    captionOverride = text;
    updateCaption();
}

// What the pointer says about this knob, in place of the parameter's own description.
void ParamKnob::setTip (const juce::String& text)
{
    baseTip = text;
    updateTooltip();
}

void ParamKnob::setLarge (bool isLarge)
{
    large = isLarge;
    label.setFont (StacksLookAndFeel::font (large ? 14.0f : 11.0f, large));
    label.setColour (juce::Label::textColourId, large ? colours::text : colours::muted);
    resized();
}

void ParamKnob::clearLiveValue()
{
    if (liveNorm >= 0.0f) { liveNorm = -1.0f; repaint(); }
}

void ParamKnob::resized()
{
    auto r = getLocalBounds();
    if (! compact)
        label.setBounds (r.removeFromBottom (large ? 22 : kCaptionH));
    slider.setBounds (r);
    if (overlay) overlay->setBounds (r);
}

void ParamKnob::paint (juce::Graphics& g)
{
    if (assignMode || dragOver)
    {
        const auto c = dragOver ? dragColour : assignColour;
        g.setColour (c.withAlpha (dragOver ? 0.3f : 0.16f));
        g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 5.0f);
        g.setColour (c);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 5.0f, 1.2f);
    }

    const bool marker = liveNorm >= 0.0f && isEnabled();
    if (modulations.empty() && writtenNorm < 0.0f && ! marker)
        return;   // no rings and no marker to draw

    // Mirror the look-and-feel's rotary geometry so the rings sit just outside the knob arc.
    const auto kb = knobBounds();
    const auto centre = kb.getCentre();
    const auto rotary = slider.getRotaryParameters();
    const float span = rotary.endAngleRadians - rotary.startAngleRadians;
    const float v0 = (float) slider.valueToProportionOfLength (slider.getValue());

    int which = 0;
    for (const auto& m : modulations)
    {
        const int source = m.source;
        const float amount = m.amount;
        const float ringRadius = ringRadiusFor (which++);
        float from = v0, to = v0;
        if (isBipolarSource (source)) { from = v0 - std::abs (amount); to = v0 + std::abs (amount); }
        else                          { to = v0 + amount; }
        from = juce::jlimit (0.0f, 1.0f, from);
        to = juce::jlimit (0.0f, 1.0f, to);
        if (from > to) std::swap (from, to);

        juce::Path ring;
        ring.addCentredArc (centre.x, centre.y, ringRadius, ringRadius, 0.0f,
                            rotary.startAngleRadians + from * span, rotary.startAngleRadians + to * span, true);
        g.setColour (modSourceColour (source).withAlpha (isEnabled() ? 0.95f : 0.3f));   // dim with the knob when a sync setting overrides it
        if (isMacroSource (source))
        {
            // Macro wiring is dashed: it only moves when you turn that macro.
            const float dashes[] = { 3.0f, 2.5f };
            juce::Path dashed;
            juce::PathStrokeType (1.8f).createDashedStroke (dashed, ring, dashes, 2);
            g.fillPath (dashed);
        }
        else
            g.strokePath (ring, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // a dot at the knob's own value, so the ring reads as "around here"
        const float a = rotary.startAngleRadians + v0 * span;
        g.fillEllipse (centre.x + ringRadius * std::sin (a) - 1.6f, centre.y - ringRadius * std::cos (a) - 1.6f, 3.2f, 3.2f);
    }

    // The engine's value in progress: a bright arc from the knob's value to the written one,
    // its dot travelling there, held until the batch is done.
    if (writtenNorm >= 0.0f)
    {
        const float t = juce::jlimit (0.0f, 1.0f, (float) ((juce::Time::getMillisecondCounterHiRes() - writtenStartMs) / 420.0));
        const float eased = 1.0f - (1.0f - t) * (1.0f - t);
        const float at = writtenFromNorm + (writtenNorm - writtenFromNorm) * eased;
        const float outer = ringRadiusFor (juce::jmax (0, (int) modulations.size() - 1)) + (modulations.empty() ? 0.0f : 3.0f);
        const float a0 = rotary.startAngleRadians + v0 * span;
        const float a1 = rotary.startAngleRadians + juce::jlimit (0.0f, 1.0f, at) * span;
        juce::Path sweep;
        sweep.addCentredArc (centre.x, centre.y, outer, outer, 0.0f, juce::jmin (a0, a1), juce::jmax (a0, a1), true);
        g.setColour (colours::accent.withAlpha (0.9f));
        g.strokePath (sweep, juce::PathStrokeType (2.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        const float glow = 1.0f + 2.0f * (1.0f - t);
        g.setColour (colours::accent.withAlpha (0.35f));
        g.fillEllipse (centre.x + outer * std::sin (a1) - 3.2f * glow, centre.y - outer * std::cos (a1) - 3.2f * glow, 6.4f * glow, 6.4f * glow);
        g.setColour (colours::accent);
        g.fillEllipse (centre.x + outer * std::sin (a1) - 3.0f, centre.y - outer * std::cos (a1) - 3.0f, 6.0f, 6.0f);
    }

    // Live marker: where the modulation, or Life, has the value right now. Life's wears its own
    // colour and a soft halo, so what Life is moving can be told from across the panel.
    if (marker)
    {
        const float outer = ringRadiusFor (juce::jmax (0, (int) modulations.size() - 1));
        const float a0 = rotary.startAngleRadians + v0 * span;
        const float a1 = rotary.startAngleRadians + juce::jlimit (0.0f, 1.0f, liveNorm) * span;
        const auto colour = movedByLife ? colours::life : colours::text;
        const juce::Point<float> dot (centre.x + outer * std::sin (a1), centre.y - outer * std::cos (a1));
        juce::Path sweep;
        sweep.addCentredArc (centre.x, centre.y, outer, outer, 0.0f, juce::jmin (a0, a1), juce::jmax (a0, a1), true);
        if (movedByLife)
        {
            g.setColour (colour.withAlpha (0.2f));
            g.strokePath (sweep, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.fillEllipse (dot.x - 6.0f, dot.y - 6.0f, 12.0f, 12.0f);
        }
        g.setColour (colour.withAlpha (movedByLife ? 0.95f : 0.85f));
        g.strokePath (sweep, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (colour);
        const float r = movedByLife ? 3.0f : 2.6f;
        g.fillEllipse (dot.x - r, dot.y - r, 2.0f * r, 2.0f * r);
    }
}

//==============================================================================
ParamChoice::ParamChoice (juce::AudioProcessorValueTreeState& apvts, const ParamSpec& spec)
{
    label.setText (shortName (spec), juce::dontSendNotification);   // the section says whose it is
    label.setJustificationType (juce::Justification::centred);
    label.setFont (StacksLookAndFeel::font (11.0f));
    label.setColour (juce::Label::textColourId, colours::muted);
    addAndMakeVisible (label);

    combo.addItemList (spec.choices(), 1);
    combo.setTooltip (juce::String (spec.aiHint));
    addAndMakeVisible (combo);

    attachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, spec.id, combo);
}

void ParamChoice::resized()
{
    auto r = getLocalBounds();
    label.setBounds (r.removeFromBottom (ParamKnob::kCaptionH));
    combo.setBounds (r.withSizeKeepingCentre (juce::jmin (r.getWidth() - 4, 96), 22));
}

//==============================================================================
StacksKeyboard::StacksKeyboard (juce::MidiKeyboardState& state)
    : juce::MidiKeyboardComponent (state, juce::MidiKeyboardComponent::horizontalKeyboard)
{
    setAvailableRange (21, 108);   // A0 to C8
    setScrollButtonsVisible (false);
    setBlackNoteLengthProportion (0.62f);
    setBlackNoteWidthProportion (0.6f);
    setVelocity (0.85f, false);    // every click sounds the same; JUCE's default made a click near the top of a key nearly silent
    setKeyPressBaseOctave (baseOctave);   // the computer keys start at C3; Z and X move them
    mapComputerKeys();
    setColour (juce::MidiKeyboardComponent::keySeparatorLineColourId, juce::Colour (0xff0b0c0e));
    setColour (juce::MidiKeyboardComponent::shadowColourId, juce::Colours::transparentBlack);
}

void StacksKeyboard::resized()
{
    setKeyWidth (juce::jmax (4.0f, (float) getWidth() / 52.0f));   // 52 white keys across the full width
    juce::MidiKeyboardComponent::resized();
}

bool StacksKeyboard::handlesKey (const juce::KeyPress& key) const
{
    if (key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown() || key.getModifiers().isAltDown())
        return false;
    const auto c = (juce::juce_wchar) juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) key.getKeyCode());
    if (c == 'z' || c == 'x') return true;
    for (int i = 0; kKeyLetters[i] != 0; ++i)
        if ((juce::juce_wchar) kKeyLetters[i] == c) return true;
    return false;
}

bool StacksKeyboard::noteKeyPressed (const juce::KeyPress& key)
{
    if (! handlesKey (key)) return false;
    const auto c = (juce::juce_wchar) juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) key.getKeyCode());
    if (c == 'z') { shiftOctave (-1); return true; }
    if (c == 'x') { shiftOctave (1);  return true; }
    return false;
}

void StacksKeyboard::mapComputerKeys()
{
    for (int i = 0; kKeyLetters[i] != 0; ++i)
        setKeyPressForNote (juce::KeyPress (kKeyLetters[i], 0, 0), i);
}

// Moving the octave while keys are held: JUCE would leave the notes they were holding sounding at the
// old octave with nothing to ever let them go. They are let go first, and the keys still down play at
// the new octave at once. The lowest octave still puts every computer key on a key that is drawn.
void StacksKeyboard::shiftOctave (int delta)
{
    const int next = juce::jlimit (2, 7, baseOctave + delta);
    if (next == baseOctave)
        return;
    clearKeyMappings();   // lets go of everything the computer keys (and the mouse) are holding
    mapComputerKeys();
    baseOctave = next;
    setKeyPressBaseOctave (baseOctave);
    keyStateChanged (true);
    repaint();
}

// Notes held from the computer keys or the mouse end only when a later key or mouse event arrives.
// When none can (the window lost the keys, or is closing) they are ended here.
void StacksKeyboard::releaseHeld()
{
    clearKeyMappings();   // lets go of everything the computer keys (and the mouse) are holding
    mapComputerKeys();
    repaint();
}

void StacksKeyboard::showKeysFrom (std::function<bool (int)> isDown)
{
    engineHasDown = std::move (isDown);
    poll.startTimerHz (30);
}

void StacksKeyboard::refreshKeysDown()
{
    // A menu or a dialog over the window takes the key-up that would end a held note (hold A, right-click
    // a knob, let go). While one is up the keys are read directly, so the note ends when the key does.
    if (isCurrentlyBlockedByAnotherModalComponent())
        juce::MidiKeyboardComponent::keyStateChanged (false);
    if (! engineHasDown)
        return;
    for (int n = 0; n < 128; ++n)
    {
        const bool down = engineHasDown (n);
        if (down != drawnDown[n])
        {
            drawnDown[n] = down;
            if (n >= getRangeStart() && n <= getRangeEnd())
                repaint (getRectangleForKey (n).getSmallestIntegerContainer().expanded (1));
        }
    }
}

namespace
{
    // The letter that plays this note from the computer keyboard, or 0.
    juce::juce_wchar keyLetterFor (int midiNote, int baseOctave)
    {
        const int i = midiNote - 12 * baseOctave;
        if (i < 0) return 0;
        for (int k = 0; StacksKeyboard::kKeyLetters[k] != 0; ++k)
            if (k == i) return (juce::juce_wchar) StacksKeyboard::kKeyLetters[k];
        return 0;
    }
}

void StacksKeyboard::paintWhiteKey (juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver)
{
    if (skin::has ("key-white"))
    {
        skin::drawStretched (g, isDown && skin::has ("key-white-down") ? "key-white-down" : isOver && skin::has ("key-white-hover") ? "key-white-hover" : "key-white", area);
        return;
    }
    auto key = area.reduced (0.5f, 0.0f).withTrimmedBottom (1.0f);
    juce::Colour top (0xffe4e6ea), bottom (0xffc9ccd2);
    if (isDown)      { top = colours::accent.brighter (0.2f); bottom = colours::accent; }
    else if (isOver) { top = juce::Colour (0xfff2f3f5); bottom = juce::Colour (0xffd9dce1); }
    juce::ColourGradient grad (top, 0.0f, key.getY(), bottom, 0.0f, key.getBottom(), false);
    g.setGradientFill (grad);
    g.fillRoundedRectangle (key, 2.0f);
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.drawLine (key.getRight(), key.getY(), key.getRight(), key.getBottom(), 1.0f);
}

void StacksKeyboard::paintBlackKey (juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver)
{
    if (skin::has ("key-black"))
    {
        skin::drawStretched (g, isDown && skin::has ("key-black-down") ? "key-black-down" : isOver && skin::has ("key-black-hover") ? "key-black-hover" : "key-black", area);
        return;
    }
    auto key = area.reduced (0.5f, 0.0f);
    juce::Colour top (0xff33373d), bottom (0xff15171a);
    if (isDown)      { top = colours::accent; bottom = colours::accent.darker (0.4f); }
    else if (isOver) { top = juce::Colour (0xff454a52); bottom = juce::Colour (0xff22252a); }
    g.setColour (juce::Colour (0xff0b0c0e));
    g.fillRoundedRectangle (key, 2.0f);
    juce::ColourGradient grad (top, 0.0f, key.getY(), bottom, 0.0f, key.getBottom(), false);
    g.setGradientFill (grad);
    g.fillRoundedRectangle (key.reduced (1.0f, 0.0f).withTrimmedBottom (2.0f), 1.5f);
}

void StacksKeyboard::drawWhiteNote (int midiNoteNumber, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
                                    juce::Colour, juce::Colour)
{
    if (engineHasDown) isDown = engineHasDown (midiNoteNumber);   // pressed means the engine has it down
    paintWhiteKey (g, area, isDown, isOver);
    const auto key = area.reduced (0.5f, 0.0f).withTrimmedBottom (1.0f);
    const auto text = getWhiteNoteText (midiNoteNumber);
    if (text.isNotEmpty())
    {
        g.setColour (isDown ? juce::Colours::white : juce::Colour (0xff6b7079));
        g.setFont (StacksLookAndFeel::font (juce::jmin (9.5f, key.getWidth() * 0.45f)));
        g.drawText (text, key.withTrimmedBottom (2.0f).toNearestInt(), juce::Justification::centredBottom, false);
    }
    // The computer key that plays this note, in the octave Z and X have chosen.
    if (const auto letter = keyLetterFor (midiNoteNumber, baseOctave); letter != 0 && key.getWidth() >= 12.0f)
    {
        g.setColour (isDown ? juce::Colours::white.withAlpha (0.9f) : colours::accent.withAlpha (0.8f));
        g.setFont (StacksLookAndFeel::font (juce::jmin (9.0f, key.getWidth() * 0.42f), true));
        g.drawText (juce::String::charToString (letter).toUpperCase(), key.withTrimmedTop (3.0f).withHeight (12.0f).toNearestInt(), juce::Justification::centred, false);
    }
}

void StacksKeyboard::drawBlackNote (int midiNoteNumber, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver, juce::Colour)
{
    if (engineHasDown) isDown = engineHasDown (midiNoteNumber);
    paintBlackKey (g, area, isDown, isOver);
    if (const auto letter = keyLetterFor (midiNoteNumber, baseOctave); letter != 0 && area.getWidth() >= 9.0f)
    {
        g.setColour (isDown ? juce::Colours::white : colours::accent.withAlpha (0.85f));
        g.setFont (StacksLookAndFeel::font (juce::jmin (8.5f, area.getWidth() * 0.6f), true));
        g.drawText (juce::String::charToString (letter).toUpperCase(), area.withTrimmedBottom (4.0f).toNearestInt(), juce::Justification::centredBottom, false);
    }
}

juce::String StacksKeyboard::getWhiteNoteText (int midiNoteNumber)
{
    return midiNoteNumber % 12 == 0 ? "C" + juce::String (midiNoteNumber / 12 - 1) : juce::String();
}


//==============================================================================
LifeSwitch::LifeSwitch (juce::AudioProcessorValueTreeState& state, bool isCompact)
    : apvts (state), compact (isCompact)
{
    caption.setText ("Life", juce::dontSendNotification);
    caption.setFont (StacksLookAndFeel::font (11.0f, true));
    caption.setColour (juce::Label::textColourId, colours::muted);
    caption.setJustificationType (juce::Justification::centredRight);
    caption.setTooltip ("Life: the sound travels while you play. Each wavetable moves from its own wave through one newly invented wave after another, about every twenty seconds, and the filter and the rest go with it: the longer you play, the further from the preset. Freeze keeps what you find. Everything Life is moving is marked in green: the wave displays, and the name and a green dot on each knob. Right-click any knob to say whether Life may move it; Life Speed (in VOICE) sets how fast it all travels. Off is the preset exactly; 1 stays close, 5 goes anywhere.");
    if (! compact) addAndMakeVisible (caption);
    const int count = compact ? 1 : Life::kLevels + 1;
    for (int i = 0; i < count; ++i)
    {
        auto b = std::make_unique<juce::TextButton> (compact ? "Life" : i == 0 ? "Off" : juce::String (i));
        b->setClickingTogglesState (false);
        b->setWantsKeyboardFocus (false);
        b->setMouseClickGrabsKeyboardFocus (false);
        b->setColour (juce::TextButton::buttonOnColourId, colours::life);   // Life's colour: the same green marks everything it is moving
        b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        b->setTooltip (compact ? "Life: the sound travels while you play. Each wavetable moves from its own wave through one newly invented wave after another, about every twenty seconds, and the filter and the rest go with it: the longer you play, the further from the preset. Freeze keeps what you find. Everything Life is moving is marked in green: the wave displays, and the name and a green dot on each knob. Right-click any knob to say whether Life may move it; Life Speed (in VOICE) sets how fast it all travels. Off is the preset exactly. Click to pick an amount, 1 (stays close) to 5 (goes anywhere)."
                               : i == 0 ? "Off: the preset exactly" : "Life " + juce::String (i) + (i == 1 ? ": stays close to the preset" : i == 5 ? ": travels anywhere" : ""));
        if (compact)
        {
            styleAsTab (*b);                         // the header's quiet look; lit when Life is on
            b->getProperties().set ("bright", true);
            b->onClick = [this]
            {
                juce::PopupMenu menu;
                menu.addSectionHeader ("Life: the sound travels as you play");
                menu.addItem (1, "Off: the preset exactly", true, level() == 0);
                static const char* const names[] = { "1  barely there", "2  gentle", "3  noticeable", "4  restless", "5  a lot" };
                for (int l = 1; l <= Life::kLevels; ++l) menu.addItem (l + 1, names[l - 1], true, level() == l);
                if (auto* processor = dynamic_cast<StacksAudioProcessor*> (&apvts.processor))
                {
                    menu.addSeparator();
                    menu.addSectionHeader ("Right-click any knob to say whether Life may move it");
                    menu.addItem (100, "Back to the knobs Life usually moves", ! processor->lifeKnobsAreUsual());
                }
                menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (buttons[0].get()),
                                    [safe = juce::Component::SafePointer<LifeSwitch> (this)] (int r)
                                    {
                                        if (safe == nullptr || r <= 0) return;
                                        if (r == 100) { if (auto* processor = dynamic_cast<StacksAudioProcessor*> (&safe->apvts.processor)) processor->resetLifeKnobs(); return; }
                                        safe->setLevel (r - 1);
                                    });
            };
        }
        else b->onClick = [this, i] { setLevel (i); };
        addAndMakeVisible (*b);
        buttons.push_back (std::move (b));
    }
    apvts.addParameterListener ("life", this);
    handleAsyncUpdate();
}

LifeSwitch::~LifeSwitch()
{
    stopTimer();
    apvts.removeParameterListener ("life", this);
    cancelPendingUpdate();
}

void LifeSwitch::enableFreeze (std::function<bool()> frozenNow, std::function<void (bool)> freeze)
{
    isFrozen = std::move (frozenNow);
    setFrozen = std::move (freeze);
    freezeButton.setClickingTogglesState (false);
    freezeButton.setWantsKeyboardFocus (false);
    freezeButton.setMouseClickGrabsKeyboardFocus (false);
    freezeButton.setColour (juce::TextButton::buttonOnColourId, colours::life);
    freezeButton.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    freezeButton.setTooltip ("Freeze: keeps the sound Life has got to, exactly as it is right now: the waves the tables have reached and every knob it has moved. Nothing travels until you click again, and it is saved with the sound.");
    if (compact)
    {
        styleAsTab (freezeButton);
        freezeButton.getProperties().set ("bright", true);
    }
    freezeButton.onClick = [this]
    {
        if (setFrozen && isFrozen) setFrozen (! isFrozen());
        refreshFreeze();
    };
    addAndMakeVisible (freezeButton);
    startTimerHz (4);   // a loaded sound may bring its own hold, or let one go
    refreshFreeze();
    resized();
}

void LifeSwitch::refreshFreeze()
{
    if (! isFrozen)
        return;
    const bool on = isFrozen();
    freezeButton.setToggleState (on, juce::dontSendNotification);
    freezeButton.setButtonText (on ? "Frozen" : "Freeze");
    freezeButton.setEnabled (on || level() > 0);   // nothing to hold while Life is off
}

int LifeSwitch::level() const
{
    if (auto* raw = apvts.getRawParameterValue ("life")) return juce::jlimit (0, Life::kLevels, (int) std::lround (raw->load()));
    return 0;
}

void LifeSwitch::setLevel (int newLevel)
{
    if (auto* param = apvts.getParameter ("life"))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 ((float) newLevel));
        param->endChangeGesture();
    }
}

void LifeSwitch::handleAsyncUpdate()
{
    const int l = level();
    if (l > 0) lastLevel = l;
    if (compact)
    {
        buttons[0]->setToggleState (l > 0, juce::dontSendNotification);
        buttons[0]->setButtonText (l > 0 ? "Life " + juce::String (l) : "Life");
    }
    else
        for (int i = 0; i < (int) buttons.size(); ++i)
            buttons[(size_t) i]->setToggleState (i == l, juce::dontSendNotification);
    refreshFreeze();
}

void LifeSwitch::resized()
{
    auto r = getLocalBounds();
    if (isFrozen)
    {
        freezeButton.setBounds (r.removeFromRight (juce::jmin (kFreezeWidth, r.getWidth() / 2)));
        r.removeFromRight (compact ? 2 : 8);
    }
    if (compact) { buttons[0]->setBounds (r); return; }
    caption.setBounds (r.removeFromLeft (34));
    r.removeFromLeft (6);
    const int w = r.getWidth() / (int) buttons.size();
    for (auto& b : buttons) b->setBounds (r.removeFromLeft (w).reduced (1, 0));
}

} // namespace stacks
