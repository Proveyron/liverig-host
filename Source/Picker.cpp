#include "Picker.h"
#include "Palette.h"
#include "Overlay.h"
#include "BuiltinPlugins.h"
#include "Touch.h"
#include "HardwarePanel.h"
#include <set>

using namespace juce;
using namespace Palette;

//==============================================================================
// one still for a plugin's mono and stereo versions (they look the same): the name without its "Mono" / "Stereo"
static String stillName (const PluginDescription& d)
{
    auto n = d.name.trim();
    for (auto suffix : { " Mono/Stereo", " Mono", " Stereo", " (Mono)", " (Stereo)", " (mono)", " (stereo)", " - Mono", " - Stereo", " mono", " stereo" })
        if (n.endsWith (suffix)) { n = n.dropLastCharacters ((int) strlen (suffix)).trim(); break; }
    return d.pluginFormatName + "|" + d.manufacturerName + "|" + n;
}

String ThumbStore::stillKey (const PluginDescription& d) { return stillName (d); }

bool ThumbStore::hasStill (const PluginDescription& d) const
{
    // LiveRig's own units draw their own panel, so they always have one
    if (d.pluginFormatName == LiveRigPluginFormat::formatName)
        return true;
    return fileFor (d).existsAsFile();
}

File ThumbStore::fileFor (const PluginDescription& d) const
{
    return dir.getChildFile ("s2-" + String::toHexString (stillName (d).hashCode64()) + ".png");
}

Image ThumbStore::get (const PluginDescription& d)
{
    // the mono and stereo versions share a still, and its cache entry: one captured, both have it
    const auto key = d.pluginFormatName == LiveRigPluginFormat::formatName ? d.createIdentifierString() : stillName (d);
    if (auto it = cache.find (key); it != cache.end())
        return it->second;
    // LiveRig's analog-style units draw their own panel; no capture needed
    auto img = d.pluginFormatName == LiveRigPluginFormat::formatName ? LiveRigPluginFormat::still (d) : ImageFileFormat::loadFrom (fileFor (d));
    cache[key] = img;
    return img;
}

Colour ThumbStore::cardColour (const PluginDescription& d)
{
    if (d.pluginFormatName == LiveRigPluginFormat::formatName)   // a built-in: its faceplate, from the design itself
        if (const auto* spec = hw::specFor (d.fileOrIdentifier.fromFirstOccurrenceOf (":", false, false)))
            return spec->face;
    if (! coloursLoaded)
    {
        coloursLoaded = true;
        for (auto line : StringArray::fromLines (dir.getChildFile ("card-colours.txt").loadFileAsString()))
            if (line.contains ("="))
                colours[line.upToLastOccurrenceOf ("=", false, false)] = Colour::fromString (line.fromLastOccurrenceOf ("=", false, false));
    }
    if (auto it = colours.find (d.createIdentifierString()); it != colours.end()) return it->second;
    return {};
}

void ThumbStore::setCardColour (const PluginDescription& d, Colour c)
{
    colours[d.createIdentifierString()] = c;
    dir.createDirectory();
    dir.getChildFile ("card-colours.txt").appendText (d.createIdentifierString() + "=" + c.toString() + "\n");
}

File ThumbStore::builtinFileFor (const PluginDescription& d) const
{
    return dir.getChildFile ("lr-" + String::toHexString (d.createIdentifierString().hashCode64()) + "-" + String (JUCE_APPLICATION_VERSION_STRING) + ".png");
}

bool ThumbStore::builtinNeedsRender (const PluginDescription& d) const
{
    return d.pluginFormatName == LiveRigPluginFormat::formatName && ! builtinFileFor (d).existsAsFile();
}

Image ThumbStore::loadFromDisk (const PluginDescription& d) const
{
    const auto f = d.pluginFormatName == LiveRigPluginFormat::formatName ? builtinFileFor (d) : fileFor (d);
    return f.existsAsFile() ? ImageFileFormat::loadFrom (f) : Image();
}

void ThumbStore::renderBuiltinToDisk (const PluginDescription& d)
{
    const auto img = get (d);   // renders the panel (cached in memory too)
    if (! img.isValid()) return;
    dir.createDirectory();
    const auto f = builtinFileFor (d);
    const auto tmp = f.withFileExtension ("tmp");
    tmp.deleteFile();
    if (auto out = tmp.createOutputStream())
    {
        PNGImageFormat().writeImageToStream (img, *out);
        out.reset();
        tmp.moveFileTo (f);   // whole or not at all: the background thread never reads half a file
    }
}

void ThumbStore::put (const PluginDescription& d, const Image& img)
{
    dir.createDirectory();
    auto f = fileFor (d);
    f.deleteFile();
    if (auto out = f.createOutputStream())
        PNGImageFormat().writeImageToStream (img, *out);
    cache[d.pluginFormatName == LiveRigPluginFormat::formatName ? d.createIdentifierString() : stillName (d)] = img;
    ++gen;
}

void drawStill (Graphics& g, const Image& img, Rectangle<float> area)
{
    // like CSS background-size: cover, centred both ways: the card filled, the overflow cut evenly
    if (! img.isValid() || area.isEmpty()) return;
    g.setImageResamplingQuality (Graphics::highResamplingQuality);
    g.drawImage (img, area, RectanglePlacement::centred | RectanglePlacement::fillDestination);
}

//==============================================================================
static const StringArray& typeOrder()
{
    static const StringArray order { "Dinâmica"_t, "EQ", "Reverb", "Delay", "Modulação"_t, "Distorção e saturação"_t,
                                     "Afinação"_t, "Restauração"_t, "Espacial"_t, "Análise"_t, "Instrumentos"_t, "Outros"_t };
    return order;
}

String pluginType (const PluginDescription& d)
{
    const auto cat = d.category.toLowerCase();
    const auto name = d.name.toLowerCase();
    if (d.isInstrument || cat.contains ("instrument") || cat.contains ("synth"))
        return "Instrumentos"_t;

    // VST3 categories first ("Fx|Dynamics", "Fx|Reverb"...), then words in the name
    struct Rule { const char* type; StringArray categoryWords, nameWords; };
    static const Rule rules[] = {
        { "Restauração", { "restoration" }, { "denoise", "de-noise", "noise", "clarity", "everclean", "declick", "de-click", "dereverb", "nr" } },
        { "Reverb", { "reverb" }, { "reverb", "verb", "plate", "chamber", "room", "hall", "abbey", "h-reverb", "rverb", "trueverb" } },
        { "Delay", { "delay" }, { "delay", "echo", "h-delay", "supertap", "tape delay" } },
        { "Dinâmica", { "dynamics" }, { "comp", "limit", "gate", "expander", "de-ess", "deess", "1176", "la-2a", "la2a", "cla-2a",
                                        "cla-3a", "cla-76", "transient", "maxx", "rvox", "rcomp", "c1 ", "c4", "c6", "dbx", "distressor",
                                        "vari-mu", "smack", "ssl g", "api 2500", "puigchild", "fairchild", "dyn", "leveler", "vocal rider", "bass rider" } },
        { "EQ", { "eq", "filter" }, { "eq", "equal", "pultec", "q10", "q8", "filter", "pro-q" } },
        { "Modulação", { "modulation" }, { "chorus", "flang", "phaser", "tremolo", "vibrato", "doubler", "enigma", "metaflanger" } },
        { "Distorção e saturação", { "distortion" }, { "saturat", "distort", "drive", "tape", "amp", "j37", "kramer", "abbey road tg", "decapitator" } },
        { "Afinação", { "pitch" }, { "pitch", "tune", "melodyne", "soundshifter", "octaver" } },
        { "Espacial", { "spatial", "surround" }, { "stereo", "imager", "s1", "pan", "wider", "center", "nx" } },
        { "Análise", { "analyzer", "analyser", "tools" }, { "meter", "analy", "scope", "paz", "wlm" } },
    };

    StringArray tokens;
    tokens.addTokens (cat, "|", {});
    for (auto& r : rules)
        for (auto& t : tokens)
            for (auto& w : r.categoryWords)
                if (t.trim() == w || (t.contains (w) && w.length() > 3))
                    return String::fromUTF8 (r.type);
    for (auto& r : rules)
        for (auto& w : r.nameWords)
            if (name.contains (w))
                return String::fromUTF8 (r.type);
    return "Outros"_t;
}

//==============================================================================
// sections the user folded and the sort column, remembered for the whole session (and across picker openings)
static StringArray collapsedSections;
static PluginPicker::SortKey sortKey = PluginPicker::SortKey::type;
static bool sortDescending = false;

void PluginPicker::setSort (SortKey key, bool descending)
{
    sortKey = key;
    sortDescending = descending;
}

PluginPicker::Columns PluginPicker::columnsFor (Rectangle<int> r)
{
    Columns c;
    r.removeFromRight (10);
    c.maker = r.removeFromRight (120);
    r.removeFromRight (8);
    c.latency = r.removeFromRight (62);
    r.removeFromRight (10);
    c.type = r.removeFromRight (128);
    r.removeFromRight (8);
    c.name = r.withTrimmedLeft (28);
    return c;
}

class PluginPicker::List : public Component, private Timer
{
public:
    static int rowH() { return touchUi() ? 40 : 24; }   // a finger needs more than a mouse row
    static constexpr int HEADER_H = 40, GAP = 10;
    explicit List (PluginPicker& p) : owner (p) {}

    //==========================================================================
    // card mode: section headers across the width, then the plugins as cards in a grid
    struct Cell { int row; Rectangle<int> r; };
    std::vector<Cell> cells;
    float pixelScale = 0.0f;             // the screen's physical pixels per point, from the last paint
    int contentHeight = 0;

    // small cards, no pictures: each in the plugin's own colour (a built-in's faceplate, a captured editor's average)
    void layoutCards (int width)
    {
        cells.clear();
        const bool touch = touchUi();
        const int cols = jmax (3, (width - GAP) / (touch ? 108 : 176));   // three across even on a narrow phone
        const int cw = (width - GAP * (cols + 1)) / cols, chh = touch ? 66 : 58;
        int y = 4, col = 0;
        for (int i = 0; i < (int) owner.rows.size(); ++i)
        {
            if (owner.rows[(size_t) i].header)
            {
                if (col > 0) { y += chh + GAP; col = 0; }
                cells.push_back ({ i, { 0, y, width, HEADER_H } });
                y += HEADER_H + 6;
                continue;
            }
            cells.push_back ({ i, { GAP + col * (cw + GAP), y, cw, chh } });
            if (++col == cols) { col = 0; y += chh + GAP; }
        }
        if (col > 0) y += chh + GAP;
        contentHeight = y + GAP;
    }

    static Rectangle<int> starBox (Rectangle<int> box) { return box.removeFromTop (30).removeFromRight (30); }

    // a card: its colour, the name, the maker and latency, the star -- a fill and some text, nothing to load
    void paintCard (Graphics& g, int item, Rectangle<int> r)
    {
        const auto& d = owner.all.getReference (item);
        auto bgc = owner.thumbs.cardColour (d);
        if (bgc.isTransparent())
        {
            bgc = cardDim;
            requestColour (item);
        }
        const auto rf = r.toFloat();
        g.setGradientFill (ColourGradient (bgc.brighter (0.12f), 0, rf.getY(), bgc.darker (0.18f), 0, rf.getBottom(), false));
        g.fillRoundedRectangle (rf, 6.0f);
        g.setColour (Colours::black.withAlpha (0.35f));
        g.drawRoundedRectangle (rf.reduced (0.5f), 6.0f, 1.0f);
        const bool light = bgc.getPerceivedBrightness() > 0.62f;
        const auto ink = light ? Colour (0xff18181b) : Colour (0xfff4f4f5), ink2 = ink.withAlpha (0.66f);
        auto t = rf.reduced (9.0f, 7.0f);
        t.removeFromRight (20.0f);   // the star's corner
        g.setColour (ink);
        g.setFont (FontOptions (13.0f, Font::bold));
        g.drawFittedText (d.name, t.removeFromTop (t.getHeight() * 0.6f).toNearestInt(), Justification::topLeft, 2, 0.85f);
        String sub = d.manufacturerName;
        if (const double lat = owner.latencies.get (d); lat >= 0.05) sub << "  " << LatencyStore::format (lat);
        g.setColour (ink2);
        g.setFont (FontOptions (10.5f));
        g.drawText (sub, t, Justification::bottomLeft, true);
        const bool fav = owner.favourites.contains (d);
        const auto sb = starBox (r).toFloat().reduced (6.0f);
        Path star;
        star.addStar (sb.getCentre(), 5, 3.6f, 8.0f, -MathConstants<float>::halfPi * 0.2f);
        g.setColour (fav ? amber : ink.withAlpha (0.55f));
        if (fav) g.fillPath (star); else g.strokePath (star, PathStrokeType (1.2f));
    }

    // a captured plugin's colour: its still read and averaged once on a background thread, then kept
    void requestColour (int item)
    {
        const auto& d = owner.all.getReference (item);
        const auto key = d.createIdentifierString();
        if (asked.count (key) > 0 || ! owner.thumbs.hasStillOnDisk (d)) return;
        asked.insert (key);
        SafePointer<List> safe (this);
        auto& thumbs = owner.thumbs;
        const auto desc = d;
        pool.addJob ([safe, desc, &thumbs, alive = alive]
        {
            if (! *alive) return;
            const auto still = thumbs.loadFromDisk (desc);
            if (! still.isValid()) return;
            // the average of a 16 x 16 copy, leaning toward the editor's background (the most common tone)
            const auto small = still.rescaled (16, 16, Graphics::mediumResamplingQuality);
            double r = 0, gg = 0, b = 0;
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 16; ++x) { const auto c = small.getPixelAt (x, y); r += c.getFloatRed(); gg += c.getFloatGreen(); b += c.getFloatBlue(); }
            const auto avg = Colour::fromFloatRGBA ((float) (r / 256.0), (float) (gg / 256.0), (float) (b / 256.0), 1.0f);
            MessageManager::callAsync ([safe, desc, avg]
            {
                if (safe == nullptr) return;
                safe->owner.thumbs.setCardColour (desc, avg);
                safe->repaint();
            });
        });
    }
    ThreadPool pool { ThreadPoolOptions{}.withNumberOfThreads (1).withThreadName ("LiveRig picker colours") };
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
    std::set<String> asked;
    ~List() override { *alive = false; pool.removeAllJobs (true, 3000); }

    void paintCards (Graphics& g)
    {
        const auto area = g.getClipBounds();
        for (const auto& c : cells)
        {
            if (! c.r.intersects (area)) continue;
            const auto& row = owner.rows[(size_t) c.row];
            if (row.header)
            {
                Path chevron;
                const float cx = 18.0f, cy = (float) c.r.getCentreY();
                if (row.collapsed) chevron.addTriangle (cx - 4.0f, cy - 7.0f, cx - 4.0f, cy + 7.0f, cx + 6.0f, cy);
                else chevron.addTriangle (cx - 7.0f, cy - 4.0f, cx + 7.0f, cy - 4.0f, cx, cy + 6.0f);
                g.setColour (blue);
                g.fillPath (chevron);
                g.setFont (FontOptions (15.0f, Font::bold));
                g.drawText (row.label.toUpperCase().replace (String::fromUTF8 ("ç"), String::fromUTF8 ("Ç")), c.r.withTrimmedLeft (36), Justification::centredLeft, false);
                g.setColour (dim);
                g.setFont (FontOptions (13.0f));
                g.drawText (String (row.count), c.r.withTrimmedRight (12), Justification::centredRight, false);
                g.setColour (off);
                g.fillRect (c.r.withTop (c.r.getBottom() - 1));
                continue;
            }
            paintCard (g, row.item, c.r);
        }
    }
    void timerCallback() override { stopTimer(); }

    const Cell* cellAt (Point<int> p) const
    {
        for (const auto& c : cells)
            if (c.r.contains (p)) return &c;
        return nullptr;
    }

    void paint (Graphics& g) override
    {
        if (owner.cards)
        {
            paintCards (g);
            return;
        }
        const auto area = g.getClipBounds();
        for (int i = jmax (0, area.getY() / rowH()); i < (int) owner.rows.size() && i * rowH() < area.getBottom(); ++i)
        {
            const auto& row = owner.rows[(size_t) i];
            auto r = Rectangle<int> (0, i * rowH(), getWidth(), rowH());
            if (row.header)
            {
                g.setColour (bg);
                g.fillRect (r);
                // chevron: right when folded, down when open
                Path chevron;
                const float cx = 14.0f, cy = (float) r.getCentreY();
                if (row.collapsed) chevron.addTriangle (cx - 3.0f, cy - 5.0f, cx - 3.0f, cy + 5.0f, cx + 4.0f, cy);
                else chevron.addTriangle (cx - 5.0f, cy - 3.0f, cx + 5.0f, cy - 3.0f, cx, cy + 4.0f);
                g.setColour (blue);
                g.fillPath (chevron);
                g.setFont (FontOptions (12.0f, Font::bold));
                g.drawText (row.label.toUpperCase().replace ("ç"_t, "Ç"_t), r.withTrimmedLeft (28), Justification::centredLeft, false);
                g.setColour (dim);
                g.setFont (FontOptions (11.0f));
                g.drawText (String (row.count), r.withTrimmedRight (10), Justification::centredRight, false);
                continue;
            }
            const auto& d = owner.all.getReference (row.item);
            const bool selected = i == owner.selectedRow, hovered = row.item == owner.hoverItem;
            if (selected || hovered)
            {
                g.setColour (selected ? blue.darker (0.3f) : card);
                g.fillRect (r);
            }
            // favourite star: click it (or right-click the row) to toggle
            const bool fav = owner.favourites.contains (d);
            Path star;
            star.addStar ({ 13.0f, (float) r.getCentreY() }, 5, 3.0f, 7.0f, -MathConstants<float>::halfPi * 0.2f);
            if (fav)
            {
                g.setColour (amber);
                g.fillPath (star);
            }
            else
            {
                g.setColour (hovered || selected ? dim : off);
                g.strokePath (star, PathStrokeType (1.0f));
            }
            const auto col = columnsFor (r);
            g.setColour (text);
            g.setFont (FontOptions (13.0f));
            g.drawText (d.name, col.name, Justification::centredLeft, true);
            g.setColour (selected ? text : blue.withAlpha (0.85f));
            g.setFont (FontOptions (11.0f));
            g.drawText (owner.types[row.item], col.type, Justification::centredLeft, true);
            if (const double lat = owner.latencies.get (d); lat >= 0.0)
            {
                g.setColour (lat < 0.05 ? (selected ? text : dim) : amber);
                g.drawText (LatencyStore::format (lat), col.latency, Justification::centredRight, false);
            }
            g.setColour (selected ? text : dim);
            g.drawText (d.manufacturerName, col.maker, Justification::centredLeft, true);
        }
    }

    int rowAt (int y) const { return jlimit (-1, (int) owner.rows.size() - 1, y / rowH()); }

    void mouseMove (const MouseEvent& e) override
    {
        if (owner.cards) return;
        const int r = rowAt (e.y);
        const int item = r >= 0 && ! owner.rows[(size_t) r].header ? owner.rows[(size_t) r].item : -1;
        if (item != owner.hoverItem)
        {
            owner.hoverItem = item;
            repaint();
            owner.repaint (owner.preview);
        }
    }

    void mouseExit (const MouseEvent&) override
    {
        if (owner.cards) return;
        owner.hoverItem = -1;
        repaint();
        owner.repaint (owner.preview);
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (! owner.clickReady()) return;   // the touch that opened the picker, not a choice
        if (e.mouseWasDraggedSinceMouseDown()) return;   // a scroll (or a flick), not a tap
        if (owner.cards)
        {
            // a tap, not the end of a scroll
            if (e.mouseWasDraggedSinceMouseDown()) return;
            const auto* c = cellAt (e.getPosition());
            if (c == nullptr) return;
            const auto& row = owner.rows[(size_t) c->row];
            if (row.header)
            {
                if (collapsedSections.contains (row.label)) collapsedSections.removeString (row.label);
                else collapsedSections.add (row.label);
                owner.refilter (true);
                return;
            }
            if (starBox (c->r).contains (e.getPosition()))
            {
                owner.favourites.toggle (owner.all.getReference (row.item));
                owner.refilter (true);
                return;
            }
            owner.pick (row.item);
            return;
        }
        const int r = rowAt (e.y);
        if (r < 0)
            return;
        if (owner.rows[(size_t) r].header)
        {
            const auto& label = owner.rows[(size_t) r].label;
            if (collapsedSections.contains (label)) collapsedSections.removeString (label);
            else collapsedSections.add (label);
            owner.refilter (true);
            if (! owner.cards) owner.search.grabKeyboardFocus();
            return;
        }
        const int item = owner.rows[(size_t) r].item;
        if (e.x < 26 || e.mods.isPopupMenu())
        {
            owner.favourites.toggle (owner.all.getReference (item));
            owner.refilter (true);
            if (! owner.cards) owner.search.grabKeyboardFocus();
            return;
        }
        owner.pick (item);
    }

    PluginPicker& owner;
};

//==============================================================================
// 'm' for the mono build of a plugin ("C6 Mono", "... (m)"), 's' for the stereo one, 0 otherwise.
// "Mono/Stereo" (mono in, stereo out) counts as mono: it's what goes on a mono source.
static char variantOf (const String& name)
{
    const auto n = name.toLowerCase().trim();
    if (n.endsWith (" mono") || n.endsWith ("(m)") || n.endsWith ("mono/stereo") || n.endsWith ("(m/s)")) return 'm';
    if (n.endsWith (" stereo") || n.endsWith ("(s)")) return 's';
    return 0;
}

static bool pickerCards()
{
    if (! touchUi()) return false;   // the PC's rows, columns and search
    if (auto* d = Desktop::getInstance().getDisplays().getPrimaryDisplay())
        return d->userArea.getWidth() < 900;   // a phone: cards; a tablet: the same rows as the PC
    return true;
}

PluginPicker::PluginPicker (const Array<PluginDescription>& plugins, ThumbStore& t, Favourites& f, const LatencyStore& l, const String& heading, Variant v,
                            std::function<void (const PluginDescription&)> pickCb, std::function<void()> closeCb)
    : all (plugins), thumbs (t), favourites (f), latencies (l), title (heading), cards (pickerCards()), variant (v), onPick (std::move (pickCb)), onClose (std::move (closeCb))
{
    openedAt = Time::getMillisecondCounterHiRes();
    for (auto& d : all)
        types.add (pluginType (d));

    search.setTextToShowWhenEmpty ("Buscar plugins, fabricantes ou tipos..."_t, dim);
    search.setColour (TextEditor::backgroundColourId, dark);
    search.setColour (TextEditor::textColourId, text);
    search.setColour (TextEditor::outlineColourId, off);
    search.setColour (TextEditor::focusedOutlineColourId, blue);
    search.setFont (FontOptions (ModalMetrics::fontSize));
    search.setIndents (10, 7);
    search.onTextChange = [this] { refilter(); };
    search.addKeyListener (this);
    if (! cards)
        addAndMakeVisible (search);

    for (auto [b, mode0] : { std::pair<TextButton*, Variant> { &allBtn, Variant::all }, { &monoBtn, Variant::mono }, { &stereoBtn, Variant::stereo } })
    {
        b->setRadioGroupId (1);
        b->setClickingTogglesState (true);
        b->setTriggeredOnMouseDown (true);
        b->setColour (TextButton::buttonOnColourId, blue.darker (0.3f));
        b->setToggleState (variant == mode0, dontSendNotification);
        b->setWantsKeyboardFocus (false);
        b->onClick = [this, b, mode = mode0] { if (b->getToggleState()) { variant = mode; refilter(); } };
        addAndMakeVisible (b);
    }

    list = std::make_unique<List> (*this);
    viewport.setViewedComponent (list.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (cards ? 6 : 8);
    if (touchUi())
        scroller = std::make_unique<TouchScroller> (viewport);   // swipe to scroll (with a glide); a tap picks
    addAndMakeVisible (viewport);
    setWantsKeyboardFocus (true);
    addKeyListener (this);
    refilter();
}

PluginPicker::~PluginPicker() { search.removeKeyListener (this); }

void PluginPicker::refilter (bool keepView)
{
    StringArray words;
    words.addTokens (search.getText().toLowerCase(), " ", {});
    words.removeEmptyStrings();

    // favourites first, then grouped by type in a fixed order, alphabetical inside each group
    const auto previous = selectedRow >= 0 && selectedRow < (int) rows.size() ? rows[(size_t) selectedRow].item : -1;
    const auto viewPos = viewport.getViewPosition();
    rows.clear();

    auto passes = [&] (int i)
    {
        const char var = variantOf (all.getReference (i).name);
        if ((variant == Variant::mono && var == 's') || (variant == Variant::stereo && var == 'm'))
            return false;   // the other build of the same plugin
        const auto hay = (all.getReference (i).name + " " + all.getReference (i).manufacturerName + " " + types[i]).toLowerCase();
        for (auto& w : words)
            if (! hay.contains (w)) return false;
        return true;
    };
    // the chosen column, then the name; unknown latencies always go last
    auto less = [this] (int a, int b)
    {
        const auto& da = all.getReference (a);
        const auto& db = all.getReference (b);
        int cmp = 0;
        if (sortKey == SortKey::latency)
        {
            const double la = latencies.get (da), lb = latencies.get (db);
            if ((la < 0) != (lb < 0)) return lb < 0;
            cmp = la < lb ? -1 : (la > lb ? 1 : 0);
        }
        else if (sortKey == SortKey::maker)
            cmp = da.manufacturerName.compareIgnoreCase (db.manufacturerName);
        if (sortDescending && (sortKey == SortKey::latency || sortKey == SortKey::maker))
            cmp = -cmp;
        if (cmp == 0)
            cmp = da.name.compareNatural (db.name) * (sortDescending && sortKey == SortKey::name ? -1 : 1);
        return cmp < 0;
    };
    auto addGroup = [&] (const String& label, Array<int>& items)
    {
        if (items.isEmpty())
            return;
        std::sort (items.begin(), items.end(), less);
        // folded sections show only their header, unless a search is running
        const bool folded = words.isEmpty() && collapsedSections.contains (label);
        rows.push_back ({ true, items[0], label, items.size(), folded });
        if (! folded)
            for (int i : items)
                rows.push_back ({ false, i, {} });
    };

    // favourites first; then grouped by type (in a fixed order) when sorting by type, else one sorted list
    Array<int> favs;
    for (int i = 0; i < all.size(); ++i)
        if (favourites.contains (all.getReference (i)) && passes (i))
            favs.add (i);
    addGroup ("Favoritos"_t, favs);
    if (sortKey == SortKey::type)
    {
        StringArray groups (typeOrder());
        if (sortDescending)
            std::reverse (groups.begin(), groups.end());
        for (auto& type : groups)
        {
            Array<int> items;
            for (int i = 0; i < all.size(); ++i)
                if (types[i] == type && passes (i))
                    items.add (i);
            addGroup (type, items);
        }
    }
    else
    {
        Array<int> items;
        for (int i = 0; i < all.size(); ++i)
            if (passes (i))
                items.add (i);
        addGroup ("Todos os plugins"_t, items);
    }

    selectedRow = -1;
    for (size_t i = 0; i < rows.size(); ++i)
        if (! rows[i].header && (! keepView || rows[i].item == previous)) { selectedRow = (int) i; break; }
    if (! keepView)
        hoverItem = -1;
    if (cards)
    {
        list->layoutCards (jmax (100, viewport.getMaximumVisibleWidth()));
        list->setSize (jmax (100, viewport.getMaximumVisibleWidth()), list->contentHeight);
    }
    else
        list->setSize (jmax (100, viewport.getMaximumVisibleWidth()), (int) rows.size() * List::rowH());
    viewport.setViewPosition (keepView ? viewPos : Point<int>());
    list->repaint();
    repaint (preview);
}

void PluginPicker::moveSelection (int delta)
{
    int r = selectedRow;
    for (int i = r + delta; i >= 0 && i < (int) rows.size(); i += delta)
        if (! rows[(size_t) i].header) { r = i; break; }
    if (r == selectedRow || r < 0)
        return;
    selectedRow = r;
    hoverItem = -1;
    const int y = r * List::rowH();
    const auto view = viewport.getViewArea();
    if (y < view.getY() + List::rowH()) viewport.setViewPosition (0, jmax (0, y - List::rowH()));   // keep its group header in view
    else if (y + List::rowH() > view.getBottom()) viewport.setViewPosition (0, y + List::rowH() - view.getHeight());
    list->repaint();
    repaint (preview);
}

bool PluginPicker::keyPressed (const KeyPress& k, Component*)
{
    if (k == KeyPress::escapeKey) { close(); return true; }
    if (k == KeyPress::downKey) { moveSelection (1); return true; }
    if (k == KeyPress::upKey) { moveSelection (-1); return true; }
    if (k == KeyPress::returnKey)
    {
        if (selectedRow >= 0)
            pick (rows[(size_t) selectedRow].item);
        return true;
    }
    return false;
}

bool PluginPicker::pickMatchingForTest (const String& text)
{
    for (int i = 0; i < all.size(); ++i)
        if (all[i].name.containsIgnoreCase (text))
        {
            pick (i);
            return true;
        }
    return false;
}

void PluginPicker::pick (int item)
{
    auto d = all[item];
    auto cb = onPick;
    close();
    if (cb) cb (d);
}

void PluginPicker::close()
{
    if (onClose) onClose();   // the owner deletes us asynchronously
}

void PluginPicker::mouseDown (const MouseEvent& e)
{
    if (! panel.contains (e.getPosition()) || Overlay::closeBox (panel).contains (e.getPosition()))
    {
        close();
        return;
    }
    if (! columnHeader.contains (e.getPosition()))
        return;
    // click a column to sort by it, again to reverse
    const auto col = columnsFor (columnHeader.withWidth (viewport.getMaximumVisibleWidth()));
    const auto p = e.getPosition();
    SortKey key = SortKey::name;
    if (col.type.contains (p)) key = SortKey::type;
    else if (col.latency.contains (p)) key = SortKey::latency;
    else if (col.maker.contains (p)) key = SortKey::maker;
    sortDescending = key == sortKey ? ! sortDescending : false;
    sortKey = key;
    refilter();
    repaint (columnHeader);
    if (! cards) search.grabKeyboardFocus();
}

void PluginPicker::resized()
{
    if (cards)
    {
        // the whole screen: title and the mono/stereo filter on top, the cards below
        panel = getLocalBounds().reduced (getWidth() < 1100 ? 6 : 24);
        auto r = panel.reduced (10);
        auto top = r.removeFromTop (ModalMetrics::buttonHeight);
        top.removeFromRight (46);   // the close box
        if (panel.getWidth() < 600)   // narrow: the title has the first row, the filter the second
        {
            titleRow = top;
            top = r.removeFromTop (ModalMetrics::buttonHeight);
            const int w = top.getWidth() / 3;
            allBtn.setBounds (top.removeFromLeft (jmin (w, fittedButtonWidth (allBtn))).reduced (2, 0));
            monoBtn.setBounds (top.removeFromLeft (jmin (w, fittedButtonWidth (monoBtn))).reduced (2, 0));
            stereoBtn.setBounds (top.removeFromLeft (fittedButtonWidth (stereoBtn)).reduced (2, 0));
        }
        else
        {
            stereoBtn.setBounds (top.removeFromRight (fittedButtonWidth (stereoBtn)));
            top.removeFromRight (4);
            monoBtn.setBounds (top.removeFromRight (fittedButtonWidth (monoBtn)));
            top.removeFromRight (4);
            allBtn.setBounds (top.removeFromRight (fittedButtonWidth (allBtn)));
            titleRow = top;
        }
        r.removeFromTop (8);
        preview = columnHeader = {};
        viewport.setBounds (r);
        list->layoutCards (viewport.getMaximumVisibleWidth());
        list->setSize (viewport.getMaximumVisibleWidth(), list->contentHeight);
        return;
    }
    // the PC: most of the window, the still beside the list large enough to read the plugin's face
    panel = getLocalBounds().withSizeKeepingCentre (jmin (1560, getWidth() - 40), jmin (1000, getHeight() - 40));
    auto r = panel.reduced (14);
    r.removeFromTop (30);
    auto top = r.removeFromTop (ModalMetrics::buttonHeight);
    stereoBtn.setBounds (top.removeFromRight (90));
    monoBtn.setBounds (top.removeFromRight (82));
    allBtn.setBounds (top.removeFromRight (70));
    top.removeFromRight (10);
    search.setBounds (top);
    r.removeFromTop (10);
    // on a narrow (phone) screen, and on any touch screen, the list gets the whole width: a finger can't hover,
    // and the preview would take the room the list needs
    preview = (touchUi() || panel.getWidth() < 900) ? Rectangle<int>() : r.removeFromRight (jlimit (300, 620, roundToInt (panel.getWidth() * 0.4f)));
    if (! preview.isEmpty()) r.removeFromRight (12);
    columnHeader = r.removeFromTop (24);
    viewport.setBounds (r);
    list->setSize (viewport.getMaximumVisibleWidth(), (int) rows.size() * List::rowH());
}

void PluginPicker::paint (Graphics& g)
{
    g.setColour (bar);
    g.fillRoundedRectangle (panel.toFloat(), 8.0f);
    g.setColour (border);
    g.drawRoundedRectangle (panel.toFloat(), 8.0f, 1.0f);
    g.setColour (text);
    g.setFont (FontOptions (15.0f, Font::bold));
    if (cards)
        g.drawFittedText (title, titleRow.withTrimmedLeft (6).withTrimmedRight (8), Justification::centredLeft, 1, 0.8f);
    else
        g.drawText (title, panel.reduced (16, 0).withHeight (44), Justification::centredLeft, true);
    if (cards)
    {
        Overlay::drawClose (g, Overlay::closeBox (panel), false);
        return;
    }
    g.setColour (dim);
    g.setFont (FontOptions (11.0f));
    g.drawText ("Clique numa coluna para ordenar   |   Clique numa seção para recolher   |   Estrela = favorito   |   Cima/Baixo + Enter"_t, panel.reduced (16, 0).withHeight (44).withTrimmedRight (44), Justification::centredRight, false);
    Overlay::drawClose (g, Overlay::closeBox (panel), false);

    // sortable column headers over the list
    {
        const auto col = columnsFor (columnHeader.withWidth (viewport.getMaximumVisibleWidth()));
        g.setColour (off);
        g.fillRect (columnHeader.withTop (columnHeader.getBottom() - 1));
        auto head = [&] (Rectangle<int> r, const String& label, SortKey key, Justification just)
        {
            const bool active = sortKey == key;
            g.setColour (active ? text : dim);
            g.setFont (FontOptions (11.0f, active ? Font::bold : Font::plain));
            g.drawText (label, r, just, false);
            if (! active)
                return;
            // arrow after the label: up = ascending
            const float w = GlyphArrangement::getStringWidth (g.getCurrentFont(), label);
            const float x = just == Justification::centredRight ? (float) r.getRight() - w - 12.0f : (float) r.getX() + w + 5.0f;
            const float cy = (float) r.getCentreY();
            Path arrow;
            if (sortDescending) arrow.addTriangle (x, cy - 2.5f, x + 7.0f, cy - 2.5f, x + 3.5f, cy + 2.5f);
            else arrow.addTriangle (x, cy + 2.5f, x + 7.0f, cy + 2.5f, x + 3.5f, cy - 2.5f);
            g.setColour (blue);
            g.fillPath (arrow);
        };
        head (col.name, "NOME", SortKey::name, Justification::centredLeft);
        head (col.type, "TIPO", SortKey::type, Justification::centredLeft);
        head (col.latency.withTrimmedLeft (-12), "LATÊNCIA"_t, SortKey::latency, Justification::centredRight);
        head (col.maker, "FABRICANTE", SortKey::maker, Justification::centredLeft);
    }

    if (preview.isEmpty())
        return;
    g.setColour (dark);
    g.fillRoundedRectangle (preview.toFloat(), 6.0f);
    const int item = previewItem();
    if (item < 0)
        return;
    const auto& d = all.getReference (item);
    auto r = preview.reduced (12);
    auto imgArea = r.removeFromTop (jmin (r.getHeight() - 190, roundToInt (r.getWidth() * 0.8f)));
    if (auto img = thumbs.get (d); img.isValid())
    {
        g.setImageResamplingQuality (Graphics::highResamplingQuality);
        g.drawImage (img, imgArea.toFloat(), RectanglePlacement::centred);
    }
    else
    {
        g.setColour (cardDim);
        g.fillRoundedRectangle (imgArea.toFloat(), 4.0f);
        g.setColour (dim);
        g.setFont (FontOptions (12.0f));
        g.drawFittedText ("Sem imagem ainda\nAbra este plugin uma vez para capturar"_t, imgArea.reduced (12), Justification::centred, 3);
    }
    r.removeFromTop (14);
    g.setColour (text);
    g.setFont (FontOptions (17.0f, Font::bold));
    g.drawFittedText (d.name, r.removeFromTop (44), Justification::topLeft, 2);
    g.setColour (dim);
    g.setFont (FontOptions (13.0f));
    g.drawText (d.manufacturerName, r.removeFromTop (20), Justification::centredLeft, true);
    if (favourites.contains (d))
    {
        g.setColour (amber);
        g.drawText ("Favorito"_t, r.withTrimmedTop (-20).removeFromTop (20), Justification::centredRight, false);
    }
    g.setColour (blue);
    g.drawText (types[item], r.removeFromTop (20), Justification::centredLeft, true);
    g.setColour (dim);
    g.setFont (FontOptions (11.0f));
    g.drawText (d.pluginFormatName + "   " + d.version, r.removeFromTop (18), Justification::centredLeft, true);
    r.removeFromTop (6);
    const double lat = latencies.get (d);
    g.setColour (lat >= 0.05 ? amber : dim);
    g.setFont (FontOptions (13.0f));
    g.drawText (lat >= 0.0 ? "Latência estimada: "_t + LatencyStore::format (lat) : "Latência: desconhecida (carregue o plugin uma vez)"_t,
                r.removeFromTop (20), Justification::centredLeft, true);
}
