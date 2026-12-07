#pragma once

#include <JuceHeader.h>

#include "Controls.h"
#include "PluginProcessor.h"
#include "GardenView.h"
#include "TreeCanvas.h"

namespace stacks
{

// The simple screen: the whole instrument at the level of "what kind of sound
// do you want", for someone who has never seen a synthesizer. It is the same
// sound the advanced screen edits knob by knob; this screen only has the big
// things, and everything automatic lives here.
//
//   left    My sounds: the player's saved sounds, there as soon as the screen
//           opens (and the starter sounds on a second tab). Click one to play
//           it; "Keep this sound" puts the playing one in the list.
//   middle  How a sound is made, as three numbered steps: 1 pick a kind,
//           2 five new sounds grow as a family tree (click one to hear it),
//           3 grow five more like the one you like, as different as you say.
//   right   Make it yours: six big dials that mean the same on every sound
//           (Bright, Movement, Grit, Reverb, Delay, Volume), Pluck and Pad,
//           and Life with its speed and Freeze.
//
// Nothing here mentions models, prompts, envelopes or filters.
class HomeView : public juce::Component,
                 private juce::ChangeListener,
                 private juce::Timer
{
public:
    explicit HomeView (StacksAudioProcessor&);
    ~HomeView() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;

    std::function<void()> onOpenSynth;   // "Show every knob": the advanced screen

    static void paintTileFace (juce::Graphics&, juce::Rectangle<float>, juce::Colour, bool hover, const juce::String& kind = {}, bool compact = false);   // a tile's background, no words
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> skinPieces() const;   // a tile, the slab, a block; own coordinates
    bool showingResults() const noexcept;                              // sounds have grown: the tree has something in it
    void showResults() { refresh(); }                                  // tools: whatever the lab holds, shown
    juce::Rectangle<int> tourArea (const juce::String& what) const;    // "tiles", "blocks", "grow", "variation", "dials", "shape", "life", "sounds", "keep", "open"; own coordinates

    // For the checks: the sidebar follows the library by itself; these read and drive it directly.
    void rescanSounds();
    int soundsListed (bool builtIn = false) const;                 // the player's own sounds shown (or the built-in ones)
    juce::String soundListed (int n, bool builtIn = false) const;  // the n-th of them, by file name
    void pickListedSound (int n, bool builtIn = false);            // as a click on it
    void showKind (const juce::String& kind);                      // the kind buttons above the built-in list: "" = All
    void showBuiltIn (bool);                                       // the sidebar shows the built-in sounds (true) or the player's own
    void playSound (const juce::File&);
    void keepThisSound();                      // the checks: keep it at once in My Sounds (the button opens the save window)
    void showKeepDialog();                     // Keep this sound: name, folder, save or overwrite, as Save here does
    static bool isPlayersOwn (const juce::File&);   // a sound (or folder) the player saved, not a built-in or review copy
    void pickKind (const juce::String& kind)   { pick (kind); }
    void growFromListedFile (const juce::File& f) { growFromSound (f); }   // the checks: as "Start from a sound" in a tile's menu
    void growMore()                            { grow(); }
    void makeItA (const juce::String& shape);  // "pluck" or "pad"
    ParamKnob* dial (int paramIndex);          // one of the big dials (or Life Speed), by its parameter
    void addToMix (int generation, int candidate) { tree.selectForCheck (generation, candidate); }   // as the + on a block
    int mixCount() const                          { return (int) tree.selection().size(); }

private:
    class Tile;
    class SoundList;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refresh();
    void pick (const juce::String& kind);
    void showKindMenu (const juce::String& kind, juce::Component& tile);   // start fresh, or start from a sound of that kind
    void growFromSound (const juce::File&);                                // load it and grow five from it
    void grow();
    void layout();
    juce::Colour kindColour (const juce::String& kindOrCategory) const;
    void paintStep (juce::Graphics&, juce::Rectangle<int> row, int number, const juce::String& title, const juce::String& detail, juce::Colour detailColour) const;

    StacksAudioProcessor& processor;

    // ---- the middle: how a sound is made --------------------------------------
    juce::String category, note;          // the kind last picked; why the last attempt came back empty
    std::vector<std::unique_ptr<Tile>> tiles;
    TreeCanvas tree;                      // every generation as a pannable family tree; the newest batch drops in at the right
    juce::TextButton growButton { "Grow five more like this" };
    juce::TextButton closeButton { "A little" }, mediumButton { "Some" }, farButton { "A lot" };
    juce::Label mixLabel;                 // "In the mix: A + B" while blocks are selected
    juce::TextButton clearMixButton { "Clear" };
    float variation = 0.55f;
    juce::String stageText;               // "sketching   2 of 5" while a batch grows

    // ---- the left: my sounds ----------------------------------------------------
    juce::TextButton keepButton { "Keep this sound" };
    std::vector<std::unique_ptr<juce::TextButton>> kindButtons;   // All, Pad, Keys, ... above the list
    juce::String shownKindFilter;                                 // the kind the built-in list shows ("" = all)
    bool browsingBuiltIn = false;                                 // the sidebar shows the built-in sounds, not the player's own
    juce::TextButton browseButton;                                // between the two
    juce::Viewport soundsViewport;
    std::unique_ptr<SoundList> sounds;
    juce::uint32 lastScanMs = 0;
    bool scanWanted = true;
    std::map<juce::String, std::pair<juce::int64, juce::String>> kindOfFile;   // path -> (when the file last changed, the kind written in it)
    juce::String shownKind() const;
    void showKept (const juce::File&);       // the kind the batch in the lab was asked for ("Pad"), or none
    juce::String keptName;                // the sound just kept, lit in the list for a moment
    juce::uint32 keptAtMs = 0;

    // ---- the right: make it yours -------------------------------------------------
    std::vector<std::unique_ptr<ParamKnob>> dials;   // Bright, Movement, Grit, Reverb, Delay, Volume
    juce::TextButton pluckButton { "Pluck" }, padButton { "Pad" };
    LifeSwitch lifeSwitch;
    ParamKnob lifeSpeed;
    juce::TextButton openSynthButton { "Show every knob" };

    // where things are (set by layout(), painted over by paint())
    juce::Rectangle<int> sidebarArea, middleArea, panelArea, soundsArea, step1Row, step2Row, infoRow, treeArea, step3Row, dialsArea, shapeRow, lifeArea;
};

} // namespace stacks
