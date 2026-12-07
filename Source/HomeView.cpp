#include "HomeView.h"
#include "Life.h"
#include "Skin.h"
#include "StacksLookAndFeel.h"
#include "Taste.h"

namespace stacks
{

namespace
{
    struct Kind { const char* name; const char* blurb; juce::uint32 colour; };
    const Kind kKinds[] = {
        { "Pad",     "soft and sustained, for chords",       0xff7fa7d8 },
        { "Keys",    "pianos, electric pianos, organs",      0xffe0c070 },
        { "Bass",    "the low end",                          0xffe8775a },
        { "Lead",    "melodies on top",                      0xfff2a541 },
        { "Pluck",   "short and bouncy",                     0xff5ec8c0 },
        { "Bell",    "glassy and ringing",                   0xffd08ab8 },
        { "Texture", "atmospheres, noise, drones",           0xff9ad17b },
    };

    constexpr int kSidebarW = 214, kPanelW = 372, kGap = 14, kGutter = 34, kStepH = 30, kSoundRow = 28;

    class PressHandler : public juce::AccessibilityHandler
    {
    public:
        PressHandler (juce::Component& c, const juce::String& title, std::function<void()> press)
            : juce::AccessibilityHandler (c, juce::AccessibilityRole::button,
                                          juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, std::move (press))),
              titleText (title) {}
        juce::String getTitle() const override { return getComponent().getTitle().isNotEmpty() ? getComponent().getTitle() : titleText; }
    private:
        juce::String titleText;
    };

    // The kind a saved sound says it is, read from the top of its file without parsing the whole of it
    // (a preset carries its family tree, and a list of a few hundred should open at once).
    juce::String kindWrittenIn (const juce::File& file)
    {
        juce::FileInputStream in (file);
        if (! in.openedOk())
            return {};
        char head[1601] {};
        const auto got = in.read (head, 1600);
        const auto text = juce::String::fromUTF8 (head, (int) juce::jmax ((juce::int64) 0, (juce::int64) got));
        const int at = text.indexOf ("\"category\"");
        if (at < 0)
            return {};
        const auto rest = text.substring (at + 10).fromFirstOccurrenceOf (":", false, false).fromFirstOccurrenceOf ("\"", false, false);
        return rest.upToFirstOccurrenceOf ("\"", false, false);
    }

    // The parts of the library that hold something other than sounds.
    bool holdsNoSounds (const juce::File& folderOrFile, const juce::File&)
    {
        return StacksAudioProcessor::holdsNoSounds (folderOrFile);   // one rule for every list of sounds
    }

    void quiet (juce::Button& b)   // a click plays no part in where the computer keyboard's notes go
    {
        b.setWantsKeyboardFocus (false);
        b.setMouseClickGrabsKeyboardFocus (false);
    }
}

//==============================================================================
// A button for one kind of sound.
class HomeView::Tile : public juce::Component,
                       public juce::SettableTooltipClient
{
public:
    Tile (const juce::String& n, const juce::String& b, juce::Colour c) : name (n), blurb (b), colour (c)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setTooltip ("Five new " + n.toLowerCase() + " sounds: " + b);
        setTitle ("Make " + n + " sounds");
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (2.0f);
        g.setOpacity (isEnabled() ? 1.0f : 0.45f);
        paintTileFace (g, r, colour, (hover && isEnabled()) || chosen, name, true);
        g.setColour (colours::text.withAlpha (isEnabled() ? 1.0f : 0.45f));
        g.setFont (StacksLookAndFeel::font (juce::jmin (17.0f, r.getHeight() * 0.27f), true));
        g.drawText (name, r.reduced (12.0f, 8.0f), juce::Justification::bottomLeft, true);
    }

    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { hover = false; repaint(); }
    void mouseDown (const juce::MouseEvent&) override  { if (isEnabled() && onClick) onClick(); }
    void enablementChanged() override                   { repaint(); }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<PressHandler> (*this, "Make " + name + " sounds", [this] { if (isEnabled() && onClick) onClick(); });
    }

    std::function<void()> onClick;
    juce::String name, blurb;
    juce::Colour colour;
    bool hover = false, chosen = false;   // chosen: the kind being grown, or grown last
};

// The tile without its words: a skin paints it in white and the kind's colour tints it. A compact tile
// (the simple screen's row of seven) keeps the skin's corners and stretches only its middle.
void HomeView::paintTileFace (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour colour, bool hover, const juce::String& kind, bool compact)
{
    // "tile-pad" (exact, per kind) wins over "tile" (painted white, tinted with the kind's colour).
    const auto exact = "tile-" + kind.toLowerCase();
    if (kind.isNotEmpty() && skin::has (exact))
    {
        const auto piece = hover && skin::has (exact + "-hover") ? exact + "-hover" : exact;
        if (compact) skin::drawNine (g, piece, r, juce::jmin (26.0f, r.getHeight() * 0.45f));
        else         skin::drawStretched (g, piece, r);
        return;
    }
    if (skin::has ("tile"))
    {
        skin::drawTinted (g, hover && skin::has ("tile-hover") ? "tile-hover" : "tile", r, colour);
        return;
    }
    // A soft shadow, a graphite gradient, a tint of the kind's colour in the corner, a glow when hovered.
    const float corner = compact ? 9.0f : 12.0f, dot = compact ? 8.0f : 10.0f, inset = compact ? 12.0f : 16.0f;
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillRoundedRectangle (r.translated (0.0f, 3.0f), corner);
    juce::ColourGradient grad (colours::card.brighter (hover ? 0.16f : 0.08f), r.getX(), r.getY(), colours::card.darker (0.12f), r.getX(), r.getBottom(), false);
    g.setGradientFill (grad);
    g.fillRoundedRectangle (r, corner);
    {
        juce::ColourGradient tint (colour.withAlpha (hover ? 0.22f : 0.12f), r.getX(), r.getY(), colour.withAlpha (0.0f), r.getX() + r.getWidth() * 0.6f, r.getY() + r.getHeight() * 0.8f, true);
        g.setGradientFill (tint);
        g.fillRoundedRectangle (r, corner);
    }
    g.setColour (colour.withAlpha (hover ? 0.95f : 0.45f));
    g.drawRoundedRectangle (r.reduced (0.5f), corner, hover ? 1.6f : 1.0f);
    g.setColour (colour);
    g.fillEllipse (r.getX() + inset, r.getY() + inset, dot, dot);
    if (hover)
    {
        g.setColour (colour.withAlpha (0.35f));
        g.fillEllipse (r.getX() + inset - dot * 0.5f, r.getY() + inset - dot * 0.5f, dot * 2.0f, dot * 2.0f);
    }
}

//==============================================================================
// Every sound in one list: headings ("YOUR SOUNDS", "PAD", ...), the sounds under them (a dot in the
// colour of the kind and the name; one click plays it), and a muted line where a group is empty.
class HomeView::SoundList : public juce::Component,
                            public juce::SettableTooltipClient
{
public:
    enum class Row { sound, heading, note };
    struct Entry { juce::File file; juce::String name, kind; juce::Colour colour; Row row = Row::sound; bool builtIn = false; };

    explicit SoundList (HomeView& o) : owner (o) {}

    void setEntries (std::vector<Entry> e, int width)
    {
        entries = std::move (e);
        hover = -1;
        setSize (width, juce::jmax (1, (int) entries.size() * kSoundRow));
        repaint();
    }

    int rowAt (juce::Point<int> p) const
    {
        const int row = p.y / kSoundRow;
        return p.y >= 0 && row < (int) entries.size() ? row : -1;
    }

    void paint (juce::Graphics& g) override
    {
        const auto loaded = owner.processor.currentPatchFile();
        const bool flashing = owner.keptName.isNotEmpty() && juce::Time::getMillisecondCounter() - owner.keptAtMs < 1600;
        const auto clip = g.getClipBounds();
        for (int i = juce::jmax (0, clip.getY() / kSoundRow); i < (int) entries.size() && i * kSoundRow < clip.getBottom(); ++i)
        {
            const auto& e = entries[(size_t) i];
            auto row = juce::Rectangle<int> (0, i * kSoundRow, getWidth(), kSoundRow).reduced (2, 1);
            if (e.row == Row::heading)
            {
                g.setColour (e.colour);
                g.setFont (StacksLookAndFeel::font (10.5f, true).withExtraKerningFactor (0.12f));
                g.drawText (e.name.toUpperCase(), row.withTrimmedLeft (6).withTrimmedTop (8), juce::Justification::bottomLeft, true);
                continue;
            }
            if (e.row == Row::note)
            {
                g.setColour (colours::muted);
                g.setFont (StacksLookAndFeel::font (11.5f));
                g.drawText (e.name, row.withTrimmedLeft (8), juce::Justification::centredLeft, true);
                continue;
            }
            const bool playing = e.file.getFullPathName() == loaded;
            const bool kept = flashing && ! e.builtIn && e.file.getFileNameWithoutExtension() == owner.keptName;
            if (playing || kept || i == hover)
            {
                g.setColour (kept ? colours::accent.withAlpha (0.28f) : playing ? colours::accentDim : colours::card.brighter (0.06f));
                g.fillRoundedRectangle (row.toFloat(), 5.0f);
            }
            g.setColour (e.colour);
            g.fillEllipse ((float) row.getX() + 8.0f, (float) row.getCentreY() - 4.0f, 8.0f, 8.0f);
            g.setColour (playing || kept ? colours::text : colours::text.withAlpha (0.82f));
            g.setFont (StacksLookAndFeel::font (13.0f, playing));
            g.drawText (e.name, row.withTrimmedLeft (24).withTrimmedRight (6), juce::Justification::centredLeft, true);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        int row = rowAt (e.getPosition());
        if (row >= 0 && entries[(size_t) row].row != Row::sound) row = -1;
        if (row != hover)
        {
            hover = row;
            setTooltip (row >= 0 ? "Play " + entries[(size_t) row].name : juce::String());
            setMouseCursor (row >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }
    void mouseExit (const juce::MouseEvent&) override { if (hover != -1) { hover = -1; repaint(); } }
    void mouseUp (const juce::MouseEvent& e) override
    {
        // A click, not the end of a drag. (By distance: JUCE also calls a press held for a third of a
        // second "dragged", and a slow click on a sound did nothing.)
        if (e.getDistanceFromDragStart() > 6)
            return;
        const int row = rowAt (e.getPosition());
        if (row >= 0 && entries[(size_t) row].row == Row::sound) owner.playSound (entries[(size_t) row].file);
    }

    // the n-th sound of one group (the player's own, or the built-in ones), and its row
    int rowOf (int n, bool builtIn) const
    {
        for (int i = 0; i < (int) entries.size(); ++i)
            if (entries[(size_t) i].row == Row::sound && entries[(size_t) i].builtIn == builtIn && n-- == 0) return i;
        return -1;
    }
    int count (bool builtIn) const
    {
        int c = 0;
        for (const auto& e : entries) c += e.row == Row::sound && e.builtIn == builtIn ? 1 : 0;
        return c;
    }

    std::vector<Entry> entries;

private:
    HomeView& owner;
    int hover = -1;
};

//==============================================================================
HomeView::HomeView (StacksAudioProcessor& p)
    : processor (p), tree (p, 1.15f), lifeSwitch (p.apvts, false), lifeSpeed (p.apvts, spec (P::life_speed))
{
    // ---- the middle -----------------------------------------------------------
    for (const auto& k : kKinds)
    {
        auto tile = std::make_unique<Tile> (k.name, k.blurb, juce::Colour (k.colour));
        tile->onClick = [this, t = tile.get(), name = juce::String (k.name)] { showKindMenu (name, *t); };
        addAndMakeVisible (*tile);
        tiles.push_back (std::move (tile));
    }
    addChildComponent (tree);
    tree.onSelectionChanged = [this] { refresh(); };

    growButton.setColour (juce::TextButton::buttonColourId, colours::accent.withAlpha (0.85f));
    growButton.setColour (juce::TextButton::textColourOffId, colours::background);
    growButton.onClick = [this] { grow(); };
    addAndMakeVisible (growButton);

    for (auto* b : { &closeButton, &mediumButton, &farButton })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (77);
        b->setColour (juce::TextButton::buttonOnColourId, colours::accentDim);
        addAndMakeVisible (*b);
    }
    closeButton.setTooltip ("The next five stay close to this sound: brothers and sisters");
    mediumButton.setTooltip ("The next five are clearly different, but the same family");
    farButton.setTooltip ("The next five take big leaps: cousins rather than brothers and sisters");
    closeButton.onClick  = [this] { variation = 0.3f; };
    mediumButton.onClick = [this] { variation = 0.55f; };
    farButton.onClick    = [this] { variation = 0.8f; };
    mediumButton.setToggleState (true, juce::dontSendNotification);

    mixLabel.setFont (StacksLookAndFeel::font (12.5f));
    mixLabel.setColour (juce::Label::textColourId, colours::text);
    mixLabel.setMinimumHorizontalScale (0.8f);
    addChildComponent (mixLabel);
    clearMixButton.setTooltip ("Empty the mix");
    clearMixButton.onClick = [this] { tree.clearSelection(); };
    addChildComponent (clearMixButton);

    // ---- the left ---------------------------------------------------------------
    keepButton.setTooltip ("Keep the sound you are hearing: it goes to the top of Your sounds on the left, there every time you come back");
    keepButton.setColour (juce::TextButton::buttonColourId, colours::accentDim);
    keepButton.onClick = [this] { showKeepDialog(); };
    addAndMakeVisible (keepButton);
    // Which kind of sound the list shows: All, or one kind (the same kinds as the tiles).
    {
        juce::StringArray kinds { "" };
        for (const auto& k : kKinds) kinds.add (k.name);
        for (const auto& kind : kinds)
        {
            auto b = std::make_unique<juce::TextButton> (kind.isEmpty() ? juce::String ("All") : kind);
            styleAsTab (*b);
            b->setColour (juce::TextButton::buttonOnColourId, kind.isEmpty() ? colours::accentDim : kindColour (kind).withAlpha (0.55f));
            b->getProperties().set ("kind", kind);
            b->setTooltip (kind.isEmpty() ? "Every sound: yours first, then the built-in ones kind by kind" : "Only " + kind.toLowerCase() + " sounds, yours and built-in");
            b->setToggleState (kind.isEmpty(), juce::dontSendNotification);
            b->onClick = [this, kind] { showKind (kind); };
            addAndMakeVisible (*b);
            kindButtons.push_back (std::move (b));
        }
    }
    sounds = std::make_unique<SoundList> (*this);
    soundsViewport.setViewedComponent (sounds.get(), false);
    soundsViewport.setScrollBarsShown (true, false);
    soundsViewport.setScrollBarThickness (6);
    addAndMakeVisible (soundsViewport);
    browseButton.onClick = [this] { showBuiltIn (! browsingBuiltIn); };
    addAndMakeVisible (browseButton);
    for (auto& b : kindButtons) b->setVisible (false);   // they belong to the built-in view

    // ---- the right ----------------------------------------------------------------
    struct Dial { P param; const char* caption; juce::Colour colour; const char* tip; };
    const Dial wanted[] = {
        { P::macro1,      "Bright",   colours::rowFilter,   "Darker to the left, brighter to the right" },
        { P::macro2,      "Movement", colours::rowMovement, "Still to the left, more motion to the right" },
        { P::macro3,      "Grit",     colours::rowShape,    "Clean to the left, dirt and edge to the right" },
        { P::reverb_mix,  "Reverb",   colours::rowSpace,    "No room to the left, a big room to the right" },
        { P::delay_mix,   "Delay",    colours::rowSpace,    "No echoes to the left, more echoes to the right" },
        { P::master_gain, "Volume",   colours::rowMacro,    "Quieter to the left, louder to the right" },
    };
    for (const auto& d : wanted)
    {
        auto knob = std::make_unique<ParamKnob> (p.apvts, spec (d.param));
        knob->setAccent (d.colour);
        knob->setLarge (true);
        knob->setCaption (d.caption);
        knob->setTitle (d.caption);
        knob->setHelpText (d.tip);
        knob->setTip (d.tip);   // what the pointer says with ? on (the parameter's own text talks about macros and wiring)
        addAndMakeVisible (*knob);
        dials.push_back (std::move (knob));
    }
    pluckButton.setTooltip ("Make it a pluck: every note starts at once and rings out short");
    padButton.setTooltip ("Make it a pad: every note swells in slowly, holds, and fades out long");
    pluckButton.onClick = [this] { makeItA ("pluck"); };
    padButton.onClick = [this] { makeItA ("pad"); };
    addAndMakeVisible (pluckButton);
    addAndMakeVisible (padButton);

    addAndMakeVisible (lifeSwitch);
    lifeSwitch.enableFreeze ([this] { return processor.lifeFrozen(); }, [this] (bool on) { processor.setLifeFrozen (on); });
    lifeSpeed.setAccent (colours::life);
    lifeSpeed.setCaption ("Speed");
    lifeSpeed.setAlpha ((int) p.apvts.getRawParameterValue (paramId (P::life))->load() > 0 ? 1.0f : 0.45f);
    addAndMakeVisible (lifeSpeed);

    openSynthButton.setTooltip ("The advanced screen: the same sound, with every knob");
    openSynthButton.onClick = [this] { if (onOpenSynth) onOpenSynth(); };
    addAndMakeVisible (openSynthButton);

    for (auto& b : kindButtons) quiet (*b);
    quiet (browseButton);
    for (auto* b : { &growButton, &closeButton, &mediumButton, &farButton, &clearMixButton, &keepButton, &pluckButton, &padButton, &openSynthButton })
        quiet (*b);

    processor.labBroadcaster.addChangeListener (this);
    refresh();
}

HomeView::~HomeView()
{
    processor.labBroadcaster.removeChangeListener (this);
    stopTimer();
    soundsViewport.setViewedComponent (nullptr, false);
}

juce::Colour HomeView::kindColour (const juce::String& kindOrCategory) const
{
    for (const auto& k : kKinds) if (kindOrCategory == k.name) return juce::Colour (k.colour);
    const auto kind = tasteKind (kindOrCategory);
    for (const auto& k : kKinds) if (kind == juce::String (k.name).toLowerCase()) return juce::Colour (k.colour);
    if (kind == "drone") return juce::Colour (0xff9ad17b);   // with the textures
    return colours::muted;
}

bool HomeView::showingResults() const noexcept
{
    const auto& lab = processor.lab();
    return ! lab.candidates.empty() || ! lab.history.empty();
}

ParamKnob* HomeView::dial (int paramIndex)
{
    if (lifeSpeed.parameterIndex() == paramIndex) return &lifeSpeed;
    for (auto& d : dials) if (d->parameterIndex() == paramIndex) return d.get();
    return nullptr;
}

//==============================================================================
// Step 1: a kind. A new sound's tree starts here.
void HomeView::pick (const juce::String& kind)
{
    if (processor.isBusy())
        return;
    category = kind;
    note.clear();
    processor.requestFromKind (kind);   // a new sound: its tree starts when the batch does
    refresh();
}

// The kind of sound a fresh batch is, as the lab has it: a batch can be started from the other screen,
// or still be growing when this window is opened again, and then nothing was picked here. ("Pad ideas"
// is how a batch asked for by kind is named.) While the engine is still downloading the lab does not
// have it yet, and it is the tile just clicked.
juce::String HomeView::shownKind() const
{
    if (processor.isDownloading() && category.isNotEmpty())
        return category;
    const auto& seed = processor.lab().seed.name;
    return seed.endsWith (" ideas") ? seed.dropLastCharacters (6) : juce::String();
}

namespace
{
    // A name as a person reads it: an all-lowercase file name ("growling bass") gets capitals.
    juce::String displayName (const juce::File& f)
    {
        auto name = f.getFileNameWithoutExtension();
        if (name != name.toLowerCase())
            return name;
        juce::StringArray words;
        words.addTokens (name, " ", "");
        static const juce::StringArray small { "of", "the", "a", "an", "and", "in", "on", "with", "to" };
        for (int i = 0; i < words.size(); ++i)
            if (words[i].isNotEmpty() && (i == 0 || ! small.contains (words[i])))
                words.set (i, words[i].substring (0, 1).toUpperCase() + words[i].substring (1));
        return words.joinIntoString (" ");
    }
}

// The sounds a player saved themselves: everything in the library that is a sound, except the built-in
// ones (Factory) and the review copies a tuning session leaves (Regrown). Samples, ratings and a skin
// are not sounds at all.
bool HomeView::isPlayersOwn (const juce::File& f)
{
    const auto root = StacksAudioProcessor::libraryRoot();
    for (const char* notTheirs : { "Factory", "Regrown" })
        if (f == root.getChildFile (notTheirs) || f.isAChildOf (root.getChildFile (notTheirs)))
            return false;
    return ! StacksAudioProcessor::holdsNoSounds (f);
}

// Keep this sound: the same save as the Lab's Save and the library's Save here. A name, a folder of the
// player's own (My Sounds first), and for a sound that came from one of their files, a choice between a
// new file and overwriting that one.
void HomeView::showKeepDialog()
{
    const auto root = StacksAudioProcessor::libraryRoot();
    const auto mySounds = root.getChildFile ("My Sounds");
    mySounds.createDirectory();
    std::vector<juce::File> folders;
    juce::StringArray names;
    int selected = 0;
    for (const auto& folder : processor.libraryFolders())
    {
        if (folder != root && ! isPlayersOwn (folder)) continue;
        if (folder == mySounds) selected = (int) folders.size();
        names.add (folder == root ? juce::String ("Library (top level)") : folder.getRelativePathFrom (root));
        folders.push_back (folder);
    }

    const juce::File original (processor.currentPatchFile());
    const bool fromOwnFile = original.existsAsFile() && isPlayersOwn (original);
    const auto originalName = original.getFileNameWithoutExtension();
    if (fromOwnFile)
        for (int i = 0; i < (int) folders.size(); ++i)
            if (folders[(size_t) i] == original.getParentDirectory()) selected = i;

    auto* w = new juce::AlertWindow ("Keep this sound",
                                     fromOwnFile ? "This sound came from \"" + originalName + "\"" + (processor.currentIsEdited() ? " and you've changed it." : ".")
                                                 : juce::String ("Saves exactly what you're hearing, with every change you made."),
                                     juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("name", fromOwnFile ? originalName + " 2" : processor.currentPatchName(), "Name");
    w->addComboBox ("folder", names, "Folder");
    w->getComboBoxComponent ("folder")->setSelectedItemIndex (selected, juce::dontSendNotification);
    w->addButton (fromOwnFile ? "Save as new" : "Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    if (fromOwnFile)
        w->addButton ("Overwrite \"" + originalName + "\"", 2);
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<HomeView> (this), w, folders, original, originalName] (int result)
    {
        auto* self = safe.getComponent();
        if (self == nullptr || result == 0) return;
        juce::File file;
        if (result == 2)
            file = self->processor.savePreset (originalName, original.getParentDirectory(), false);
        else
        {
            const int idx = w->getComboBoxComponent ("folder")->getSelectedItemIndex();
            const auto folder = idx >= 0 && idx < (int) folders.size() ? folders[(size_t) idx] : StacksAudioProcessor::libraryRoot().getChildFile ("My Sounds");
            file = self->processor.savePreset (w->getTextEditorContents ("name"), folder, true);
        }
        self->showKept (file);
    }), true);
}

// After a save: the sound lights up in Your sounds, in view; or the screen says why it could not be saved.
void HomeView::showKept (const juce::File& file)
{
    if (file == juce::File())
    {
        note = "Couldn't keep it: that folder can't be written.";
        refresh();
        return;
    }
    if (note.startsWith ("Couldn't keep")) note.clear();
    browsingBuiltIn = false;
    keptName = file.getFileNameWithoutExtension();
    keptAtMs = juce::Time::getMillisecondCounter();
    rescanSounds();
    for (int i = 0; i < soundsListed(); ++i)
        if (soundListed (i) == keptName)
        {
            soundsViewport.setViewPosition (0, juce::jmax (0, sounds->rowOf (i, false) * kSoundRow - soundsViewport.getHeight() / 2));
            break;
        }
}

// A kind tile: start fresh (five new sounds of that kind), or start from a sound of that kind, a
// starter or one of the player's own, and grow five from it.
void HomeView::showKindMenu (const juce::String& kind, juce::Component& tile)
{
    if (processor.isBusy())
        return;
    const auto root = StacksAudioProcessor::libraryRoot();
    const auto wanted = tasteKind (kind);

    juce::Array<juce::File> starters, mine;
    juce::StringArray folders { kind };
    if (kind == "Texture") folders.add ("Drone");
    for (const auto& folder : folders)
        starters.addArray (root.getChildFile ("Factory").getChildFile (folder).findChildFiles (juce::File::findFiles, false, "*.json"));
    for (const auto& f : root.findChildFiles (juce::File::findFiles, true, "*.json"))
        if (isPlayersOwn (f) && tasteKind (kindWrittenIn (f)) == wanted)
            mine.add (f);
    starters.sort();
    mine.sort();

    std::vector<juce::File> files;   // menu id 100 + index
    auto fill = [&files] (juce::PopupMenu& menu, const juce::Array<juce::File>& from)
    {
        for (const auto& f : from)
        {
            if (menu.getNumItems() >= 60) break;
            menu.addItem (100 + (int) files.size(), displayName (f));
            files.push_back (f);
        }
    };
    juce::PopupMenu fromStarters, fromMine;
    fill (fromStarters, starters);
    fill (fromMine, mine);

    const auto plural = kind.toLowerCase() + (kind == "Keys" ? "" : "s");
    juce::PopupMenu menu;
    menu.addItem (1, "Five new " + plural + ", from scratch");
    menu.addSeparator();
    menu.addSectionHeader ("Or grow five from one of these");
    if (fromMine.getNumItems() > 0)     menu.addSubMenu ("Your " + plural, fromMine);
    else                                menu.addItem (3, "Your " + plural + " (none kept yet)", false);
    if (fromStarters.getNumItems() > 0) menu.addSubMenu ("Built-in " + plural, fromStarters);
    else                                menu.addItem (2, "Built-in " + plural + " (none installed)", false);

    juce::Component::SafePointer<HomeView> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&tile).withMinimumWidth (260),
                        [safe, kind, files] (int result)
                        {
                            if (safe == nullptr || result <= 0) return;
                            if (result == 1) safe->pick (kind);
                            else if (result >= 100 && result - 100 < (int) files.size()) safe->growFromSound (files[(size_t) (result - 100)]);
                        });
}

// The sound becomes the one playing, and five grow from it, as different as the buttons in step 3 say.
void HomeView::growFromSound (const juce::File& file)
{
    if (processor.isBusy())
        return;
    note.clear();
    if (! processor.loadLibraryPatch (file))
    {
        note = "Couldn't open \"" + file.getFileNameWithoutExtension() + "\": the file isn't a sound that can be read.";
        refresh();
        return;
    }
    processor.requestEvolve ("", variation);
    refresh();
}

// Step 3: five more like the one playing (or one that takes something from each sound in the mix).
// While a batch is growing the same button stops it; what has landed stays.
void HomeView::grow()
{
    if (processor.lab().generating) { processor.cancelGeneration(); return; }
    if (processor.isBusy())
        return;
    const auto mix = tree.selection();
    note.clear();
    if (mix.empty()) processor.requestEvolve ("", variation);
    else             processor.requestGrowFrom (mix, variation);
    tree.clearSelection();
    refresh();
}

void HomeView::makeItA (const juce::String& shape)
{
    processor.makeItA (shape);
}

//==============================================================================
// Every sound in one list. First the player's own (everything in the library that is a sound and not
// built in), newest first; then the built-in ones, kind by kind, A to Z. The kind buttons above the
// list narrow both groups to one kind.

void HomeView::rescanSounds()
{
    lastScanMs = juce::Time::getMillisecondCounter();
    scanWanted = false;
    const auto root = StacksAudioProcessor::libraryRoot();
    const auto factory = root.getChildFile ("Factory");
    juce::Array<juce::File> files;
    for (const auto& f : root.findChildFiles (juce::File::findFiles, true, "*.json"))
        if (f.isAChildOf (factory) || isPlayersOwn (f)) files.add (f);

    struct Found { SoundList::Entry entry; juce::int64 modified; int kindOrder; };
    std::vector<Found> mine, builtIn;
    std::map<juce::String, std::pair<juce::int64, juce::String>> kindsNow;   // the files still there, for the next scan
    const auto wantedKind = shownKindFilter.toLowerCase();
    for (const auto& f : files)
    {
        Found one;
        one.modified = f.getLastModificationTime().toMilliseconds();
        one.entry.file = f;
        one.entry.name = displayName (f);
        one.entry.builtIn = f.isAChildOf (factory);
        // The kind is read from the file once and again only when the file changes: a scan happens every
        // few seconds while the screen is up, and opening every file each time is work for nothing.
        const auto path = f.getFullPathName();
        if (const auto known = kindOfFile.find (path); known != kindOfFile.end() && known->second.first == one.modified)
            one.entry.kind = known->second.second;
        else
            one.entry.kind = kindWrittenIn (f);
        if (one.entry.builtIn && one.entry.kind.isEmpty())
            one.entry.kind = f.getParentDirectory().getFileName();   // the folder it ships in says what it is
        kindsNow[path] = { one.modified, one.entry.kind };
        one.entry.colour = kindColour (one.entry.kind);
        one.kindOrder = (int) std::size (kKinds);
        const auto kind = tasteKind (one.entry.kind);
        for (int k = 0; k < (int) std::size (kKinds); ++k)
            if (kind == juce::String (kKinds[k].name).toLowerCase() || (kind == "drone" && juce::String (kKinds[k].name) == "Texture")) one.kindOrder = k;
        if (wantedKind.isNotEmpty() && (one.kindOrder >= (int) std::size (kKinds) || juce::String (kKinds[one.kindOrder].name).toLowerCase() != wantedKind))
            continue;
        (one.entry.builtIn ? builtIn : mine).push_back (std::move (one));
    }
    kindOfFile = std::move (kindsNow);
    std::sort (mine.begin(), mine.end(), [] (const Found& a, const Found& b) { return a.modified != b.modified ? a.modified > b.modified : a.entry.name.compareIgnoreCase (b.entry.name) < 0; });
    std::sort (builtIn.begin(), builtIn.end(), [] (const Found& a, const Found& b) { return a.kindOrder != b.kindOrder ? a.kindOrder < b.kindOrder : a.entry.name.compareIgnoreCase (b.entry.name) < 0; });
    if (mine.size() > 300) mine.resize (300);   // the 300 changed most recently

    using Row = SoundList::Row;
    std::vector<SoundList::Entry> entries;
    auto heading = [&entries] (const juce::String& text, juce::Colour colour) { SoundList::Entry h; h.row = Row::heading; h.name = text; h.colour = colour; entries.push_back (h); };
    auto noteRow = [&entries] (const juce::String& text) { SoundList::Entry n; n.row = Row::note; n.name = text; entries.push_back (n); };
    const auto kindWord = shownKindFilter.isEmpty() ? juce::String ("sounds") : shownKindFilter.toLowerCase() + (shownKindFilter == "Keys" ? "" : "s");

    // Two views, never mixed: the player's own sounds, or the built-in ones (with the kind buttons).
    if (! browsingBuiltIn)
    {
        if (mine.empty())
        {
            noteRow ("Nothing kept yet.");
            noteRow ("When you hear a sound you like,");
            noteRow ("press Keep this sound.");
        }
        for (auto& f : mine) entries.push_back (std::move (f.entry));
    }
    else
    {
        int lastKind = -1;
        for (auto& f : builtIn)
        {
            if (shownKindFilter.isEmpty() && f.kindOrder != lastKind)
            {
                lastKind = f.kindOrder;
                heading (f.kindOrder < (int) std::size (kKinds) ? juce::String (kKinds[f.kindOrder].name) : juce::String ("Other"), f.entry.colour);
            }
            entries.push_back (std::move (f.entry));
        }
        if (builtIn.empty()) noteRow (shownKindFilter.isEmpty() ? "No built-in sounds are installed" : "No built-in " + kindWord);
    }
    juce::ignoreUnused (heading);

    sounds->setEntries (std::move (entries), juce::jmax (10, soundsViewport.getMaximumVisibleWidth()));
    for (auto& b : kindButtons)
    {
        b->setToggleState (b->getProperties()["kind"].toString() == shownKindFilter, juce::dontSendNotification);
        b->setVisible (browsingBuiltIn);
    }
    browseButton.setButtonText (browsingBuiltIn ? juce::String::fromUTF8 ("\xe2\x86\x90  Back to your sounds") : juce::String::fromUTF8 ("Browse built-in sounds  \xe2\x86\x92"));
    browseButton.setTooltip (browsingBuiltIn ? "Back to the sounds you kept" : "The sounds that come with Cuttlefish, by kind: play one, keep it, or grow from it");
    layout();   // (the kind buttons come and go with the view)
    repaint (sidebarArea);
}

int HomeView::soundsListed (bool builtIn) const                 { return sounds->count (builtIn); }
juce::String HomeView::soundListed (int n, bool builtIn) const
{
    const int row = sounds->rowOf (n, builtIn);
    return row >= 0 ? sounds->entries[(size_t) row].file.getFileNameWithoutExtension() : juce::String();
}

void HomeView::showBuiltIn (bool on)
{
    browsingBuiltIn = on;
    soundsViewport.setViewPosition (0, 0);
    rescanSounds();
}

void HomeView::showKind (const juce::String& kind)
{
    shownKindFilter = kind;
    soundsViewport.setViewPosition (0, 0);
    rescanSounds();
}

void HomeView::pickListedSound (int n, bool builtIn)
{
    const int row = sounds->rowOf (n, builtIn);
    if (row >= 0) playSound (sounds->entries[(size_t) row].file);
}

void HomeView::playSound (const juce::File& file)
{
    if (processor.isBusy())
        return;
    note.clear();
    if (! processor.loadLibraryPatch (file))
    {
        note = "Couldn't open \"" + file.getFileNameWithoutExtension() + (file.existsAsFile() ? "\": the file isn't a sound that can be read."
                                                                                              : "\": it isn't there any more.");
        scanWanted = true;   // the list is behind the folder (a file removed or changed outside this window)
    }
    refresh();
}

// The playing sound goes into Your sounds. One that is already there and has not been changed since is
// not kept twice: its row lights up.
void HomeView::keepThisSound()
{
    const juce::File already (processor.currentPatchFile());
    const auto root = StacksAudioProcessor::libraryRoot();
    juce::String kept;
    if (already.existsAsFile() && already.isAChildOf (root) && ! already.isAChildOf (root.getChildFile ("Factory")) && ! processor.currentIsEdited())
        kept = already.getFileNameWithoutExtension();
    else
    {
        const auto file = processor.savePreset (processor.currentPatchName(), root.getChildFile ("My Sounds"), true);
        if (file == juce::File())
        {
            note = "Couldn't keep it: the folder " + root.getChildFile ("My Sounds").getFullPathName() + " can't be written.";
            refresh();
            return;
        }
        kept = file.getFileNameWithoutExtension();
    }
    if (note.startsWith ("Couldn't keep")) note.clear();   // it worked this time
    browsingBuiltIn = false;   // the kept sound is shown where it now is
    keptName = kept;
    keptAtMs = juce::Time::getMillisecondCounter();
    rescanSounds();
    for (int i = 0; i < soundsListed(); ++i)   // the kept one in view
        if (soundListed (i) == kept)
        {
            soundsViewport.setViewPosition (0, juce::jmax (0, sounds->rowOf (i, false) * kSoundRow - soundsViewport.getHeight() / 2));
            break;
        }
}

//==============================================================================
void HomeView::changeListenerCallback (juce::ChangeBroadcaster*)
{
    scanWanted = true;   // something was saved, loaded or grown: the list is looked at again (not on every change: see the timer)
    refresh();
}

void HomeView::visibilityChanged()
{
    if (isShowing() || isVisible())
    {
        scanWanted = true;
        if (! isTimerRunning()) startTimerHz (30);
    }
    else
        stopTimer();
}

void HomeView::refresh()
{
    const auto& lab = processor.lab();
    const bool busy = processor.isBusy();
    const bool anything = showingResults();

    // an attempt that brought nothing says why, if the status says something useful
    if (! busy && ! anything && note.isEmpty())
    {
        const auto status = lab.status.toLowerCase();
        if (status.contains ("fail") || status.contains ("couldn't") || status.contains ("cancel") || status.contains ("stopp") || status.contains ("didn't"))
            note = lab.status;
    }
    if (busy || anything)
        if (note.isNotEmpty() && ! note.startsWith ("Couldn't open") && ! note.startsWith ("Couldn't keep")) note.clear();

    for (auto& t : tiles)
    {
        t->setEnabled (! busy);
        const bool chosen = shownKind() == t->name && (busy || anything) && ! lab.seedIsPatch;
        if (t->chosen != chosen) { t->chosen = chosen; t->repaint(); }
    }
    tree.setVisible (anything || busy);
    if (tree.isVisible()) tree.refresh();

    const int mixed = (int) tree.selection().size();
    juce::StringArray mixNames;
    for (const auto& ref : tree.selection()) if (auto* p = processor.patchAt (ref.first, ref.second)) mixNames.add (p->name);
    mixLabel.setText (mixed == 1 ? "In the mix: " + mixNames.joinIntoString (" + ") + ".  Add another with the + on a block; Grow then takes something from each."
                                 : "In the mix: " + mixNames.joinIntoString (" + ") + ".  Grow makes five sounds that take something from each of them.", juce::dontSendNotification);
    mixLabel.setVisible (mixed > 0 && ! busy);
    clearMixButton.setVisible (mixed > 0 && ! busy);

    growButton.setButtonText (lab.generating ? "Stop" : mixed > 1 ? "Grow five from these " + juce::String (mixed) : "Grow five more like this");
    growButton.setTooltip (lab.generating ? "Stop growing; the sounds that have landed stay"
                           : mixed > 1 ? "Five new sounds that take something from each of the sounds you added with +"
                                       : "Five new sounds based on the one you are hearing. Add more parents with the + on a block.");
    growButton.setEnabled (lab.generating || ! busy);
    for (auto* b : { &closeButton, &mediumButton, &farButton }) b->setEnabled (! busy);

    if (isVisible() && ! isTimerRunning()) startTimerHz (30);
    layout();
    repaint();
}

// Thirty times a second while the screen is up: the words of a growing batch, Life's marks on the dials,
// and the list of sounds when something changed (at most twice a second, and not while a batch grows:
// every setting the engine writes is a change).
void HomeView::timerCallback()
{
    const auto& lab = processor.lab();
    if (lab.generating || processor.isDownloading())
    {
        const float p = lab.progress;
        const char* words = p < 0.3f ? "listening" : p < 0.6f ? "sketching" : p < 0.85f ? "shaping" : "tuning";
        const auto text = lab.generating ? juce::String (words) + "   " + juce::String ((int) lab.candidates.size()) + " of " + juce::String (StacksAudioProcessor::kAiPatchesPerBatch)
                                           + (lab.liveWrites.isEmpty() ? juce::String() : "   " + lab.liveWrites[lab.liveWrites.size() - 1])
                                         : juce::String();
        if (text != stageText) { stageText = text; repaint (step2Row); }
    }
    else if (stageText.isNotEmpty()) { stageText.clear(); repaint (step2Row); }

    // The dials Life is moving wear its colour, like the knobs of the advanced screen.
    const bool lifeOn = (int) processor.apvts.getRawParameterValue (paramId (P::life))->load() > 0;
    const bool live = ! processor.calmMode() && processor.audioRunning();
    for (auto& d : dials)
    {
        const bool byLife = lifeOn && processor.lifeMoves (d->parameterIndex());
        d->setMovedByLife (byLife);
        if (byLife && live) d->setLiveValue (processor.liveValue (d->parameterIndex())); else d->clearLiveValue();
    }
    lifeSpeed.setAlpha (lifeOn ? 1.0f : 0.45f);   // it does nothing while Life is off, and says so; it can still be set

    // The list follows the folder: at once when this window changed something, and every few seconds
    // anyway, for a sound kept on another track or a file moved in Finder.
    const auto now = juce::Time::getMillisecondCounter();
    if (! lab.generating && isShowing() && ((scanWanted && now - lastScanMs > 500) || now - lastScanMs > 4000))
        rescanSounds();
    if (keptName.isNotEmpty())
    {
        if (now - keptAtMs >= 1600) keptName.clear();
        sounds->repaint();
    }
}

//==============================================================================
juce::Rectangle<int> HomeView::tourArea (const juce::String& what) const
{
    juce::Rectangle<int> r;
    auto unite = [&r] (juce::Rectangle<int> b) { r = r.isEmpty() ? b : r.getUnion (b); };
    if (what == "tiles")          for (const auto& t : tiles) unite (t->getBounds());
    else if (what == "blocks")    r = showingResults() ? getLocalArea (&tree, tree.blocksArea()).getIntersection (treeArea) : treeArea;
    else if (what == "variation") { unite (closeButton.getBounds()); unite (mediumButton.getBounds()); unite (farButton.getBounds()); }
    else if (what == "grow")      r = growButton.getBounds();
    else if (what == "dials")     r = dialsArea;
    else if (what == "shape")     r = shapeRow;
    else if (what == "life")      r = lifeArea;
    else if (what == "sounds")    r = soundsArea;
    else if (what == "keep")      r = keepButton.getBounds();
    else if (what == "open")      r = openSynthButton.getBounds();
    return r.isEmpty() ? treeArea : r;
}

std::vector<std::pair<juce::String, juce::Rectangle<int>>> HomeView::skinPieces() const
{
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> out;
    if (! tiles.empty()) out.emplace_back ("tile-" + tiles.front()->name.toLowerCase() + ".png", tiles.front()->getBounds());
    if (tree.isVisible())
        for (const auto& p : tree.skinPieces()) out.emplace_back (p.first, getLocalArea (&tree, p.second));
    return out;
}

//==============================================================================
void HomeView::resized()
{
    layout();
    if (! getLocalBounds().isEmpty())
        rescanSounds();   // the player's sounds are there as soon as the screen is; the list is as wide as its column
}

void HomeView::layout()
{
    auto r = getLocalBounds();
    if (r.isEmpty())
        return;
    sidebarArea = r.removeFromLeft (kSidebarW);
    r.removeFromLeft (kGap);
    panelArea = r.removeFromRight (kPanelW);
    r.removeFromRight (kGap);
    middleArea = r;

    // ---- the left: a title, Keep, the two tabs, the list
    {
        auto s = sidebarArea.reduced (10, 10);
        s.removeFromTop (26);   // "Your sounds" or "Built-in sounds", painted
        browseButton.setBounds (s.removeFromBottom (32));
        s.removeFromBottom (8);
        keepButton.setBounds (s.removeFromTop (38));
        s.removeFromTop (10);
        for (int line = 0; line < 2 && browsingBuiltIn; ++line)   // All Pad Keys Bass / Lead Pluck Bell Texture
        {
            auto chips = s.removeFromTop (22);
            const int w = (chips.getWidth() - 3 * 3) / 4;
            for (int i = line * 4; i < line * 4 + 4 && i < (int) kindButtons.size(); ++i)
            {
                kindButtons[(size_t) i]->setBounds (chips.removeFromLeft (w));
                chips.removeFromLeft (3);
            }
            s.removeFromTop (3);
        }
        if (browsingBuiltIn) s.removeFromTop (3);
        soundsArea = s;
        soundsViewport.setBounds (s);
    }

    // ---- the middle: three steps down a line
    {
        auto m = middleArea;
        step1Row = m.removeFromTop (kStepH);
        auto tileRow = m.removeFromTop (72).withTrimmedLeft (kGutter);
        const int gap = 8, n = (int) tiles.size();
        const int tileW = n > 0 ? (tileRow.getWidth() - gap * (n - 1)) / n : 0;
        for (int i = 0; i < n; ++i)
            tiles[(size_t) i]->setBounds (tileRow.getX() + i * (tileW + gap), tileRow.getY(), tileW, tileRow.getHeight());
        m.removeFromTop (12);
        step2Row = m.removeFromTop (kStepH);
        infoRow = m.removeFromTop (20).withTrimmedLeft (kGutter);
        m.removeFromTop (4);

        step3Row = m.removeFromBottom (44);
        m.removeFromBottom (8);
        if (mixLabel.isVisible())
        {
            auto tray = m.removeFromBottom (26).withTrimmedLeft (kGutter);
            clearMixButton.setBounds (tray.removeFromRight (64).reduced (0, 2));
            tray.removeFromRight (8);
            mixLabel.setBounds (tray);
        }
        treeArea = m.withTrimmedLeft (kGutter);
        tree.setBounds (treeArea);

        auto bar = step3Row.withTrimmedLeft (kGutter);
        growButton.setBounds (bar.removeFromLeft (juce::jmin (270, bar.getWidth() / 2)).reduced (0, 3));
        bar.removeFromLeft (150);   // "How different?", painted
        for (auto* b : { &closeButton, &mediumButton, &farButton })
            b->setBounds (bar.removeFromLeft (juce::jmin (84, juce::jmax (40, bar.getWidth() / 3))).reduced (1, 6));
    }

    // ---- the right: the dials, Pluck and Pad, Life
    {
        auto p = panelArea.reduced (14, 10);
        p.removeFromTop (30);   // "Make it yours", painted
        dialsArea = p.removeFromTop (2 * 124);
        const int cols = 3, cellW = dialsArea.getWidth() / cols, cellH = dialsArea.getHeight() / 2;
        for (int i = 0; i < (int) dials.size(); ++i)
            dials[(size_t) i]->setBounds (dialsArea.getX() + (i % cols) * cellW, dialsArea.getY() + (i / cols) * cellH, cellW, cellH);
        p.removeFromTop (10);
        shapeRow = p.removeFromTop (64);
        {
            auto row = shapeRow.withTrimmedTop (24);   // "Make it a", painted above
            const int w = (row.getWidth() - 10) / 2;
            pluckButton.setBounds (row.removeFromLeft (w));
            row.removeFromLeft (10);
            padButton.setBounds (row);
        }
        p.removeFromTop (18);
        openSynthButton.setBounds (p.removeFromBottom (36));
        p.removeFromBottom (12);
        lifeArea = p;
        {
            auto l = lifeArea;
            l.removeFromTop (44);   // "Life" and what it does, painted
            lifeSwitch.setBounds (l.removeFromTop (30));
            l.removeFromTop (8);
            lifeSpeed.setBounds (l.removeFromLeft (112).removeFromTop (juce::jmin (118, l.getHeight())));
        }
    }
}

void HomeView::paintStep (juce::Graphics& g, juce::Rectangle<int> row, int number, const juce::String& title, const juce::String& detail, juce::Colour detailColour) const
{
    // the number in a disc on the line that joins the steps
    const auto disc = juce::Rectangle<float> (22.0f, 22.0f).withCentre ({ (float) row.getX() + 13.0f, (float) row.getCentreY() });
    g.setColour (colours::accent);
    g.fillEllipse (disc);
    g.setColour (colours::background);
    g.setFont (StacksLookAndFeel::font (13.0f, true));
    g.drawText (juce::String (number), disc.toNearestInt(), juce::Justification::centred);

    auto text = row.withTrimmedLeft (kGutter);
    g.setColour (colours::text);
    const auto titleFont = StacksLookAndFeel::font (17.0f, true);
    g.setFont (titleFont);
    const int titleW = juce::jmin (text.getWidth(), (int) std::ceil (juce::GlyphArrangement::getStringWidth (titleFont, title)) + 14);
    g.drawText (title, text.removeFromLeft (titleW), juce::Justification::centredLeft, true);
    if (detail.isNotEmpty())
    {
        g.setColour (detailColour);
        g.setFont (StacksLookAndFeel::font (13.0f));
        g.drawText (detail, text, juce::Justification::centredLeft, true);
    }
}

void HomeView::paint (juce::Graphics& g)
{
    const auto& lab = processor.lab();
    const bool busy = processor.isBusy();
    const bool anything = showingResults();
    const bool preparing = processor.isDownloading() && ! lab.generating;

    // ---- the left --------------------------------------------------------------
    StacksLookAndFeel::drawCard (g, sidebarArea.toFloat(), 8.0f);
    g.setColour (colours::text);
    g.setFont (StacksLookAndFeel::font (16.0f, true));
    g.drawText (browsingBuiltIn ? "Built-in sounds" : "Your sounds", sidebarArea.reduced (12, 10).removeFromTop (24), juce::Justification::centredLeft);

    // ---- the middle: 1, 2, 3 down a line ------------------------------------------
    {
        const float x = (float) middleArea.getX() + 13.0f;
        g.setColour (colours::accent.withAlpha (0.35f));
        g.fillRect (juce::Rectangle<float> (x - 1.0f, (float) step1Row.getCentreY(), 2.0f, (float) (step3Row.getCentreY() - step1Row.getCentreY())));
    }
    paintStep (g, step1Row, 1, "Pick a kind of sound", note.isNotEmpty() ? note : juce::String ("Five new ones grow below, just for you."), note.isNotEmpty() ? colours::accent : colours::muted);

    juce::StringArray mixNames;
    for (const auto& ref : lab.currentParents) if (auto* p = processor.patchAt (ref.first, ref.second)) mixNames.add (p->name);
    const juce::String mixText = mixNames.size() > 1 ? mixNames.joinIntoString (" + ") : juce::String();
    const auto kind = shownKind();
    const juce::String growing = mixText.isNotEmpty() ? "Growing from " + mixText : lab.seedIsPatch ? "Growing from \"" + lab.seed.name + "\""
                               : "Growing " + (kind.isNotEmpty() ? kind.toLowerCase() + " " : juce::String()) + "sounds";
    const juce::String title2 = preparing ? juce::String ("Getting Cuttlefish ready") : lab.generating ? growing : anything ? juce::String ("Pick the one you like") : juce::String ("Your sounds grow here");
    const juce::String detail2 = preparing ? (lab.status.isNotEmpty() ? lab.status : juce::String ("Downloading the sound engine. This happens once."))
                               : lab.generating ? stageText
                               : anything ? juce::String ("Click a block to hear it, then play the keys.") : juce::String();
    paintStep (g, step2Row, 2, title2, detail2, colours::muted);

    g.setFont (StacksLookAndFeel::font (12.5f));
    g.setColour (colours::muted);
    if (lab.auditioned >= 0 && lab.auditioned < (int) lab.candidates.size())
    {
        // the sound's own words about itself, when a designer wrote them (the stand-in engine's read like a parts list)
        const auto& heard = lab.candidates[(size_t) lab.auditioned];
        const auto words = heard.isGrown() ? heard.description.upToFirstOccurrenceOf (" (", false, false) : juce::String();
        g.drawText (words.isNotEmpty() ? heard.name + ":  " + words : "You are hearing " + heard.name + ".", infoRow, juce::Justification::centredLeft, true);
    }
    else if (anything && ! busy)
        g.drawText ("Drag the empty space to look back at earlier sounds. The + on a block adds it to a mix.", infoRow, juce::Justification::centredLeft, true);

    if (! tree.isVisible())
    {
        // nothing grown yet: the place where it will be
        const auto area = treeArea.toFloat().reduced (1.0f);
        g.setColour (colours::muted.withAlpha (0.28f));
        const float dashes[] = { 6.0f, 6.0f };
        juce::Path outline, dashed;
        outline.addRoundedRectangle (area, 10.0f);
        juce::PathStrokeType (1.2f).createDashedStroke (dashed, outline, dashes, 2);
        g.fillPath (dashed);
        g.setColour (colours::muted);
        g.setFont (StacksLookAndFeel::font (15.0f));
        g.drawFittedText ("Pick a kind above and five new sounds grow here.\nOr grow five more like \"" + processor.currentPatchName() + "\", the sound you are hearing, with the button below.",
                          treeArea.reduced (30), juce::Justification::centred, 4);
    }

    paintStep (g, step3Row, 3, {}, {}, colours::muted);
    g.setColour (colours::muted);
    g.setFont (StacksLookAndFeel::font (13.0f));
    g.drawText ("How different?", juce::Rectangle<int> (growButton.getRight() + 14, step3Row.getY(), 132, step3Row.getHeight()), juce::Justification::centredRight, true);

    // ---- the right -----------------------------------------------------------------
    StacksLookAndFeel::drawCard (g, panelArea.toFloat(), 8.0f);
    auto p = panelArea.reduced (14, 10);
    g.setColour (colours::text);
    g.setFont (StacksLookAndFeel::font (16.0f, true));
    g.drawText ("Make it yours", p.removeFromTop (26), juce::Justification::centredLeft);
    g.setColour (colours::muted);
    g.setFont (StacksLookAndFeel::font (12.5f));
    g.drawText ("Make it a", shapeRow.withHeight (20), juce::Justification::centredLeft);

    g.setColour (colours::outline);
    g.fillRect (juce::Rectangle<int> (panelArea.getX() + 14, lifeArea.getY() - 9, panelArea.getWidth() - 28, 1));
    auto l = lifeArea;
    g.setColour (colours::text);
    g.setFont (StacksLookAndFeel::font (16.0f, true));
    g.drawText ("Life", l.removeFromTop (22), juce::Justification::centredLeft);
    g.setColour (colours::muted);
    g.setFont (StacksLookAndFeel::font (12.5f));
    g.drawText ("The sound keeps changing while you play. Freeze keeps what you find.", l.removeFromTop (20), juce::Justification::centredLeft, true);
    // beside the Speed dial: what it does, in a sentence
    {
        const auto beside = juce::Rectangle<int> (lifeSpeed.getRight() + 8, lifeSpeed.getY() + 6, panelArea.getRight() - 14 - lifeSpeed.getRight() - 8, juce::jmax (0, lifeSpeed.getHeight() - 12));
        g.drawFittedText ("Speed is how fast it changes: slow to the left, a new sound every blink to the right.\n\nEverything Life is changing shows in green.", beside, juce::Justification::centredLeft, 7);
    }
}

} // namespace stacks
