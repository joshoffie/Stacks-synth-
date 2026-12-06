#include "LibraryPanel.h"
#include <map>
#include "Controls.h"

namespace stacks
{

namespace
{
    constexpr int kFolderRowH = 28, kPatchRowH = 44;
    juce::String heart() { return juce::String::fromUTF8 ("\xe2\x99\xa5"); }
}

//==============================================================================
class LibraryPanel::Row : public juce::Component
{
public:
    Row (juce::File f, bool folder) : file (std::move (f)), isFolder (folder)
    {
        name = file.getFileNameWithoutExtension();
        if (! isFolder)
        {
            const auto parsed = juce::JSON::parse (file.loadFileAsString());
            isSound = Patch::looksLikePatch (parsed);
            if (auto p = isSound ? Patch::fromVar (parsed) : std::optional<Patch>())
            {
                if (p->name.isNotEmpty()) name = p->name;
                description = p->description;
                category = p->category;
                favourite = p->favourite;
                tags = p->tags;
            }
            heartButton.setButtonText (heart());
            heartButton.setTitle ("Favorite " + name);
            heartButton.setTooltip ("Favorite");
            heartButton.onClick = [this] { if (onHeart) onHeart(); };
            addAndMakeVisible (heartButton);
            menuButton.setButtonText ("...");
            menuButton.setTooltip ("Move or delete");
            menuButton.onClick = [this] { if (onMenu) onMenu(); };
            addAndMakeVisible (menuButton);
        }
    }

    void setLoaded (bool isLoaded)
    {
        loaded = isLoaded;
        heartButton.setColour (juce::TextButton::buttonColourId, favourite ? colours::accent : colours::panel);
        repaint();
    }

    void resized() override
    {
        if (isFolder) return;
        auto r = getLocalBounds().reduced (6, 4);
        heartButton.setBounds (r.removeFromRight (28).withHeight (24));
        r.removeFromRight (4);
        menuButton.setBounds (r.removeFromRight (30).withHeight (24));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && ! isFolder) { if (onMenu) onMenu(); return; }
        if (onOpen) onOpen();
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        setTitle ((isFolder ? "Open folder " : "Load patch ") + name);
        return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::button,
            juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this] { if (onOpen) onOpen(); }));
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().reduced (2).toFloat();
        if (isFolder)
        {
            g.setColour (colours::card.brighter (0.05f));
            g.fillRoundedRectangle (r, 5.0f);
            g.setColour (juce::Colour (0xff7fa7d8));
            g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
            g.drawText (juce::String::fromUTF8 ("\xe2\x96\xb8  ") + name, getLocalBounds().reduced (10, 0), juce::Justification::centredLeft, true);
            return;
        }

        g.setColour (loaded ? colours::accentDim : colours::card);
        g.fillRoundedRectangle (r, 5.0f);
        if (loaded)
        {
            g.setColour (colours::accent);
            g.drawRoundedRectangle (r.reduced (0.75f), 5.0f, 1.2f);
        }
        auto area = getLocalBounds().reduced (10, 5).withTrimmedRight (70);
        auto title = area.removeFromTop (17);
        g.setColour (colours::text);
        g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
        const int w = juce::jmin (title.getWidth() - 60, juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), name) + 4);
        g.drawText (name, title.removeFromLeft (w), juce::Justification::centredLeft, true);
        if (category.isNotEmpty())
        {
            g.setColour (colours::accent);
            g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
            g.drawText (category.toUpperCase(), title.withTrimmedLeft (6), juce::Justification::centredLeft, true);
        }
        // tags as small chips, right-aligned on the title row
        float tx = (float) title.getRight();
        g.setFont (juce::Font (juce::FontOptions (9.5f)));
        for (int i = tags.size(); --i >= 0;)
        {
            const float w = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), tags[i]) + 10.0f;
            tx -= w + 4.0f;
            if (tx < (float) title.getX() + 70.0f) break;
            juce::Rectangle<float> chip (tx, (float) title.getY() + 2.0f, w, 13.0f);
            g.setColour (colours::panel.brighter (0.15f));
            g.fillRoundedRectangle (chip, 6.5f);
            g.setColour (colours::muted);
            g.drawText (tags[i], chip.toNearestInt(), juce::Justification::centred, false);
        }
        g.setColour (colours::muted);
        g.setFont (juce::Font (juce::FontOptions (11.0f)));
        g.drawText (description, area, juce::Justification::topLeft, true);
    }

    juce::File file;
    bool isFolder = false, favourite = false, loaded = false;
    bool isSound = false;   // the file is a preset (other JSON in the library is not listed)
    juce::String name, description, category;
    juce::StringArray tags;
    juce::TextButton heartButton, menuButton;
    std::function<void()> onOpen, onHeart, onMenu;
};

//==============================================================================
LibraryPanel::~LibraryPanel() = default;

LibraryPanel::LibraryPanel (StacksAudioProcessor& p) : processor (p)
{
    pathLabel.setFont (juce::Font (juce::FontOptions (11.5f, juce::Font::bold)));
    pathLabel.setColour (juce::Label::textColourId, colours::text);
    addAndMakeVisible (pathLabel);

    upButton.setTooltip ("Up one folder");
    upButton.onClick = [this] { openFolder (processor.libraryFolder().getParentDirectory()); };
    addAndMakeVisible (upButton);

    newFolderButton.onClick = [this] { newFolder(); };
    addAndMakeVisible (newFolderButton);

    revealButton.setTooltip ("Show this folder in the Finder");
    revealButton.onClick = [this] { processor.libraryFolder().revealToUser(); };
    addAndMakeVisible (revealButton);

    saveHereButton.setTooltip ("Save the sound you're hearing into this folder");
    saveHereButton.onClick = [this] { saveHere(); };
    addAndMakeVisible (saveHereButton);

    favouritesOnly.setButtonText (heart());
    favouritesOnly.setTooltip ("Show favorites only");
    favouritesOnly.setClickingTogglesState (true);
    favouritesOnly.setColour (juce::TextButton::buttonOnColourId, colours::accent);
    favouritesOnly.onClick = [this] { showFavouritesOnly = favouritesOnly.getToggleState(); refresh(); };
    addAndMakeVisible (favouritesOnly);

    playOnClick.setTooltip ("Play on pick: off by default. On, picking a preset or a block plays one note of it (low for a bass) so you can browse without the keyboard.");
    playOnClick.setClickingTogglesState (true);
    playOnClick.setColour (juce::TextButton::buttonOnColourId, colours::accent);
    playOnClick.setToggleState (processor.previewOnClick(), juce::dontSendNotification);
    playOnClick.onClick = [this] { processor.setPreviewOnClick (playOnClick.getToggleState()); };
    addAndMakeVisible (playOnClick);

    emptyLabel.setText ("Nothing here yet. Save here puts the sound you're hearing into this folder.", juce::dontSendNotification);
    emptyLabel.setFont (juce::Font (juce::FontOptions (11.5f)));
    emptyLabel.setColour (juce::Label::textColourId, colours::muted);
    emptyLabel.setJustificationType (juce::Justification::centredTop);
    addChildComponent (emptyLabel);

    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    refresh();
}

void LibraryPanel::openFolder (const juce::File& folder)
{
    const auto root = StacksAudioProcessor::libraryRoot();
    if (folder == root || folder.isAChildOf (root))
        processor.setLibraryFolder (folder);
}

void LibraryPanel::newFolder()
{
    auto* w = new juce::AlertWindow ("New folder", "Name for the new folder inside " + processor.libraryFolder().getFileName() + ":", juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("name", "", "Name");
    w->addButton ("Create", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<LibraryPanel> (this), w] (int result)
    {
        auto* self = safe.getComponent();
        if (self != nullptr && result == 1)
        {
            const auto typed = w->getTextEditorContents ("name").trim();
            const auto name = typed.isEmpty() ? juce::String() : StacksAudioProcessor::fileNameFor (typed);
            if (name.isNotEmpty())
            {
                const auto folder = self->processor.libraryFolder().getChildFile (name);
                if (! folder.createDirectory())
                    juce::NativeMessageBox::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon)
                                                           .withTitle ("Couldn't create that folder").withMessage (folder.getFullPathName()).withButton ("OK"), nullptr);
                else
                    self->openFolder (folder);
            }
        }
    }), true);
}

void LibraryPanel::saveHere()
{
    const auto current = processor.currentPatch();
    const juce::File original (current.filePath);
    const bool fromPreset = original.existsAsFile();
    const auto originalName = original.getFileNameWithoutExtension();

    auto* w = new juce::AlertWindow ("Save preset here", "Into " + (processor.libraryFolder() == StacksAudioProcessor::libraryRoot() ? juce::String ("the library") : processor.libraryFolder().getFileName()), juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("name", fromPreset ? originalName + " 2" : processor.currentPatchName(), "Name");
    w->addButton (fromPreset ? "Save as new" : "Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    if (fromPreset)
        w->addButton ("Overwrite \"" + originalName + "\"", 2);
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<LibraryPanel> (this), w, original, originalName] (int result)
    {
        auto* self = safe.getComponent();
        if (self == nullptr) return;
        if (result == 2)
            self->processor.savePreset (originalName, original.getParentDirectory(), false);
        else if (result == 1)
            self->processor.savePreset (w->getTextEditorContents ("name"), self->processor.libraryFolder(), true);
        self->refresh();
    }), true);
}

void LibraryPanel::confirmDelete (const juce::File& file)
{
    juce::NativeMessageBox::showAsync (juce::MessageBoxOptions()
                                           .withIconType (juce::MessageBoxIconType::WarningIcon)
                                           .withTitle ("Move to Trash?")
                                           .withMessage ("Move \"" + file.getFileNameWithoutExtension() + "\" to the Trash?")
                                           .withButton ("Move to Trash")
                                           .withButton ("Cancel"),
                                       [safe = juce::Component::SafePointer<LibraryPanel> (this), file] (int result)
                                       {
                                           auto* self = safe.getComponent();
                                           if (self != nullptr && result == 0)   // the first button, Move to Trash (JUCE counts from 0)
                                           {
                                               if (! file.moveToTrash())
                                                   juce::NativeMessageBox::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon)
                                                                                          .withTitle ("Couldn't move that to the Trash").withMessage (file.getFullPathName()).withButton ("OK"), nullptr);
                                               self->refresh();
                                           }
                                       });
}

void LibraryPanel::editTags (const juce::File& file)
{
    auto current = Patch::fromJson (file.loadFileAsString());
    auto* w = new juce::AlertWindow ("Tags", "Words a producer would search for, separated by commas.", juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("tags", current ? current->tags.joinIntoString (", ") : juce::String(), "Tags");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<LibraryPanel> (this), w, file] (int result)
    {
        auto* self = safe.getComponent();
        if (self == nullptr || result != 1) return;
        juce::StringArray tags;
        tags.addTokens (w->getTextEditorContents ("tags").toLowerCase(), ",", "");
        tags.trim();
        tags.removeEmptyStrings();
        tags.removeDuplicates (true);
        self->processor.setFileTags (file, tags);
        self->refresh();
    }), true);
}

void LibraryPanel::showMenuFor (const juce::File& file)
{
    // The menu can still be open when the window is closed (a host does not put it away): each item
    // asks whether this panel is still there before it touches it.
    juce::Component::SafePointer<LibraryPanel> safe (this);
    juce::PopupMenu menu;
    menu.addItem ("Edit tags...", [safe, file] { if (safe != nullptr) safe->editTags (file); });
    juce::PopupMenu moveTo;
    const auto root = StacksAudioProcessor::libraryRoot();
    for (const auto& folder : processor.libraryFolders())   // every folder that holds sounds
    {
        if (folder == file.getParentDirectory()) continue;
        const auto label = folder == root ? juce::String ("(top level)") : folder.getRelativePathFrom (root);
        moveTo.addItem (label, [safe, file, folder]
        {
            const auto target = folder.getNonexistentChildFile (file.getFileNameWithoutExtension(), ".json", false);
            if (file.moveFileTo (target) && safe != nullptr)
                safe->refresh();
        });
    }
    menu.addSubMenu ("Move to", moveTo);
    menu.addSeparator();
    menu.addItem ("Move to Trash", [safe, file] { if (safe != nullptr) safe->confirmDelete (file); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this));
}

void LibraryPanel::refresh()
{
    const auto folder = processor.libraryFolder();
    const auto root = StacksAudioProcessor::libraryRoot();
    pathLabel.setText (folder == root ? juce::String ("Library") : folder.getRelativePathFrom (root).replaceCharacter ('/', '>'), juce::dontSendNotification);
    upButton.setEnabled (folder != root);

    auto folders = folder.findChildFiles (juce::File::findDirectories, false);
    folders.removeIf ([] (const juce::File& f) { return StacksAudioProcessor::holdsNoSounds (f); });   // samples, ratings, a skin: not presets
    folders.sort();
    auto files = folder.findChildFiles (juce::File::findFiles, false, "*.json");
    files.removeIf ([] (const juce::File& f) { return StacksAudioProcessor::holdsNoSounds (f); });     // the theme, a skin's manifest
    files.sort();
    const auto loadedPath = processor.currentPatchFile();

    // The lab broadcasts several times a second while a batch grows (and on every drawn LFO point).
    // Reading and parsing every preset again each time stalled the window, and a heart or "..." button
    // destroyed between press and release never fired. The rows are rebuilt only when what they show
    // has changed: the folder, a file in it, the loaded sound or a filter.
    {
        juce::String signature = folder.getFullPathName() + "\n" + loadedPath + "\n" + (showFavouritesOnly ? "fav" : "all") + "\n" + activeTag;
        for (const auto& f : folders) signature << "\nd " << f.getFileName();
        for (const auto& f : files)   signature << "\n" << f.getFileName() << " " << f.getLastModificationTime().toMilliseconds() << " " << f.getSize();
        if (signature == shownSignature)
            return;
        shownSignature = signature;
    }

    rows.clear();
    for (const auto& f : folders)
    {
        auto row = std::make_unique<Row> (f, true);
        row->onOpen = [this, f] { openFolder (f); };
        list.addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }

    // Tag chips for this folder: the most common tags, click one to filter.
    std::map<juce::String, int> counts;
    std::vector<std::unique_ptr<Row>> patchRows;
    for (const auto& f : files)
    {
        auto row = std::make_unique<Row> (f, false);
        if (! row->isSound)
            continue;   // JSON that is not a preset
        for (const auto& t : row->tags) ++counts[t];
        patchRows.push_back (std::move (row));
    }
    std::vector<std::pair<juce::String, int>> ranked (counts.begin(), counts.end());
    std::sort (ranked.begin(), ranked.end(), [] (const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    tagButtons.clear();
    if (activeTag.isNotEmpty() && counts.find (activeTag) == counts.end()) activeTag.clear();
    for (size_t i = 0; i < ranked.size() && i < 8; ++i)
    {
        auto b = std::make_unique<juce::TextButton> (ranked[i].first);
        b->setClickingTogglesState (false);
        b->setToggleState (ranked[i].first == activeTag, juce::dontSendNotification);
        b->setTooltip ("Show only presets tagged '" + ranked[i].first + "' (" + juce::String (ranked[i].second) + ")");
        const auto tag = ranked[i].first;
        b->onClick = [this, tag] { activeTag = activeTag == tag ? juce::String() : tag; refresh(); };
        addAndMakeVisible (*b);
        tagButtons.push_back (std::move (b));
    }

    for (auto& row : patchRows)
    {
        const auto f = row->file;
        if (showFavouritesOnly && ! row->favourite)
            continue;
        if (activeTag.isNotEmpty() && ! row->tags.contains (activeTag))
            continue;
        row->setLoaded (loadedPath == f.getFullPathName());
        row->onOpen  = [this, f]
        {
            if (! processor.loadLibraryPatch (f))
                juce::NativeMessageBox::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon)
                                                       .withTitle ("Couldn't open that preset").withMessage (f.getFileName() + " isn't a readable Cuttlefish preset.").withButton ("OK"), nullptr);
            refresh();
        };
        row->onHeart = [this, f] { processor.toggleFavouriteFile (f); refresh(); };
        row->onMenu  = [this, f] { showMenuFor (f); };
        list.addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }
    emptyLabel.setVisible (rows.empty());
    resized();
}

void LibraryPanel::paint (juce::Graphics&) {}

void LibraryPanel::resized()
{
    // Two rows: where you are (the folder's whole name, never cut short), then what you can do.
    auto r = getLocalBounds();
    auto top = r.removeFromTop (24);
    upButton.setBounds (top.removeFromLeft (28));
    top.removeFromLeft (6);
    revealButton.setBounds (top.removeFromRight (104));
    top.removeFromRight (4);
    pathLabel.setBounds (top);
    r.removeFromTop (4);
    auto actions = r.removeFromTop (24);
    playOnClick.setBounds (actions.removeFromLeft (48));
    actions.removeFromLeft (4);
    favouritesOnly.setBounds (actions.removeFromLeft (30));
    newFolderButton.setBounds (actions.removeFromRight (88));
    actions.removeFromRight (4);
    saveHereButton.setBounds (actions.removeFromRight (84));
    r.removeFromTop (6);
    if (! tagButtons.empty())
    {
        auto chips = r.removeFromTop (20);
        for (auto& b : tagButtons)
        {
            const int w = juce::jmin (110, juce::GlyphArrangement::getStringWidthInt (juce::Font (juce::FontOptions (11.0f)), b->getButtonText()) + 18);
            if (chips.getWidth() < w) break;
            b->setBounds (chips.removeFromLeft (w).reduced (1, 1));
            chips.removeFromLeft (3);
        }
        r.removeFromTop (4);
    }
    viewport.setBounds (r);
    emptyLabel.setBounds (r.reduced (10, 20));

    const int width = juce::jmax (1, viewport.getWidth() - (viewport.isVerticalScrollBarShown() ? viewport.getScrollBarThickness() : 0));
    int y = 0;
    for (auto& row : rows)
    {
        const int h = row->isFolder ? kFolderRowH : kPatchRowH;
        row->setBounds (0, y, width, h);
        y += h;
    }
    list.setSize (width, juce::jmax (1, y));
}

} // namespace stacks
