#pragma once
#include "Touch.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include "Palette.h"
#include "Latency.h"
#include <map>

// Stills of plugin editors, captured the first time each plugin is opened and kept on disk.
// a still in a card: a tall one fills the width from its top (a module shows whole); a wide one (most plugin
// editors) shows whole, centred over a darkened copy of itself filling the card
void drawStill (juce::Graphics&, const juce::Image& still, juce::Rectangle<float> area);

class ThumbStore
{
public:
    explicit ThumbStore (juce::File folder) : dir (std::move (folder)) {}
    juce::Image get (const juce::PluginDescription&);
    void put (const juce::PluginDescription&, const juce::Image&);
    bool has (const juce::PluginDescription& d) { return get (d).isValid(); }
    // whether it has a still at all, without decoding the PNG (the About counts them for every plugin)
    bool hasStill (const juce::PluginDescription& d) const;
    int generation() const { return gen; }   // changes with every new still, so scaled copies know to redo themselves

    // for the picker's background thread: the still from disk only (no memory cache, no rendering) -- a captured one,
    // or a built-in's panel once it has been rendered to disk (keyed by the app's version, so a redesign redoes it)
    juce::Image loadFromDisk (const juce::PluginDescription&) const;
    // the picker's card colour: a built-in's faceplate colour, or one sampled once from a plugin's still and kept in
    // card-colours.txt (transparent while not known yet)
    juce::Colour cardColour (const juce::PluginDescription&);
    void setCardColour (const juce::PluginDescription&, juce::Colour);
    bool hasStillOnDisk (const juce::PluginDescription& d) const { return fileFor (d).existsAsFile(); }
    static juce::String stillKey (const juce::PluginDescription&);   // the same for a plugin's mono and stereo versions
    bool builtinNeedsRender (const juce::PluginDescription&) const;   // a built-in whose panel isn't on disk yet
    void renderBuiltinToDisk (const juce::PluginDescription&);        // message thread: render its panel, keep it

private:
    juce::File fileFor (const juce::PluginDescription&) const;
    juce::File builtinFileFor (const juce::PluginDescription&) const;
    juce::File dir;
    std::map<juce::String, juce::Image> cache;   // includes misses, so the disk is asked once
    std::map<juce::String, juce::Colour> colours;
    bool coloursLoaded = false;
    int gen = 0;
};

// Favourite plugins, kept as identifier strings in a text file.
class Favourites
{
public:
    explicit Favourites (juce::File f) : file (std::move (f)) { ids.addLines (file.loadFileAsString()); ids.removeEmptyStrings(); }
    bool contains (const juce::PluginDescription& d) const { return ids.contains (d.createIdentifierString()); }
    void toggle (const juce::PluginDescription& d)
    {
        const auto id = d.createIdentifierString();
        if (ids.contains (id)) ids.removeString (id); else ids.add (id);
        file.replaceWithText (ids.joinIntoString ("\n"));
    }

private:
    juce::File file;
    juce::StringArray ids;
};

// "Dynamics", "EQ", "Reverb"... from the plugin's VST3 category, falling back to its name.
juce::String pluginType (const juce::PluginDescription&);

// Search box + plugin list grouped by type + a preview of the hovered plugin's still.
// Shown as an overlay over the whole main window.
class PluginPicker : public juce::Component, private juce::KeyListener
{
public:
    // the manual's screenshots: cards are made as they're painted (normally they're made between frames)
    static inline bool bakeImmediately = false;
    enum class Variant { all, mono, stereo };
    enum class SortKey { type, name, latency, maker };   // the picker's column sort
    PluginPicker (const juce::Array<juce::PluginDescription>& plugins, ThumbStore&, Favourites&, const LatencyStore&, const juce::String& title, Variant,
                  std::function<void (const juce::PluginDescription&)> onPick, std::function<void()> onClose);
    ~PluginPicker() override;

    void focusSearch() { if (! cards && ! touchUi()) search.grabKeyboardFocus(); }
    // --manual-shots: picks a plugin exactly as a click would, so an insert can be tested without a mouse
    bool pickMatchingForTest (const juce::String& text);
    // the touch that opens the picker must not also pick the row under it: ignore clicks for a moment
    bool clickReady() const { return juce::Time::getMillisecondCounterHiRes() - openedAt > 300.0; }
    void setSearchText (const juce::String& t) { search.setText (t, true); }
    static void setSort (SortKey, bool descending);   // the column sort, for every picker from now on
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    struct Columns { juce::Rectangle<int> name, type, latency, maker; };   // in list coordinates, for one row
    static Columns columnsFor (juce::Rectangle<int> row);
    struct Row { bool header = false; int item = -1; juce::String label; int count = 0; bool collapsed = false; };
    class List;
    friend class List;

    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void refilter (bool keepView = false);
    void pick (int item);
    void close();
    void moveSelection (int delta);
    int previewItem() const { return hoverItem >= 0 ? hoverItem : (selectedRow >= 0 ? rows[(size_t) selectedRow].item : -1); }

    juce::Array<juce::PluginDescription> all;
    juce::StringArray types;
    ThumbStore& thumbs;
    Favourites& favourites;
    const LatencyStore& latencies;
    juce::String title;
    std::function<void (const juce::PluginDescription&)> onPick;
    std::function<void()> onClose;

    const bool cards;   // touch mode: a grid of plugin cards, no search box (no on-screen keyboard)
    Variant variant;
    juce::TextButton allBtn { "Todos"_t }, monoBtn { "Mono" }, stereoBtn { "Estéreo"_t };
    CentredTextEditor search;
    juce::Viewport viewport;
    std::unique_ptr<TouchScroller> scroller;   // touch mode
    std::unique_ptr<List> list;
    std::vector<Row> rows;
    int selectedRow = -1, hoverItem = -1;
    double openedAt = 0.0;                 // the opening touch must not pick a row
    juce::Rectangle<int> titleRow;   // cards: where the title goes
    juce::Rectangle<int> panel, preview, columnHeader;
};
