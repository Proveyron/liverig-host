#include "ChainBrowser.h"
#include "Touch.h"
#include "Overlay.h"
#include "Palette.h"

using namespace juce;
using namespace Palette;

class ChainBrowser::List : public Component
{
public:
    static constexpr int ROW_H = 48;
    explicit List (ChainBrowser& b) : owner (b) {}

    void paint (Graphics& g) override
    {
        const auto area = g.getClipBounds();
        for (int i = jmax (0, area.getY() / ROW_H); i < (int) owner.shown.size() && i * ROW_H < area.getBottom(); ++i)
        {
            const auto& e = owner.entries[(size_t) owner.shown[(size_t) i]];
            auto r = Rectangle<int> (0, i * ROW_H, getWidth(), ROW_H - 2);
            g.setColour (i == owner.selected ? blue.darker (0.3f) : card);
            g.fillRoundedRectangle (r.toFloat(), 4.0f);
            g.setColour (text);
            g.setFont (FontOptions (ModalMetrics::fontSize, Font::bold));
            g.drawText (e.name, r.reduced (12, 0).withTrimmedRight (90), Justification::centredLeft, true);
            g.setColour (i == owner.selected ? text : dim);
            g.setFont (FontOptions (11.0f));
            g.drawText (String (e.count) + (e.count == 1 ? " plugin" : " plugins"), r.reduced (12, 0),
                        Justification::centredRight, false);
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        const int i = e.y / ROW_H;
        if (i >= 0 && i < (int) owner.shown.size())
            owner.select (i);
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (e.y / ROW_H == owner.selected)
            owner.load();
    }

    ChainBrowser& owner;
};

//==============================================================================
ChainBrowser::ChainBrowser (Engine& e, ThumbStore& t, const String& heading, const String& loadLabel,
                            std::function<void (const File&)> loadCb, std::function<void()> closeCb)
    : engine (e), thumbs (t), title (heading), onLoad (std::move (loadCb)), onClose (std::move (closeCb))
{
    search.setTextToShowWhenEmpty ("Buscar chains ou plugins nelas..."_t, dim);
    search.setColour (TextEditor::backgroundColourId, dark);
    search.setColour (TextEditor::textColourId, text);
    search.setColour (TextEditor::outlineColourId, off);
    search.setColour (TextEditor::focusedOutlineColourId, blue);
    search.setFont (FontOptions (15.0f));
    search.setIndents (10, 7);
    search.onTextChange = [this] { refilter(); };
    search.addKeyListener (this);
    if (! touchUi())   // touch mode: no search box, no keyboard
        addAndMakeVisible (search);
    if (touchUi())
        scroller = std::make_unique<TouchScroller> (viewport);

    list = std::make_unique<List> (*this);
    viewport.setViewedComponent (list.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);

    loadBtn.setButtonText (loadLabel);
    loadBtn.setColour (TextButton::buttonColourId, blue.darker (0.2f));
    loadBtn.setTriggeredOnMouseDown (true);
    deleteBtn.setTriggeredOnMouseDown (true);
    loadBtn.onClick = [this] { load(); };
    deleteBtn.onClick = [this]
    {
        if (selected < 0) return;
        entries[(size_t) shown[(size_t) selected]].file.moveToTrash();
        scan();
    };
    addAndMakeVisible (loadBtn);
    addAndMakeVisible (deleteBtn);

    setWantsKeyboardFocus (true);
    addKeyListener (this);
    scan();
}

ChainBrowser::~ChainBrowser() { search.removeKeyListener (this); }

void ChainBrowser::scan()
{
    entries.clear();
    auto files = engine.chainFolder().findChildFiles (File::findFiles, false, "*.lrchain");
    for (auto& f : files)
    {
        auto xml = parseXML (f);
        if (xml == nullptr)
            continue;
        Entry e;
        e.file = f;
        e.name = xml->getStringAttribute ("name", f.getFileNameWithoutExtension());
        for (auto* se : xml->getChildWithTagNameIterator ("SLOT"))
        {
            const int s = se->getIntAttribute ("index", -1);
            auto* pe = se->getChildByName ("PLUGIN");
            if (pe == nullptr || s < 0 || s > 4096)
                continue;
            if (s >= (int) e.slots.size())
            {
                e.slots.resize ((size_t) s + 1);
                e.used.resize ((size_t) s + 1, false);
            }
            if (e.slots[(size_t) s].loadFromXml (*pe))
            {
                e.used[(size_t) s] = true;
                ++e.count;
            }
        }
        entries.push_back (std::move (e));
    }
    std::sort (entries.begin(), entries.end(), [] (const Entry& a, const Entry& b) { return a.name.compareNatural (b.name) < 0; });
    refilter();
}

void ChainBrowser::refilter()
{
    StringArray words;
    words.addTokens (search.getText().toLowerCase(), " ", {});
    words.removeEmptyStrings();
    shown.clear();
    for (size_t i = 0; i < entries.size(); ++i)
    {
        String hay = entries[i].name;
        for (size_t s = 0; s < entries[i].slots.size(); ++s)
            if (entries[i].used[s])
                hay << " " << entries[i].slots[s].name << " " << entries[i].slots[s].manufacturerName;
        hay = hay.toLowerCase();
        bool match = true;
        for (auto& w : words)
            match = match && hay.contains (w);
        if (match)
            shown.push_back ((int) i);
    }
    list->setSize (jmax (100, viewport.getMaximumVisibleWidth()), (int) shown.size() * List::ROW_H);
    select (shown.empty() ? -1 : 0);
}

void ChainBrowser::select (int index)
{
    selected = index;
    loadBtn.setEnabled (selected >= 0);
    deleteBtn.setEnabled (selected >= 0);
    if (selected >= 0)
    {
        const int y = selected * List::ROW_H;
        const auto view = viewport.getViewArea();
        if (y < view.getY()) viewport.setViewPosition (0, y);
        else if (y + List::ROW_H > view.getBottom()) viewport.setViewPosition (0, y + List::ROW_H - view.getHeight());
    }
    list->repaint();
    repaint (preview);
}

void ChainBrowser::load()
{
    if (selected < 0)
        return;
    const auto f = entries[(size_t) shown[(size_t) selected]].file;
    auto cb = onLoad;
    close();
    if (cb) cb (f);
}

void ChainBrowser::close()
{
    if (onClose) onClose();   // the owner deletes us asynchronously
}

bool ChainBrowser::keyPressed (const KeyPress& k, Component*)
{
    if (k == KeyPress::escapeKey) { close(); return true; }
    if (k == KeyPress::downKey) { if (selected + 1 < (int) shown.size()) select (selected + 1); return true; }
    if (k == KeyPress::upKey) { if (selected > 0) select (selected - 1); return true; }
    if (k == KeyPress::returnKey) { load(); return true; }
    return false;
}

void ChainBrowser::mouseDown (const MouseEvent& e)
{
    if (! panel.contains (e.getPosition()) || Overlay::closeBox (panel).contains (e.getPosition()))
        close();
}

void ChainBrowser::resized()
{
    panel = touchUi() ? getLocalBounds().reduced (8)   // touch mode: the whole screen, a small margin
                      : getLocalBounds().withSizeKeepingCentre (jmin (860, getWidth() - 40), jmin (680, getHeight() - 40));
    auto r = panel.reduced (14);
    r.removeFromTop (30);
    if (search.isVisible())
    {
        search.setBounds (r.removeFromTop (ModalMetrics::buttonHeight));
        r.removeFromTop (10);
    }
    auto buttons = r.removeFromBottom (ModalMetrics::buttonHeight);
    r.removeFromBottom (10);
    preview = r.removeFromRight (380);
    r.removeFromRight (12);
    viewport.setBounds (r);
    list->setSize (viewport.getMaximumVisibleWidth(), (int) shown.size() * List::ROW_H);
    loadBtn.setBounds (buttons.removeFromRight (fittedButtonWidth (loadBtn, buttons.getHeight())));
    buttons.removeFromRight (8);
    deleteBtn.setBounds (buttons.removeFromRight (fittedButtonWidth (deleteBtn, buttons.getHeight())));
}

void ChainBrowser::paint (Graphics& g)
{
    g.setColour (bar);
    g.fillRoundedRectangle (panel.toFloat(), 8.0f);
    g.setColour (border);
    g.drawRoundedRectangle (panel.toFloat(), 8.0f, 1.0f);
    g.setColour (text);
    g.setFont (FontOptions (15.0f, Font::bold));
    g.drawText (title, panel.reduced (16, 0).withHeight (44), Justification::centredLeft, true);
    g.setColour (dim);
    g.setFont (FontOptions (11.0f));
    g.drawText ("Cima/Baixo + Enter"_t, panel.reduced (16, 0).withHeight (44).withTrimmedRight (44), Justification::centredRight, false);
    Overlay::drawClose (g, Overlay::closeBox (panel), false);

    if (entries.empty())
    {
        g.setColour (dim);
        g.setFont (FontOptions (13.0f));
        g.drawFittedText ("Nenhuma chain ainda.\nClique com o botão direito num canal e escolha \"Salvar chain...\""_t,
                          viewport.getBounds().reduced (10), Justification::centredTop, 3);
    }

    g.setColour (dark);
    g.fillRoundedRectangle (preview.toFloat(), 6.0f);
    if (selected < 0)
        return;

    // the chain's slots (at least as many as a track shows), drawn like the rack's plugin cards
    const auto& e = entries[(size_t) shown[(size_t) selected]];
    auto r = preview.reduced (10);
    g.setColour (text);
    g.setFont (FontOptions (16.0f, Font::bold));
    g.drawText (e.name, r.removeFromTop (26), Justification::centredLeft, true);
    r.removeFromTop (4);
    const int numShown = jmax (kMinSlots, (int) e.slots.size());
    const int h = (r.getHeight() - (numShown - 1) * 4) / numShown;
    for (int s = 0; s < numShown; ++s)
    {
        auto cardR = r.removeFromTop (h).toFloat();
        r.removeFromTop (4);
        auto numR = cardR.removeFromLeft (24.0f);
        g.setColour (dim);
        g.setFont (FontOptions (11.0f, Font::bold));
        g.drawText (String (s + 1), numR, Justification::centred, false);
        if (s >= (int) e.used.size() || ! e.used[(size_t) s])
        {
            g.setColour (cardDim.withAlpha (0.5f));
            g.fillRoundedRectangle (cardR, 3.0f);
            continue;
        }
        {
            Graphics::ScopedSaveState state (g);
            Path outline;
            outline.addRoundedRectangle (cardR, 3.0f);
            g.reduceClipRegion (outline);
            if (auto img = thumbs.get (e.slots[(size_t) s]); img.isValid())
            {
                g.drawImage (img, cardR, RectanglePlacement::fillDestination);   // cover
                g.fillAll (Colours::black.withAlpha (0.7f));
            }
            else
                g.fillAll (card);
        }
        g.setColour (Colours::white);
        g.setFont (FontOptions (12.0f, Font::bold));
        g.drawText (e.slots[s].name, cardR.reduced (8.0f, 0.0f), Justification::centred, true);
        g.setColour (dim);
        g.setFont (FontOptions (10.0f));
        g.drawText (e.slots[s].manufacturerName, cardR.reduced (8.0f, 0.0f), Justification::centredRight, true);
    }
}
