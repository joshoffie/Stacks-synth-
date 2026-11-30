#pragma once

#include <JuceHeader.h>

#include "PluginProcessor.h"
#include "Controls.h"
#include "StacksLookAndFeel.h"
#include "HomeView.h"
#include "Displays.h"
#include "SettingsPanel.h"
#include "TunerView.h"
#include "SynthPanel.h"
#include "LabPanel.h"
#include "TourOverlay.h"

namespace stacks
{

class StacksAudioProcessorEditor : public juce::AudioProcessorEditor,
                                    public juce::DragAndDropContainer,
                                    private juce::ChangeListener
{
public:
    explicit StacksAudioProcessorEditor (StacksAudioProcessor&);
    ~StacksAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;   // the computer keyboard plays notes from anywhere in the window
    void focusLost (FocusChangeType) override;                      // keys held when the window stops getting key events are let go:
    void focusOfChildComponentChanged (FocusChangeType) override;   // their key-up would never arrive, and the note would hang
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override;   // no automatic focus target

    // Paints every screen (home, each synth page, each modulator tab, each lab
    // view) to numbered PNG files at `scale` times the window size, by default
    // with each skin file's name written next to the piece it paints. Used by
    // the StacksUiKit tool; the editor ends up back on Home.
    void renderScreens (const juce::File& directory, float scale, bool annotate = true);
    void showHomeResults() { homeView.showResults(); }   // tools: the five-sounds screen
    void showSynth (int view = -1) { setHome (false); synthPanel.setView (view); }   // tools: the advanced screen (-1: every section)
    void showSimple() { setHome (true); }                                            // tools: the simple screen
    HomeView& simpleScreen() { return homeView; }                                    // tools

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    StacksAudioProcessor& synthProcessor;
    StacksLookAndFeel lookAndFeel;

    juce::Label patchName;
    ParamKnob masterKnob;
    ScopeView scope;
    TunerView tuner;
    juce::TextButton settingsButton, undoButton, redoButton, helpButton;   // ? = tips on hover
    void applyHelpTips();
    LifeSwitch lifeButton;   // compact: Life on and off from any screen
    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;   // one at a time; closed with the editor
    SynthPanel synthPanel;
    LabPanel labPanel;
    HomeView homeView;
    juce::TextButton simpleButton { "Simple" }, advancedButton { "Advanced" };   // the two screens over one sound
    bool showingHome = true;
    void setHome (bool);
    void maybeStartTour();                 // the first visit to a screen gets its short tour
    float uiScale() const;                 // window width over the design width
    void applyStoredScale();               // size the window from the remembered scale, or fit the screen
    static constexpr int kDesignW = 1500, kDesignH = 860;
    static constexpr int kWordmarkWidth = 172;   // room for the name in the header
    juce::Component content;               // everything lives in here at design size; the editor scales it as one picture
    bool layingOut = false;
    TourOverlay tour;
    void drawAnnotations (juce::Image&, float scale);
    StacksKeyboard keyboard;
    std::unique_ptr<juce::Component> tuningBadge;   // the tuning rig's pill in the header, only when the rig is on
    juce::Rectangle<int> headerBounds;
    std::unique_ptr<juce::TooltipWindow> tooltips;   // only while the ? is on
    void letGoOfKeys();                    // every note the computer keys or the mouse are holding on the on-screen keyboard
    int heldRatingKey = 0;                 // the 1-5 key that is down: its auto-repeat is one rating, not a dozen
    juce::uint32 heldRatingMs = 0;
    struct Upkeep;                         // hands the keys back to the window after a click; keeps the undo arrows current
    std::unique_ptr<Upkeep> upkeep;
};

} // namespace stacks
