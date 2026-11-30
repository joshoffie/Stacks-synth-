#pragma once

#include <JuceHeader.h>

#include "Parameters.h"

namespace stacks
{

// The palette: cool graphite surfaces, one ice-blue accent for the chrome,
// and one hue per stage of the signal path for the knobs. Mutable so a theme
// file can recolour the whole UI at startup (see loadThemeFile); every
// component reads these when it paints.
namespace colours
{
    inline juce::Colour background { 0xff111316 };
    inline juce::Colour panel      { 0xff191c20 };
    inline juce::Colour card       { 0xff22262b };
    inline juce::Colour accent     { 0xff5cb8ff };
    inline juce::Colour accentDim  { 0xff1d3447 };
    inline juce::Colour text       { 0xffe8ebee };
    inline juce::Colour muted      { 0xff7c8591 };
    inline juce::Colour outline    { 0xff2c3137 };

    // One hue per row of the panel (knob colour = row).
    inline juce::Colour rowSound    { 0xfff5a524 }; // amber
    inline juce::Colour rowFilter   { 0xffff6f61 }; // coral
    inline juce::Colour rowMovement { 0xff3fd1c4 }; // teal
    inline juce::Colour rowSpace    { 0xff5c9dff }; // blue
    inline juce::Colour rowShape    { 0xffc07cf0 }; // violet
    inline juce::Colour rowMacro    { 0xffffd166 }; // gold
    inline juce::Colour rowSample   { 0xff9ad17b }; // green

    // Life's own colour, used for nothing else: the Life button when it is on, and every
    // control Life is moving (its caption, the dot where it is now, the wave displays).
    inline juce::Colour life        { 0xff6dff8e }; // spring green
}

// Reads a theme file: a JSON object of hex colours ("rrggbb" or "aarrggbb")
// under any of the keys background, panel, card, accent, accentDim, text,
// muted, outline, rowSound, rowFilter, rowMovement, rowSpace, rowShape,
// rowMacro, rowSample, life. Missing keys keep the default. Call before any window
// is created.
void loadThemeFile (const juce::File&);

namespace colours
{
    // "sound", "filter", "movement", "space", "shape", "macro", "sample" for a row colour, else empty.
    juce::String rowNameFor (juce::Colour);
}

// One colour per modulation source, used for rings, editors and tabs.
juce::Colour modSourceColour (int source);

// "LFO 1", "Movement (macro)"...
juce::String modSourceLabel (int source);

// Marks a TextButton as a tab: no box, just the caption, underlined in its
// colour when it is the selected one.
void styleAsTab (juce::Button&);

// One connection shown on a knob.
struct KnobModulation { int slot, source; float amount; };

// A labelled rotary knob bound to one parameter. The caption shows the name,
// and the value while the mouse is over it. Shows modulation rings (drag a
// ring to change its depth), accepts a modulator dropped on it, and can be
// clicked as a target while a modulator is being assigned.
class ParamKnob : public juce::Component,
                  public juce::DragAndDropTarget,
                  private juce::Timer
{
public:
    // compact = no caption at all (used in the header)
    ParamKnob (juce::AudioProcessorValueTreeState&, const ParamSpec&, bool compact = false);
    ~ParamKnob() override;
    void setAccent (juce::Colour);
    void setLarge (bool);                              // bigger caption for the simple screen's dials
    void setCaption (const juce::String&);             // a plainer name than the parameter's own ("Reverb" for "Reverb Mix")
    void setTip (const juce::String&);                 // a plainer tooltip than the parameter's own description
    void setModulations (std::vector<KnobModulation>); // repaints the rings
    void setLiveValue (float realValue);               // where the modulation has the knob right now
    void clearLiveValue();
    void setAssignMode (bool on, juce::Colour sourceColour);
    void flash();                                      // show the value in the accent colour for a moment (a tweak moved it)
    void showWritten (float realValue);                // the engine just wrote this value: the marker travels to it and the caption shows it
    void clearWritten();
    void setMovedByLife (bool);                        // Life is moving this knob: its caption and its live marker wear Life's colour, with or without modulation
    int parameterIndex() const { return paramIndex; }
    float liveShown() const noexcept { return liveNorm; }   // where the live marker is drawn, 0..1 of the knob's travel; -1 = none (for checks)
    void showMenu() { showModulationMenu(); }          // the right-click menu (tools)
    void typeValue();                                  // "Type a value...": a small window to type an exact value into
    void setValueAsGesture (double realValue);         // set the parameter as one change the host and undo see whole

    void resized() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void enablementChanged() override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragEnter (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

    std::function<void (int paramIndex)> onAssignClick;
    std::function<void (int source, int paramIndex)> onModulatorDropped;
    std::function<void (int slot, float amount)> onRingDrag;
    std::function<void (int source)> onShowSource;         // a ring was clicked, or "show" picked from the menu
    std::function<void (int slot)> onRemoveModulation;     // "remove" picked from the menu

    static constexpr int kCaptionH = 13;

private:
    class RingOverlay;
    // The slider itself; a right-click opens the knob's modulation menu instead of starting a drag.
    class KnobSlider : public juce::Slider
    {
    public:
        std::function<void()> onPopup;
        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) { if (onPopup) onPopup(); return; }
            juce::Slider::mouseDown (e);
        }
    };
    juce::Rectangle<float> knobBounds() const;      // the rotary's own square
    float ringRadiusFor (int which) const;
    void updateCaption();
    void updateTooltip();
    void showModulationMenu();
    void timerCallback() override;                  // ends a flash

    juce::Label label;
    KnobSlider slider;
    juce::String baseTip;
    std::unique_ptr<RingOverlay> overlay;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    std::vector<KnobModulation> modulations;
    int paramIndex = -1;
    bool compact = false, large = false, assignMode = false, dragOver = false, showingValue = false, flashing = false;
    float liveNorm = -1.0f;                          // -1 = none
    bool movedByLife = false;
    juce::AudioProcessorValueTreeState& state;        // for the right-click menu's Life choice (the processor keeps it)
    juce::String captionOverride;
    float writtenNorm = -1.0f, writtenFromNorm = 0.0f, writtenReal = 0.0f;   // the engine's value in progress; -1 = none
    double writtenStartMs = 0.0;
    juce::Colour assignColour, dragColour;
};

// A labelled drop-down bound to one Choice parameter.
class ParamChoice : public juce::Component
{
public:
    ParamChoice (juce::AudioProcessorValueTreeState&, const ParamSpec&);
    void resized() override;

private:
    juce::Label label;
    juce::ComboBox combo;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> attachment;
};

// The on-screen keyboard: all 88 keys, drawn flat, filling whatever width it
// is given.
// The Life switch: Off and levels 1 to 5 as one row of small buttons (the full
// form), or a single button that toggles Off and the last level (the compact
// form for the header). Bound to the "life" parameter. With enableFreeze, a
// Freeze button sits beside it: it holds the tables' shapes where they are.
class LifeSwitch : public juce::Component,
                   private juce::AudioProcessorValueTreeState::Listener,
                   private juce::AsyncUpdater,
                   private juce::Timer
{
public:
    LifeSwitch (juce::AudioProcessorValueTreeState&, bool compact);
    ~LifeSwitch() override;
    void resized() override;
    void enableFreeze (std::function<bool()> isFrozen, std::function<void (bool)> setFrozen);
    static constexpr int kFreezeWidth = 62;   // the room the Freeze button wants beside the switch

private:
    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }
    void timerCallback() override { refreshFreeze(); }
    void refreshFreeze();
    void handleAsyncUpdate() override;
    void setLevel (int level);
    int level() const;

    juce::AudioProcessorValueTreeState& apvts;
    bool compact;
    int lastLevel = 2;
    juce::Label caption;
    std::vector<std::unique_ptr<juce::TextButton>> buttons;   // compact: one button
    juce::TextButton freezeButton { "Freeze" };
    std::function<bool()> isFrozen;
    std::function<void (bool)> setFrozen;
};

class StacksKeyboard : public juce::MidiKeyboardComponent
{
public:
    explicit StacksKeyboard (juce::MidiKeyboardState&);
    void resized() override;

    // What counts as pressed. Given this, a key is drawn down exactly when the audio engine has it down
    // (StacksAudioProcessor::keyIsDown), whatever played it; without it, when JUCE's keyboard state says so.
    void showKeysFrom (std::function<bool (int)> isDown);

    // The computer keyboard plays too: a w s e d f t g y h u j k o l p ; from the
    // base octave, Z and X move that octave. The editor forwards key events here
    // from anywhere in the window, and swallows the ones that play notes.
    bool handlesKey (const juce::KeyPress&) const;   // a note key or Z / X
    bool noteKeyPressed (const juce::KeyPress&);     // true when it was Z / X (the notes themselves go through keyStateChanged)
    void shiftOctave (int delta);
    void releaseHeld();                              // lets go of every note the computer keys and the mouse are holding
    static constexpr const char* kKeyLetters = "awsedftgyhujkolp;";
    int baseOctave = 4;                              // where the computer keys start (JUCE keeps its own copy, without a getter)
    static void paintWhiteKey (juce::Graphics&, juce::Rectangle<float>, bool down, bool over);   // one key, no label
    static void paintBlackKey (juce::Graphics&, juce::Rectangle<float>, bool down, bool over);

protected:
    void drawWhiteNote (int midiNoteNumber, juce::Graphics&, juce::Rectangle<float> area, bool isDown, bool isOver,
                        juce::Colour lineColour, juce::Colour textColour) override;
    void drawBlackNote (int midiNoteNumber, juce::Graphics&, juce::Rectangle<float> area, bool isDown, bool isOver,
                        juce::Colour noteFillColour) override;
    juce::String getWhiteNoteText (int midiNoteNumber) override;

private:
    struct Poll : juce::Timer
    {
        explicit Poll (StacksKeyboard& k) : owner (k) {}
        void timerCallback() override { owner.refreshKeysDown(); }
        StacksKeyboard& owner;
    };
    void refreshKeysDown();
    void mapComputerKeys();
    std::function<bool (int)> engineHasDown;
    bool drawnDown[128] {};
    Poll poll { *this };
};

} // namespace stacks
