#pragma once

#include <JuceHeader.h>

#include "Controls.h"
#include "ModulatorsPanel.h"
#include "PluginProcessor.h"

namespace stacks
{

// The oscillator's current cycle at its morph position. Click to import a
// wavetable (.wav) into a User slot and switch the oscillator to it.
class WaveDisplay : public juce::Component,
                    public juce::SettableTooltipClient,
                    private juce::Timer
{
public:
    WaveDisplay (StacksAudioProcessor&, int osc, juce::Colour);
    ~WaveDisplay() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

    // One step of the display's motion, `seconds` after the one before (the screen's refresh calls it
    // while something moves; tools and checks call it themselves). The drawn wave does not jump to
    // where the table is: every point eases toward it, so a table that Life is reshaping flows like
    // something growing. Returns how far the drawn wave moved in this step: the largest change of
    // any of its points, as a fraction of the wave's full height.
    float advance (float seconds);
    bool moving() const noexcept          { return animating; }        // the screen's refresh is driving it
    bool shownAlive() const noexcept      { return lifeGlow > 0.5f; }  // it wears Life's mark
    int paintsAsked() const noexcept      { return paints; }           // how many times it has asked to be painted (tools: what the motion costs)

private:
    void timerCallback() override;        // looks for a change 12 times a second while nothing moves
    void onRefresh();                     // the screen's refresh, while something moves
    void step();
    bool pollParameters();                // what to draw (wave, morph, warp, the table being designed); true if any of it changed
    void computeTarget();                 // the table as it is now, into `target`
    void layoutFor (int& rowsOut, int& pointsOut) const;
    void importWavetable();

    StacksAudioProcessor& processor;
    int osc;   // 0 = A, 1 = B, 2 = C
    juce::Colour colour;
    int shownWave = -1;
    float shownMorph = -1.0f;
    int shownWarp = 0;
    float shownWarpAmt = 0.0f;
    juce::String shownName;
    WaveSpec writtenSpec;                        // the table the engine is designing right now, drawn in place of the real one
    bool writing = false;                        // the engine is writing this oscillator
    bool lookChanged = false;                    // the caption or the colour changed: repaint even if the wave did not move
    // What is drawn: `rows` waves (the frames of the table receding into the panel, or the one at the
    // morph position) of `points` points each. `target` is the table now, `drawn` what the screen shows.
    std::vector<float> target, drawn;
    int rows = 0, points = 0;
    bool missing = false;                        // a User slot with nothing in it
    float drawnMorph = -1.0f;                    // which frame is lit, eased like the points
    float lifeAmount = 0.0f;                     // how much of the drawn shape is Life's (0: the table itself)
    float lifeGlow = 0.0f, stir = 0.0f;          // Life's mark fading in and out; how fast the wave is moving now, 0..1
    std::vector<float> painted;                  // `drawn` as the screen last showed it
    float paintedMorph = -1.0f, paintedGlow = 0.0f, paintedStir = 0.0f;
    int paints = 0;
    juce::Image frames;                          // the frames behind the bright line, plotted straight into pixels
    bool animating = false;
    double lastStepMs = 0.0;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::VBlankAttachment refresh;
};

// The sample oscillator's file as an overview with the Start marker. Click to
// load a file, right-click to remove it.
class SampleDisplay : public juce::Component,
                      public juce::SettableTooltipClient,
                      private juce::Timer
{
public:
    SampleDisplay (StacksAudioProcessor&, juce::AudioProcessorValueTreeState&, juce::Colour);
    ~SampleDisplay() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    void timerCallback() override;

    StacksAudioProcessor& processor;
    juce::Colour colour;
    std::atomic<float>* start = nullptr;
    std::atomic<float>* mode = nullptr;
    const SampleData* shown = nullptr;
    float shownStart = -1.0f;
    int shownMode = -1;
    std::unique_ptr<juce::FileChooser> chooser;
};

// All the synth controls as cards in rows that follow the signal path: SOUND,
// FILTER, EFFECTS, then the MODULATORS. Each card is a grid of cells with an
// optional display across the top; rows stretch to fill the panel. Owns the
// "assign a modulator to a knob" flow.
class SynthPanel : public juce::Component,
                   private juce::AudioProcessorValueTreeState::Listener,
                   private juce::AsyncUpdater,
                   private juce::Timer,
                   private juce::ChangeListener
{
public:
    static constexpr int kCell = 62, kCellH = 70, kTitleH = 17, kPad = 5, kGap = 6, kBand = 14, kDisplayH = 60;
    static constexpr int kMaxCell = 100;                     // cells never stretch past this
    static constexpr int kModulatorsHeight = 168;            // the modulators area's natural inner height

    explicit SynthPanel (StacksAudioProcessor&);
    ~SynthPanel() override;

    void resized() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;   // clicking the background cancels assigning
    bool keyPressed (const juce::KeyPress&) override;

    void beginAssign (int source);
    void endAssign();
    void setView (int rowIndex);                              // negative = all rows, i = only that row
    void toggleRow (int rowIndex);                            // a section chip: on or off; the rows on show share the space
    bool isRowShown (int rowIndex) const;
    ModulatorsPanel* modulatorsPanel() const                  { return modulators.get(); }
    // (skin file name, rectangle in this panel's coordinates) for the first card, display well and effect link on show
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> skinPieces() const;
    int numRows() const                                       { return (int) rows.size(); }
    juce::Rectangle<int> tourArea (const juce::String& what) const;   // "tabs", "knob"; own coordinates

private:
    class RowContainer;
    struct Section
    {
        juce::String title;
        juce::Colour colour;
        std::vector<juce::Component*> cells;                    // the grid, left to right then down
        int columns = 1;
        juce::Component* display = nullptr;                     // across the top of the grid
        juce::Component* custom = nullptr;                      // fills the body instead of a grid (the modulators area)
        std::vector<const ParamSpec*> advanced;                 // shown in a pop-out
        std::unique_ptr<juce::TextButton> moreButton;
        juce::Rectangle<int> bounds;                            // within its row container
        int rows() const        { return custom != nullptr ? 0 : ((int) cells.size() + columns - 1) / columns; }
        int naturalWidth() const;
        int naturalHeight() const;
        int weight() const      { return custom != nullptr ? 5 : display != nullptr ? columns * 2 : columns; }
    };
    struct Row
    {
        juce::String caption;
        juce::Colour colour;
        std::vector<Section*> sections;
        int naturalWidth = 0, naturalHeight = 0;
        std::unique_ptr<RowContainer> container;
    };

    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override;                       // refresh rings + connection lists
    void timerCallback() override;                           // live markers on modulated knobs, sync dimming
    void changeListenerCallback (juce::ChangeBroadcaster*) override;   // a tweak landed: flash what it moved
    void refreshModulationDisplay();
    void layoutRow (Row&, int width, int height);            // places the sections and their cells
    static int effectIndexFor (const juce::String& sectionTitle);   // 0..7 for an effect card, -1 otherwise
    int rowGap (const Row&) const;                           // the EFFECTS row leaves room for the links
    void sortEffectsRow();                                   // EFFECTS cards in chain order
    void moveEffect (int fromIndex, int toIndex);            // a dragged card lands: rewrite every position
    void toggleEffect (int effectIndex);                     // the link before a card: in or out of the chain
    juce::String effectOrderSignature() const;
    juce::String lastEffectOrder;
    Section* findSection (const juce::String& title);
    void showAdvanced (Section&);
    void knobClicked (int paramIndex);

    StacksAudioProcessor& processor;
    juce::AudioProcessorValueTreeState& apvts;
    std::vector<std::unique_ptr<juce::Component>> controls;
    std::vector<ParamKnob*> knobs;
    std::vector<std::unique_ptr<Section>> sections;
    std::vector<Row> rows;
    std::unique_ptr<ModulatorsPanel> modulators;
    std::vector<std::unique_ptr<juce::TextButton>> viewButtons;   // ALL
    juce::TextButton sectionsButton { "Sections " + juce::String (juce::CharPointer_UTF8 ("\xe2\x96\xbe")) };               // which sections ALL shows
    std::vector<bool> rowOn;                                  // one flag per row
    void applyRows();                                         // visibility, chips and layout from `rowOn`
    int assigningSource = -1;
    int seenTweakSerial = 0;
    bool sawGenerating = false;   // written markers are cleared when a batch ends
    ParamKnob* delayTimeKnob = nullptr;                      // dims while the delay is tempo-synced
    std::unique_ptr<juce::Component> advancedContent;        // the "..." pop-out's knobs, and the box around them: owned here,
    std::unique_ptr<juce::CallOutBox> advancedCallout;       // so nothing outside the plug-in can be left holding them
};

} // namespace stacks
