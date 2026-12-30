#include "Overlay.h"
#include "Touch.h"
#include <atomic>
#include "Palette.h"

using namespace juce;
using namespace Palette;

static Component::SafePointer<Component> overlayHost;
static std::atomic<bool> overlaySilent { false };
static std::atomic<bool> overlayChatOnTop { true };
void Overlay::setSilent (bool on) { overlaySilent.store (on); }
void Overlay::setAllowAboveChat (bool on) { overlayChatOnTop.store (! on); }

void Overlay::setHost (Component* host) { overlayHost = host; }

// every button in a dialog answers on the press, like the rack, mixer and top bar: a release-triggered
// button makes a live click feel late
static void makeButtonsInstant (Component& c)
{
    if (auto* b = dynamic_cast<Button*> (&c))
        b->setTriggeredOnMouseDown (true);
    for (auto* child : c.getChildren())
        if (child != nullptr)
            makeButtonsInstant (*child);
}

Overlay::Overlay (const String& t, std::unique_ptr<Component> c, int w, int h)
    : title (t), content (std::move (c)), panelW (w), panelH (h)
{
    if (content != nullptr)
    {
        addAndMakeVisible (*content);
        makeButtonsInstant (*content);
    }
    setWantsKeyboardFocus (true);
    addKeyListener (this);
}

Component* Overlay::host() { return overlayHost; }

static BorderSize<int> safeInsets;
void Overlay::setSafeInsets (BorderSize<int> insets) { safeInsets = insets; }
Rectangle<int> Overlay::hostArea() { return overlayHost != nullptr ? safeInsets.subtractedFrom (overlayHost->getLocalBounds()) : Rectangle<int>(); }

Overlay* Overlay::open (Overlay* o)
{
    if (overlayHost == nullptr || overlaySilent.load())
    {
        delete o;   // AI work never opens a window
        return nullptr;
    }
    // laid out before it appears: a plugin's native window inside would otherwise show at the top-left for a moment
    // a dialog is single-instance: calling it again replaces the one already open
    for (auto* child : overlayHost->getChildren())
        if (auto* other = dynamic_cast<Overlay*> (child); other != nullptr && other != o && other->isVisible()
            && other->titleText() == o->titleText())
            other->close();
    o->setBounds (hostArea());
    overlayHost->addAndMakeVisible (o);
    o->toFront (true);
    // the AI chat stays on top: inserts, editors and menus it opens (or any other dialog) appear behind
    // it instead of covering the conversation
    for (auto* child : overlayHost->getChildren())
        if (overlayChatOnTop.load())
            if (auto* other = dynamic_cast<Overlay*> (child); other != nullptr && other != o && other->isVisible()
                && other->titleText().startsWith ("Chat LiveRig"))
                other->toFront (false);
    return o;
}

Overlay* Overlay::panel (const String& title, std::unique_ptr<Component> content, int width, int height)
{
    return open (new Overlay (title, std::move (content), width, height));
}

// wrapped text, sized to its content
class OverlayText : public Component, public FitsContent
{
public:
    explicit OverlayText (const String& t) : body (t) {}
    int heightForWidth (int width) override { return heightFor (width); }
    int heightFor (int width) const
    {
        AttributedString s;
        s.append (body, FontOptions (ModalMetrics::fontSize), Palette::text);
        TextLayout layout;
        layout.createLayout (s, (float) width);
        return (int) std::ceil (layout.getHeight()) + 4;
    }
    void paint (Graphics& g) override
    {
        AttributedString s;
        s.append (body, FontOptions (ModalMetrics::fontSize), Palette::text);
        TextLayout layout;
        layout.createLayout (s, (float) getWidth());
        layout.draw (g, getLocalBounds().toFloat());
    }
    String body;
};

void Overlay::message (const String& title, const String& message, const String& actionLabel, std::function<void()> action)
{
    auto body = std::make_unique<OverlayText> (message);
    const int h = jmin (420, body->heightFor (440));
    if (auto* o = panel (title, std::move (body), 480, h + 124))
    {
        o->compact = true;   // a message keeps its size on a phone
        if (actionLabel.isNotEmpty() && action != nullptr)
            o->addButton (actionLabel, false, std::move (action));
        o->addButton ("OK", true, {});
        o->resized();
    }
}

void Overlay::confirm (const String& title, const String& message, const StringArray& labels, std::function<void (int)> done)
{
    auto body = std::make_unique<OverlayText> (message);
    const int h = jmin (420, body->heightFor (440));
    auto* o = panel (title, std::move (body), 480, h + 124);
    if (o == nullptr)
        return;
    o->compact = true;   // a question keeps its size on a phone
    o->resized();
    for (int i = 0; i < labels.size(); ++i)
        o->addButton (labels[i], i == 0, [done, i] { if (done) done (i); });
    o->onCancel = [done] { if (done) done (-1); };
}

void Overlay::prompt (const String& title, const String& initial, const String& okLabel, std::function<void (String)> done)
{
    auto editor = std::make_unique<CentredTextEditor>();
    auto* ed = editor.get();
    ed->setText (initial, false);
    ed->setColour (TextEditor::backgroundColourId, dark);
    ed->setColour (TextEditor::textColourId, text);
    ed->setColour (TextEditor::outlineColourId, off);
    ed->setColour (TextEditor::focusedOutlineColourId, blue);
    ed->setFont (FontOptions (ModalMetrics::fontSize));
    ed->setIndents (10, 7);
    auto* o = panel (title, std::move (editor), 460, ModalMetrics::buttonHeight + 124);
    if (o == nullptr)
        return;
    auto submit = [ed, done]
    {
        const auto value = ed->getText().trim();
        if (value.isNotEmpty() && done) done (value);
    };
    o->addButton (okLabel, true, submit);
    o->addButton ("Cancelar"_t, false, {});
    SafePointer<Overlay> safe (o);
    ed->onReturnKey = [safe, submit] { if (safe != nullptr) { submit(); safe->close(); } };
    ed->onEscapeKey = [safe] { if (safe != nullptr) safe->cancel(); };
    ed->grabKeyboardFocus();
    ed->selectAll();
}

void Overlay::choose (const String& title, const StringArray& options, const String& current, std::function<void (String)> done)
{
    // a grid of large buttons; the current value is highlighted
    struct Grid : public Component
    {
        OwnedArray<TextButton> buttons;
        // one fixed width for every card, taken from the widest label and capped at six per row
        int cardWidthFor (int width) const
        {
            int widest = 0;
            for (auto* b : buttons)
                widest = jmax (widest, fittedButtonWidth (*b, ModalMetrics::cardHeight));
            return fixedCardWidth (widest, width);
        }
        int heightFor (int width) const
        {
            if (buttons.isEmpty()) return 0;
            const int cw = cardWidthFor (width);
            const int perRow = jmax (1, (width + ModalMetrics::gap) / (cw + ModalMetrics::gap));
            const int rows = (buttons.size() + perRow - 1) / perRow;
            return rows * ModalMetrics::cardHeight + (rows - 1) * ModalMetrics::gap;
        }
        void resized() override
        {
            if (buttons.isEmpty()) return;
            const int cw = cardWidthFor (getWidth());
            const int perRow = jmax (1, (getWidth() + ModalMetrics::gap) / (cw + ModalMetrics::gap));
            for (int i = 0; i < buttons.size(); ++i)
                buttons[i]->setBounds ((i % perRow) * (cw + ModalMetrics::gap), (i / perRow) * (ModalMetrics::cardHeight + ModalMetrics::gap),
                                       cw, ModalMetrics::cardHeight);
        }
    };
    auto grid = std::make_unique<Grid>();
    auto* gp = grid.get();
    for (auto& o : options)
    {
        auto* b = gp->buttons.add (new TextButton (o));
        b->setWantsKeyboardFocus (false);
        if (o == current)
            b->setColour (TextButton::buttonColourId, blue.darker (0.2f));
        gp->addAndMakeVisible (b);
    }
    // too many to fit the screen: the grid scrolls (with the touch glide)
    struct Scroll : public Viewport, public FitsContent
    {
        explicit Scroll (std::unique_ptr<Grid> g) : grid (std::move (g)) { setViewedComponent (grid.get(), false); setScrollBarsShown (true, false); touch = std::make_unique<TouchScroller> (*this); }
        int heightForWidth (int width) override { return grid->heightFor (width); }
        void resized() override { Viewport::resized(); grid->setSize (getMaximumVisibleWidth(), jmax (getHeight(), grid->heightFor (getMaximumVisibleWidth()))); }
        std::unique_ptr<Grid> grid;
        std::unique_ptr<TouchScroller> touch;
        int rowsH = 0;
    };
    auto scroll = std::make_unique<Scroll> (std::move (grid));
    auto* o = panel (title, std::move (scroll), 860, 300);
    if (o == nullptr)
        return;
    SafePointer<Overlay> safe (o);
    for (auto* b : gp->buttons)
        b->onClick = [safe, done, value = b->getButtonText()]
        {
            if (done) done (value);
            if (safe != nullptr) safe->close();
        };
    o->addButton ("Cancelar"_t, false, {});
}

void Overlay::addButton (const String& label, bool isPrimary, std::function<void()> action)
{
    auto* b = buttons.add (new TextButton (label));
    b->setTriggeredOnMouseDown (true);
    if (isPrimary)
    {
        b->setColour (TextButton::buttonColourId, blue.darker (0.2f));
        primary = buttons.size() - 1;
    }
    SafePointer<Overlay> safe (this);
    b->onClick = [safe, action]
    {
        if (action) action();
        if (safe != nullptr) safe->close();
    };
    addAndMakeVisible (b);
    resized();
    if (content == nullptr || ! content->getWantsKeyboardFocus())
        grabKeyboardFocus();
}

void Overlay::close()
{
    if (closing)
        return;
    closing = true;
    setVisible (false);
    MessageManager::callAsync ([safe = SafePointer<Overlay> (this)] { delete safe.getComponent(); });
}

void Overlay::setPanelSize (int width, int height)
{
    panelW = width;
    panelH = height;
    resized();
    repaint();
}

void Overlay::cancel()
{
    if (closing)
        return;
    auto cb = onCancel;
    close();
    if (cb) cb();
}

bool Overlay::keyPressed (const KeyPress& k, Component*)
{
    if (k == KeyPress::escapeKey) { cancel(); return true; }
    if (k == KeyPress::returnKey && primary >= 0) { buttons[primary]->triggerClick(); return true; }
    return false;
}

void Overlay::drawClose (Graphics& g, Rectangle<int> box, bool hover)
{
    const auto r = box.toFloat();
    if (hover)
    {
        g.setColour (Colours::white.withAlpha (0.10f));
        g.fillRoundedRectangle (r, 5.0f);
    }
    const auto x = r.reduced (10.0f);
    Path cross;
    cross.startNewSubPath (x.getTopLeft());
    cross.lineTo (x.getBottomRight());
    cross.startNewSubPath (x.getTopRight());
    cross.lineTo (x.getBottomLeft());
    g.setColour (hover ? Colours::white : Palette::text);
    g.strokePath (cross, PathStrokeType (2.6f, PathStrokeType::curved, PathStrokeType::rounded));
}

void Overlay::mouseDown (const MouseEvent& e)
{
    if (contentOnly) return;
    if (! panelArea.contains (e.getPosition()) || currentCloseBox().contains (e.getPosition()))
        cancel();
}

bool Overlay::hitTest (int x, int y)
{
    return ! panelOnlyHits || panelArea.contains (x, y);
}

void Overlay::mouseMove (const MouseEvent& e)
{
    if (contentOnly) return;
    const bool h = currentCloseBox().contains (e.getPosition());
    if (h != closeHover)
    {
        closeHover = h;
        repaint (currentCloseBox());
    }
}

void Overlay::parentSizeChanged()
{
    if (getParentComponent() != nullptr)
        setBounds (hostArea());
}

void Overlay::resized()
{
    if (fillScreen)
        panelArea = getLocalBounds();
    else
    {
        // touch mode: the whole width (a small margin). The height: what the content says it needs (FitsContent) plus
        // the title and the buttons, up to the screen; content that can't say fills the screen on a phone (lists,
        // the matrix), and a short question or message keeps its own size
        const int margin = touchUi() ? 8 : 20;
        int w = touchUi() ? getWidth() - 2 * margin : jmin (panelW, getWidth() - 2 * margin);
        if (touchUi() && panelW > 0)
            w = jmin (w, panelW + 24);   // compact dialogs fit their content instead of stretching across a tablet
        int h = touchUi() && ! compact ? getHeight() - 2 * margin : jmin (panelH, getHeight() - 2 * margin);
        if (auto* fits = dynamic_cast<FitsContent*> (content.get()))
        {
            const int want = fits->preferredWidth();
            if (want > 0)
                w = jmin (w, want + (touchUi() ? 16 : 32));
            h = jmin (getHeight() - 2 * margin, fits->heightForWidth (w - 32) + (buttons.isEmpty() ? 62 : 124));
        }
        panelArea = getLocalBounds().withSizeKeepingCentre (w, h);
        if (glueTop) panelArea.setY (tabsChrome ? 0 : margin);
        else if (alignTop) panelArea.setY (jmin (panelArea.getY(), margin + 48));
        if (forcedTop >= 0)
            panelArea.setY (jmax (0, forcedTop));
    }
    if (tabsChrome)
    {
        auto r = panelArea.reduced (4);
        r.removeFromTop (24);
        titleArea = panelArea.reduced (8, 0).withHeight (24).withTrimmedRight (28);
        if (content != nullptr) content->setBounds (r);
        return;
    }
    auto r = panelArea.reduced (16);    r.removeFromTop (30);
    if (contentOnly)   // a streamed plugin: the plugin image owns the whole panel, its own floating chrome is inside
    {
        if (content != nullptr) content->setBounds (panelArea);
        titleArea = {};
        return;
    }
    if (! buttons.isEmpty())
    {
        auto row = r.removeFromBottom (ModalMetrics::buttonHeight);
        r.removeFromBottom (14);
        const int n = buttons.size();
        const int avail = jmax (0, row.getWidth() - 8 * (n - 1));
        for (int i = n; --i >= 0;)
        {
            // fit-content: the label plus padding, never a fixed width that dwarfs a short word
            const int want = jmax (72, buttons[i]->getBestWidthForHeight (ModalMetrics::buttonHeight) + 20);
            buttons[i]->setBounds (row.removeFromRight (jmin (want, jmax (72, avail / jmax (1, n)))));
            row.removeFromRight (8);
        }
    }
    auto titleBar = panelArea.reduced (16, 0).withHeight (44).withTrimmedRight (48);
    if (header != nullptr)
    {
        const int hw = jmin (360, jmax (160, titleBar.getWidth() / 2));
        header->setBounds (titleBar.removeFromRight (hw).withSizeKeepingCentre (hw, 30));
        titleArea = titleBar.withTrimmedRight (8);
    }
    else
        titleArea = titleBar;
    if (fillScreen)
    {
        // full screen: a 44 px title bar (title, header, close) and the content edge to edge under it
        auto titleBar = panelArea.withHeight (44).withTrimmedRight (52);
        if (header != nullptr && headerAtRight)   // by the close box, its own width; the title in what's left
        {
            header->setBounds (titleBar.removeFromRight (jmin (header->getWidth(), titleBar.getWidth() / 2)).withSizeKeepingCentre (jmin (header->getWidth(), titleBar.getWidth() / 2), 34));
            titleArea = titleBar.withTrimmedLeft (16).withTrimmedRight (8);
        }
        else if (header != nullptr && titleBar.getWidth() < 600)
        {
            // narrow (a phone): the header at the right, the title in what's left (shortened if it must be)
            const auto h = titleBar.removeFromRight (jmin (210, titleBar.getWidth() / 2));
            header->setBounds (h.withSizeKeepingCentre (h.getWidth(), 30));
            titleArea = titleBar.withTrimmedLeft (16).withTrimmedRight (8);
        }
        else
        {
            const int titleW = jmin (titleBar.getWidth() / 2, (int) GlyphArrangement::getStringWidth (Font (FontOptions (ModalMetrics::fontSize, Font::bold)), title) + 32);
            titleArea = titleBar.withWidth (titleW).withTrimmedLeft (16);
            titleBar.removeFromLeft (titleW + 8);
            if (header != nullptr)
                header->setBounds (titleBar.withSizeKeepingCentre (jmin (titleBar.getWidth(), 360), 30));
        }
        r = panelArea.withTrimmedTop (44).reduced (2, 0).withTrimmedBottom (2);
        if (! buttons.isEmpty())
            r.removeFromBottom (48);
    }
    if (content != nullptr)
        content->setBounds (r);
}

void Overlay::paint (Graphics& g)
{
    if (contentOnly) return;   // the content paints edge to edge (with its own floating chrome)
    // a dark, transparent backdrop behind every dialog: the app stays visible but the modal reads as modal.
    // A plugin panel placed below the insert tabs reuses that tab modal's backdrop; dimming again would
    // cover the tabs above it.
    if (forcedTop < 0)
        g.fillAll (Colours::black.withAlpha (0.5f));
    g.setColour (bar);
    Path chrome;
    chrome.addRoundedRectangle (panelArea.toFloat().getX(), panelArea.toFloat().getY(),
                               panelArea.toFloat().getWidth(), panelArea.toFloat().getHeight(),
                               8.0f, 8.0f, ! tabsChrome, ! tabsChrome, true, true);
    g.fillPath (chrome);
    g.setColour (border);
    Path chromeEdge;
    chromeEdge.addRoundedRectangle (panelArea.toFloat().reduced (0.5f).getX(), panelArea.toFloat().reduced (0.5f).getY(),
                                   panelArea.toFloat().reduced (0.5f).getWidth(), panelArea.toFloat().reduced (0.5f).getHeight(),
                                   8.0f, 8.0f, ! tabsChrome, ! tabsChrome, true, true);
    g.strokePath (chromeEdge, PathStrokeType (1.0f));
    g.setColour (Palette::text);
    g.setFont (FontOptions (tabsChrome ? 12.0f : ModalMetrics::fontSize, Font::bold));
    g.drawFittedText (title, titleArea, Justification::centredLeft, 1, 0.8f);
    if (hint.isNotEmpty())
    {
        g.setColour (dim);
        g.setFont (FontOptions (11.0f));
        g.drawText (hint, panelArea.reduced (16, 0).withHeight (44).withTrimmedRight (40), Justification::centredRight, true);
    }
    drawClose (g, currentCloseBox(), closeHover);
}
