#include "Rack.h"
#include "Automation.h"
#include "Ui24R.h"
#include "ConsoleCatalog.h"
#include "RemoteLink.h"
#if JUCE_WINDOWS
namespace wingui { void* coverShow (void*, void*, int, int, int, int, unsigned); void coverHide (void*);
                   void* pictureShow (void*, int, int, int, int, const uint32_t*); void raiseToTop (void*); }   // RemoteGuiWin.cpp
#endif
#include "Overlay.h"
#include "BuiltinPlugins.h"
#include "Touch.h"
#include <unordered_set>

using namespace juce;
using namespace Palette;

static File sessionsFolder (const Engine&);   // defined further down
static File templatesFolder (const Engine&);

bool grabWindowArea (void* window, int x, int y, int w, int h, std::vector<uint32_t>& pixels, int& width, int& height);   // ScreenGrab.cpp

//==============================================================================
// A plugin editor shown inside an overlay panel over the main window, like every other dialog.
// It follows the editor's own size, and the first time a plugin is opened it grabs a still of
// the editor (once it has drawn something) for the rack cards and the picker preview.
// the Mix slider's look: a slim blue bar filling up to a round white thumb (the LiveRig mix design)
struct MixLook : public LookAndFeel_V4
{
    void drawLinearSlider (Graphics& g, int x, int y, int w, int h, float pos, float, float, Slider::SliderStyle, Slider&) override
    {
        const float cy = (float) y + (float) h * 0.5f, th = 6.0f;
        const auto track = Rectangle<float> ((float) x, cy - th * 0.5f, (float) w, th);
        g.setColour (Colour (0xff27272a));
        g.fillRoundedRectangle (track, th * 0.5f);
        g.setColour (Colour (0xff38bdf8));
        g.fillRoundedRectangle (track.withRight (pos), th * 0.5f);
        const auto thumb = Rectangle<float> (18.0f, 18.0f).withCentre ({ pos, cy });
        g.setColour (Colours::black.withAlpha (0.4f));
        g.fillEllipse (thumb.translated (0.0f, 2.0f).expanded (1.0f));
        g.setColour (Colour (0xfff8fafc));
        g.fillEllipse (thumb);
    }
    int getSliderThumbRadius (Slider&) override { return 9; }
};

static MixLook& mixLook() { static MixLook l; return l; }

// the insert's Mix: a label and a slider; under the plugin on the desktop, in the window's title bar in touch mode
struct MixStrip : public Component
{
    Label label;
    Slider slider;
    MixStrip() { addAndMakeVisible (label); addAndMakeVisible (slider); slider.setLookAndFeel (&mixLook()); }
    ~MixStrip() override { slider.setLookAndFeel (nullptr); }
    void resized() override
    {
        auto r = getLocalBounds();
        label.setBounds (r.removeFromLeft (38));
        slider.setBounds (r);
    }
};

class EditorPanel : public Component, private ComponentListener, private Timer
{
public:
    EditorPanel (AudioProcessorEditor* ed, const PluginDescription& d, ThumbStore& t, bool force, std::function<void()> captured)
        : editor (ed), desc (d), thumbs (t), onCaptured (std::move (captured))
    {
        addAndMakeVisible (*editor);
        editor->addComponentListener (this);
        mix.label.setText ("Mix", dontSendNotification);
        mix.label.setFont (FontOptions (13.0f, Font::bold));
        mix.label.setColour (Label::textColourId, Palette::text);
        mix.slider.setSliderStyle (Slider::LinearHorizontal);
        mix.slider.setTextBoxStyle (Slider::TextBoxRight, false, touchUi() ? 60 : 64, 22);
        mix.slider.setRange (0.0, 100.0, 1.0);
        mix.slider.setTextValueSuffix (" %");
        mix.slider.setDoubleClickReturnValue (true, 100.0);
        mix.slider.setColour (Slider::trackColourId, Palette::blue);
        mix.slider.setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        // the mix strip lives in the overlay's title bar, beside the plugin title
        if (desc.pluginFormatName != LiveRigPluginFormat::formatName && (force || ! thumbs.has (desc)))
            startTimer (1500);
    }

    ~EditorPanel() override { reveal.stopTimer(); removeCover(); destroyEditor(); }

    // a plugin's native window shows white, or the last plugin's picture, before it has drawn, and often resizes itself
    // while it attaches: a dark native window covers it from the start, in the dialog's own place, until the editor has
    // kept its size 150 ms (at least 320 ms after opening, at most 900 ms) -- then the plugin is there, already drawn
    void coverUntilSettled()
    {
        reveal.panel = this;
        reveal.t0 = Time::getMillisecondCounterHiRes();
        updateCover();   // to the plugin's exact place
       #if JUCE_WINDOWS
        wingui::raiseToTop (cover);   // above the plugin's window, created after it
       #endif
        if (auto* peer = getPeer()) peer->performAnyPendingRepaintsNow();
        reveal.startTimer (16);
    }
    void updateCover()
    {
       #if JUCE_WINDOWS
        auto* peer = getPeer();
        if (peer == nullptr || editor == nullptr) return;
        const auto r = (peer->getAreaCoveredBy (*editor).toFloat() * (float) peer->getPlatformScaleFactor()).getSmallestIntegerContainer().expanded (1);
        cover = wingui::coverShow (peer->getNativeHandle(), cover, r.getX(), r.getY(), r.getWidth(), r.getHeight(), (unsigned) (Palette::bar.getARGB() & 0xffffff));
       #endif
    }
    void* picture = nullptr;   // the app as it looked before opening, over everything until the plugin has drawn
    void removeCover()
    {
       #if JUCE_WINDOWS
        wingui::coverHide (std::exchange (picture, nullptr));
        wingui::coverHide (std::exchange (cover, nullptr));
       #endif
    }
    void* cover = nullptr;
    struct Reveal : Timer
    {
        EditorPanel* panel = nullptr;
        Rectangle<int> last;
        int stable = 0;
        double t0 = 0.0;
        void timerCallback() override
        {
            if (panel == nullptr || panel->editor == nullptr) { stopTimer(); return; }
            panel->updateCover();   // it follows the editor while it sizes itself
           #if JUCE_WINDOWS
            wingui::raiseToTop (panel->cover);
           #endif
            const auto b = panel->editor->getBounds();
            stable = b == last ? stable + 1 : 0;
            last = b;
            const double elapsed = Time::getMillisecondCounterHiRes() - t0;
            if ((stable >= 4 && elapsed >= 150.0) || elapsed >= 700.0)   // steady 64 ms; 150 ms at least, 700 at most
            {
                stopTimer();
                panel->logSizes (("revealed after " + String (roundToInt (elapsed)) + " ms").toRawUTF8());
                panel->removeCover();
            }
        }
    } reveal;

    // the editor must go before its plugin does, so this can't wait for the overlay's async delete
    void destroyEditor()
    {
        stopTimer();
        if (editor == nullptr)
            return;
        editor->removeComponentListener (this);
        editor.reset();
    }

    // the most room the editor has (the dialog at its largest on this screen). A plugin's editor is a native window that
    // nothing clips: one that opens or grows past the room (Virtual Mix Rack loading its modules, a plugin's own zoom)
    // would draw outside the dialog, so it is fitted back in: a resizable one is given the size that fits, a fixed one
    // is asked to draw smaller (VST3 content scale)
    std::function<juce::Point<int>()> room;
    void fitEditor()
    {
        if (editor == nullptr || fitting || ! room) return;
        const ScopedValueSetter<bool> guard (fitting, true);
        const auto max = room();
        auto tooBig = [&] { return editor->getWidth() > max.x || editor->getHeight() > max.y; };
        if (! tooBig()) return;
        const double k = jmin ((double) max.x / jmax (1, editor->getWidth()), (double) max.y / jmax (1, editor->getHeight()));
        if (editor->isResizable())
        {
            if (auto* c = editor->getConstrainer(); c != nullptr && c->getFixedAspectRatio() > 0.0)
                editor->setSize (roundToInt (editor->getWidth() * k), roundToInt (editor->getHeight() * k));
            else
                editor->setSize (jmin (editor->getWidth(), max.x), jmin (editor->getHeight(), max.y));
        }
        if (tooBig() && scale * k > 0.25)   // fixed, or it refused the size: smaller drawing
        {
            const double k2 = jmin ((double) max.x / jmax (1, editor->getWidth()), (double) max.y / jmax (1, editor->getHeight()));
            scale *= (float) k2;
            editor->setScaleFactor (scale);
        }
    }

    // the editor's own size; the mix strip sits in the dialog title bar
    juce::Point<int> editorSize() const { return editor != nullptr ? juce::Point<int> (jmax (editor->getWidth(), 360), editor->getHeight()) : juce::Point<int>(); }
    MixStrip& mixStrip() { return mix; }
    std::function<void()> onEditorResized;

    // the insert's dry/wet, part of LiveRig's window around every plugin
    void attachMix (float value, std::function<void (float)> changed)
    {
        mix.slider.setValue (value * 100.0, dontSendNotification);
        mix.slider.onValueChange = [this, changed] { if (changed) changed ((float) mix.slider.getValue() / 100.0f); };
    }

    void paint (Graphics& g) override
    {
        g.fillAll (Palette::dark);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        if (editor != nullptr && touchUi() && editor->isResizable() && ! r.isEmpty() && editor->getBounds() != r)
            editor->setBounds (r);   // touch mode: the plugin fills its window, also after the phone turns
        else if (editor != nullptr)   // centred, at its own size (the overlay is sized to fit it)
            editor->setTopLeftPosition (jmax (0, (r.getWidth() - editor->getWidth()) / 2), jmax (0, (r.getHeight() - editor->getHeight()) / 2));
    }
    static int mixBarH() { return 0; }

private:
    void componentMovedOrResized (Component&, bool, bool wasResized) override
    {
        if (! wasResized) return;
        fitEditor();   // grown past the dialog: back inside
        if (onEditorResized) onEditorResized();
        logSizes ("resized");
    }

public:
    // LIVERIG_EDITOR_LOG=<file>: each editor size, the room and where it sits in its panel (checking plugins that resize)
    void logSizes (const char* what)
    {
        const auto file = SystemStats::getEnvironmentVariable ("LIVERIG_EDITOR_LOG", {});
        if (file.isEmpty() || editor == nullptr) return;
        const auto max = room ? room() : juce::Point<int>();
        MessageManager::callAsync ([safe = SafePointer<EditorPanel> (this), file, what = String (what), max]
        {
            if (safe == nullptr || safe->editor == nullptr) return;
            auto* e = safe->editor.get();
            File (file).appendText (what + ": editor " + String (e->getWidth()) + "x" + String (e->getHeight())
                                    + (e->isResizable() ? " resizable" : " fixed") + ", scale " + String (safe->scale, 3)
                                    + ", room " + String (max.x) + "x" + String (max.y)
                                    + ", panel " + String (safe->getWidth()) + "x" + String (safe->getHeight())
                                    + ", editor at " + e->getBounds().toString()
                                    + (safe->getLocalBounds().contains (e->getBounds()) ? " (inside)" : " (OUTSIDE)") + "\n");
        });
    }
private:

    void timerCallback() override
    {
        if (++tries > 20 || editor == nullptr)
        {
            stopTimer();
            return;
        }
        auto* peer = getPeer();
        if (peer == nullptr)
            return;
        // the editor's area in the main window, in physical pixels
        const auto area = peer->getComponent().getLocalArea (editor.get(), editor->getLocalBounds()).toDouble()
                          * (peer->getPlatformScaleFactor() * peer->getComponent().getDesktopScaleFactor());
        std::vector<uint32_t> px;
        int w = 0, h = 0;
        if (! grabWindowArea (peer->getNativeHandle(), roundToInt (area.getX()), roundToInt (area.getY()),
                              roundToInt (area.getWidth()), roundToInt (area.getHeight()), px, w, h))
            return;   // covered or not on screen yet: try again

        // an editor that hasn't drawn yet is one flat colour
        std::unordered_set<uint32_t> seen;
        for (int y = 0; y < h; y += 7)
            for (int x = 0; x < w; x += 7)
                seen.insert (px[(size_t) (y * w + x)] & 0xffffff);
        if (seen.size() < 40)
            return;

        Image img (Image::RGB, w, h, false);
        {
            Image::BitmapData bd (img, Image::BitmapData::writeOnly);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    const auto p = px[(size_t) (y * w + x)];
                    bd.setPixelColour (x, y, Colour ((uint8) (p >> 16), (uint8) (p >> 8), (uint8) p));
                }
        }
        const int tw = jmin (w, 720);   // sharp on a phone's card
        thumbs.put (desc, img.rescaled (tw, jmax (1, h * tw / w), Graphics::highResamplingQuality));
        stopTimer();
        if (onCaptured) onCaptured();
    }

    std::unique_ptr<AudioProcessorEditor> editor;
    bool fitting = false;
    float scale = 1.0f;   // a fixed-size editor's content scale, when it had to draw smaller to fit
    MixStrip mix;
    PluginDescription desc;
    ThumbStore& thumbs;
    std::function<void()> onCaptured;
    int tries = 0;
};

//==============================================================================
// The supplied channel palette, shown as unlabeled swatches.
class ColourGrid : public Component, public FitsContent
{
public:
    explicit ColourGrid (int current) : selected (current) { setRepaintsOnMouseActivity (false); }
    std::function<void (int)> onChosen;   // colour index, -1 = none

    int swatchH() const   // shrink on a short screen so every row stays reachable
    {
        const int rows = jmax (1, (numChannelPaletteColours + 7) / 8);
        return jlimit (28, H, (getHeight() - (rows - 1) * 8) / rows);
    }
    Rectangle<int> swatch (int slot) const
    {
        const int w = (getWidth() - 7 * 8) / 8, h = swatchH();
        return { (slot % 8) * (w + 8), (slot / 8) * (h + 8), w, h };
    }

    void paint (Graphics& g) override
    {
        for (int slot = 0; slot < numChannelPaletteColours; ++slot)
        {
            const int colour = channelPaletteIndices[slot];
            const auto r = swatch (slot).toFloat();
            const bool on = colour == selected, over = colour == hover;
            g.setColour (channelColours[colour]);
            g.fillRoundedRectangle (r, 5.0f);
            if (over && ! on)
            {
                g.setColour (Colours::white.withAlpha (0.12f));
                g.fillRoundedRectangle (r, 5.0f);
            }
            g.setColour (on ? Colours::white : Colours::black.withAlpha (0.25f));
            g.drawRoundedRectangle (r.reduced (on ? 1.0f : 0.5f), 5.0f, on ? 2.5f : 1.0f);
            g.setColour (Colours::white);
            g.setFont (FontOptions (16.0f, Font::bold));
            g.drawText ("Aa", swatch (slot), Justification::centred, false);
        }
    }

    int at (juce::Point<int> p) const
    {
        for (int slot = 0; slot < numChannelPaletteColours; ++slot)
            if (swatch (slot).contains (p)) return channelPaletteIndices[slot];
        return -2;
    }
    void mouseMove (const MouseEvent& e) override { if (const int h = at (e.getPosition()); h != hover) { hover = h; repaint(); } }
    void mouseExit (const MouseEvent&) override { hover = -2; repaint(); }
    void mouseDown (const MouseEvent& e) override
    {
        if (const int i = at (e.getPosition()); i >= 0 && onChosen)
            onChosen (i);
    }

    static constexpr int H = 52;
    static int height() { return ((numChannelPaletteColours + 7) / 8) * (H + 8) - 8; }
    int heightForWidth (int) override { return height(); }

private:
    int selected, hover = -2;
};

//==============================================================================
static float meterNorm (float peak)
{
    const float db = Decibels::gainToDecibels (peak, -60.0f);
    return jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
}

static void drawButton (Graphics& g, Rectangle<int> r, const String& label, Colour fill, Colour ink)
{
    g.setColour (fill);
    g.fillRoundedRectangle (r.toFloat(), 3.0f);
    g.setColour (ink);
    g.setFont (FontOptions (11.5f, Font::bold));
    g.drawFittedText (label, r.reduced (3, 0), Justification::centred, 1, 0.8f);
}

// sub-rectangles of a channel card
// the PC's square card (SQ x SQ): number and name on top, the gain, IN and OUT side by side, mute under them, the
// meter down the right. The wide card (touch): number on the left, name and gain, then IN, OUT and mute in a row
static bool squareCard (Rectangle<int> c) { return c.getHeight() > 80; }
static Rectangle<int> numRect (Rectangle<int> c)  { return squareCard (c) ? c.withSize (28, 22) : c.withWidth (28); }
static Rectangle<int> nameRect (Rectangle<int> c) { return squareCard (c) ? Rectangle<int> (c.getX() + 32, c.getY() + 2, c.getWidth() - 36, 20)
                                                                          : Rectangle<int> (c.getX() + 34, c.getY() + 4, 98, 18); }
static Rectangle<int> gainRect (Rectangle<int> c) { return squareCard (c) ? Rectangle<int> (c.getX() + 6, c.getY() + 31, 88, 16)
                                                                          : Rectangle<int> (c.getX() + 134, c.getY() + 4, 58, 18); }
static Rectangle<int> inRect (Rectangle<int> c)   { return squareCard (c) ? Rectangle<int> (c.getX() + 6, c.getY() + 51, 43, 28)
                                                                          : Rectangle<int> (c.getX() + 34, c.getY() + 28, 62, 22); }
static Rectangle<int> outRect (Rectangle<int> c)  { return squareCard (c) ? Rectangle<int> (c.getX() + 51, c.getY() + 51, 43, 28)
                                                                          : Rectangle<int> (c.getX() + 99, c.getY() + 28, 64, 22); }
static Rectangle<int> muteRect (Rectangle<int> c) { return squareCard (c) ? Rectangle<int> (c.getX() + 6, c.getY() + 85, 88, 28)
                                                                          : Rectangle<int> (c.getX() + 166, c.getY() + 28, 28, 22); }

static Colour channelColour (const Channel& c, bool active)
{
    if (c.colour >= 0 && c.colour < numChannelColours) return channelColours[c.colour];
    return active ? blue.darker (0.35f) : header;
}

//==============================================================================
RackView::RackView (Engine& e, ThumbStore& t)
    : engine (e), thumbs (t), favourites (e.dataDir.getChildFile ("favorites.txt"))
{
    setOpaque (true);
    engine.beforePluginRemoved = [this] (int ch, int slot) { closeEditor (ch, slot); if (onPluginRemoving) onPluginRemoving (ch, slot); };

    nameEditor.setColour (TextEditor::backgroundColourId, dark);
    nameEditor.setColour (TextEditor::textColourId, text);
    nameEditor.setColour (TextEditor::outlineColourId, blue);
    nameEditor.setColour (TextEditor::focusedOutlineColourId, blue);
    nameEditor.setFont (FontOptions (13.0f, Font::bold));
    nameEditor.setIndents (4, 1);
    nameEditor.onReturnKey = [this] { finishRename (true); };
    nameEditor.onEscapeKey = [this] { finishRename (false); };
    nameEditor.onFocusLost = [this] { if (! nameEditor.hasKeyboardFocus (true)) finishRename (true); };
    nameEditor.onTab = [this]
    {
        const int start = renamingCh >= 0 ? rowOf (renamingCh) : -1;
        finishRename (true);
        if (start >= 0 && start + 1 < engine.visibleChannels)
        {
            const int next = start + 1;
            SafePointer<RackView> self (this);
            MessageManager::callAsync ([self, next]
            {
                if (self != nullptr) self->startRename (next);
            });
        }
    };
    addChildComponent (nameEditor);
    updateSize();
}

RackView::~RackView()
{
    engine.beforePluginRemoved = nullptr;
    closeAllEditors();
}

void RackView::setScale (float s)
{
    s = jlimit (0.4f, 2.5f, s);
    if (std::abs (s - scale) < 0.001f)
        return;
    finishRename (true);
    scale = s;
    updateSize();
}

Point<int> RackView::toDesign (Point<int> p) const
{
    return { roundToInt ((float) p.x / scale), roundToInt ((float) p.y / scale) };
}

void RackView::repaintDesign (Rectangle<int> r)
{
    repaint (r.toFloat().transformedBy (AffineTransform::scale (scale)).getSmallestIntegerContainer().expanded (1));
}

void RackView::changed()
{
    repaint();
    if (onChanged) onChanged();
}

// mute, bypass, colour and the like: the layout doesn't change, so only those tracks (and their
// strips in the mixer) need redrawing
void RackView::channelsChanged (const std::vector<int>& chans)
{
    for (int ch : chans)
        if (const int row = rowOf (ch); row >= 0)
            repaintDesign (chanRect (row).getUnion (stripRect (row)));
    if (onChannelsChanged) onChannelsChanged (chans);
}

void RackView::fitChannelState()
{
    const auto n = (size_t) engine.numChannels();
    if (meterL.size() >= n)
        return;
    meterL.resize (n, 0.0f);
    meterR.resize (n, 0.0f);
    scrollX.resize (n, 0.0f);
    selection.resize (n, 0);
}

void RackView::scrollStrip (int ch, float delta)
{
    fitChannelState();
    auto& x = scrollX[(size_t) ch];
    const float next = jlimit (0.0f, maxStripScroll (ch), x + delta);
    if (std::abs (next - x) < 0.01f)
        return;
    x = next;
    if (const int row = rowOf (ch); row >= 0)
        repaintDesign (stripRect (row));
}

void RackView::selectClick (int ch, ModifierKeys mods)
{
    fitChannelState();
    const int row = rowOf (ch);
    if (row < 0)
        return;
    const auto before = selection;
    mixerAnchorRow = -1;
    if (mods.isShiftDown() && anchorRow >= 0)
    {
        // a range from the last clicked track, added to what's selected
        for (int r = jmin (row, anchorRow); r <= jmax (row, anchorRow) && r < engine.visibleChannels; ++r)
            selection[(size_t) engine.order[(size_t) r]] = true;
    }
    else if (mods.isCommandDown())
    {
        selection[(size_t) ch] = ! selection[(size_t) ch];
        anchorRow = row;
    }
    else
    {
        // plain click: just this track (Esc clears the selection)
        std::fill (selection.begin(), selection.end(), (char) 0);
        selection[(size_t) ch] = true;
        anchorRow = row;
    }
    // only redraw the strips whose selection changed (a full rack repaint on every click is slow)
    std::vector<int> changed;
    for (int c = 0; c < (int) selection.size(); ++c)
        if (before[(size_t) c] != selection[(size_t) c])
        {
            changed.push_back (c);
            if (const int r = rowOf (c); r >= 0)
                repaintDesign (chanRect (r).getUnion (stripRect (r)));
        }
    if (onSelectionChanged) onSelectionChanged (changed);
}

void RackView::selectMixerChannel (int ch, ModifierKeys mods)
{
    fitChannelState();
    if (ch < 0 || ch >= (int) selection.size()) return;
    const auto before = selection;
    int row = -1;
    if (auto* host = findParentComponentOfClass<MainComponent>())
        row = host->mixer.rowForChannel (ch);
    if (row < 0) row = rowOf (ch);
    if (mods.isShiftDown())
    {
        const int anchor = mixerAnchorRow >= 0 ? mixerAnchorRow : row;
        if (auto* host = findParentComponentOfClass<MainComponent>(); host != nullptr && anchor >= 0 && row >= 0)
        {
            const int first = jmin (anchor, row), last = jmax (anchor, row);
            for (int r = first; r <= last && r < host->mixer.rowCount(); ++r)
                if (const int target = host->mixer.channelAt (r); target >= 0 && target < (int) selection.size())
                    selection[(size_t) target] = true;
        }
        else
            selection[(size_t) ch] = true;
    }
    else if (mods.isCommandDown())
        selection[(size_t) ch] = ! selection[(size_t) ch];
    else
    {
        std::fill (selection.begin(), selection.end(), (char) 0);
        selection[(size_t) ch] = true;
    }
    mixerAnchorRow = row;
    anchorRow = -1;
    std::vector<int> changed;
    for (int c = 0; c < (int) selection.size(); ++c)
        if (before[(size_t) c] != selection[(size_t) c])
        {
            changed.push_back (c);
            if (const int row = rowOf (c); row >= 0)
                repaintDesign (chanRect (row).getUnion (stripRect (row)));
        }
    if (onSelectionChanged) onSelectionChanged (changed);
}

void RackView::clearSelection()
{
    std::vector<int> changed;
    for (int c = 0; c < (int) selection.size(); ++c)
    {
        if (! isSelected (c))
            continue;
        changed.push_back (c);
        if (const int row = rowOf (c); row >= 0)
            repaintDesign (chanRect (row).getUnion (stripRect (row)));
    }
    std::fill (selection.begin(), selection.end(), (char) 0);
    anchorRow = -1;
    mixerAnchorRow = -1;
    if (onSelectionChanged) onSelectionChanged (changed);
}

void RackView::selectAll()
{
    fitChannelState();
    mixerAnchorRow = -1;
    const auto before = selection;
    std::fill (selection.begin(), selection.end(), (char) 0);
    std::vector<int> changed;
    for (int r = 0; r < engine.visibleChannels; ++r)
    {
        const int c = engine.order[(size_t) r];
        selection[(size_t) c] = 1;
        if (! before[(size_t) c]) changed.push_back (c);
    }
    for (int c = 0; c < (int) selection.size(); ++c)
        if (before[(size_t) c] && ! selection[(size_t) c])
            changed.push_back (c);
    anchorRow = engine.visibleChannels > 0 ? 0 : -1;
    repaint();
    if (onSelectionChanged) onSelectionChanged (changed);
}

void RackView::duplicateSelectedTracks()
{
    std::vector<int> sources;
    for (int r = 0; r < engine.visibleChannels; ++r)
        if (isSelected (engine.order[(size_t) r]))
            sources.push_back (engine.order[(size_t) r]);
    if (sources.empty())
        return;
    std::vector<int> freshChannels;
    for (int src : sources)
    {
        const int fresh = engine.addTrack();
        if (fresh < 0) break;
        auto& s = engine.channel (src);
        auto& d = engine.channel (fresh);
        d.name = s.name + " (cópia)"_t;
        d.colour = s.colour;
        d.stereo.store (s.stereo.load());
        d.dualOut = s.dualOut;
        d.chain = s.chain;
        d.gain = s.gain.load();
        d.mute = s.mute.load();
        d.pan = s.pan.load();
        engine.setIO (fresh, s.inL.load(), s.inR.load(), s.outL.load(), s.outR.load());
        for (int b = 0; b < engine.numBuses(); ++b)
        {
            d.sends[(size_t) b].store (s.sends[(size_t) b].load(), std::memory_order_relaxed);
            d.sendPre[(size_t) b].store (s.sendPre[(size_t) b].load(), std::memory_order_relaxed);
        }
        for (int slot = 0; slot < s.slots.size(); ++slot)
        {
            if (s.slots[slot].plugin != nullptr)
                engine.copyPlugin (src, slot, fresh, slot);
            else if (s.slots[slot].offline != nullptr)
                engine.addOfflineSlot (fresh, slot, s.slots[slot].desc);
        }
        engine.tidySlots (fresh);
        freshChannels.push_back (fresh);
    }
    updateSize();
    fitChannelState();
    std::fill (selection.begin(), selection.end(), (char) 0);
    for (int ch : freshChannels) selection[(size_t) ch] = 1;
    anchorRow = engine.visibleChannels - (int) freshChannels.size();
    changed();
    repaint();
    if (onSelectionChanged) onSelectionChanged (freshChannels);
}

int RackView::selectedCount() const
{
    int n = 0;
    for (int c = 0; c < (int) selection.size(); ++c)
        n += isSelected (c) ? 1 : 0;
    return n;
}

std::vector<int> RackView::targetsFor (int ch) const
{
    if (! isSelected (ch))
        return { ch };
    std::vector<int> out;
    for (int c = 0; c < (int) selection.size(); ++c)
        if (isSelected (c))
            out.push_back (c);
    return out;
}

void RackView::updateSize()
{
    fitChannelState();
    // everything is laid out in design units and drawn scaled to fit the viewport's width
    setSize (roundToInt ((float) contentWidth() * scale), roundToInt ((float) (PAD + (engine.visibleChannels + 1) * rowH() + PAD) * scale));   // + the add-track row
    repaint();
}

int RackView::rowOf (int ch) const
{
    for (int r = 0; r < engine.numChannels(); ++r)
        if (engine.order[(size_t) r] == ch) return r;
    return -1;
}

String RackView::ioLabel (const Channel& c, bool input) const
{
    const int l = input ? c.inL.load() : c.outL.load();
    const int r = input ? c.inR.load() : c.outR.load();
    String s = input ? "IN " : "OUT ";
    auto n = [] (int v) { return v < 0 ? String ("-") : String (v + 1); };
    if (! (c.stereo || (! input && c.dualOut))) return s + n (l);
    if (l < 0 && r < 0) return s + "-";
    return n (l) + "/" + n (r);   // a pair: the button's place already says IN or OUT, and "IN 11/12" doesn't fit
}

void RackView::paint (Graphics& g)
{
    fitChannelState();
    g.fillAll (bg);
    g.addTransform (AffineTransform::scale (scale));
    const auto area = g.getClipBounds();
    const int first = jmax (0, (area.getY() - PAD) / rowH());
    const int last = jmin (engine.visibleChannels, (area.getBottom() - PAD) / rowH());

    for (int row = first; row <= last; ++row)
    {
        if (row == engine.visibleChannels)
        {
            // the "+" row: always right below the last track
            const auto r = chanRect (row).toFloat();
            g.setColour (cardDim.withAlpha (0.55f));
            g.fillRoundedRectangle (r, 4.0f);
            Path outline;
            outline.addRoundedRectangle (r.reduced (0.5f), 4.0f);
            const float dash[] = { 5.0f, 4.0f };
            PathStrokeType (1.0f).createDashedStroke (outline, outline, dash, 2);
            g.setColour (blue.withAlpha (0.7f));
            g.fillPath (outline);
            g.setColour (blue);
            g.setFont (FontOptions (30.0f));
            g.drawText ("+", r, Justification::centred, false);   // just the +, centred
            continue;
        }
        if (isSelected (engine.order[row]))
        {
            g.setColour (sel.withAlpha (0.08f));
            g.fillRect (0, PAD + row * rowH() - 4, getWidth(), rowH());
        }
        else if (row % 2 == 1)
        {
            g.setColour (bar.withAlpha (0.45f));
            g.fillRect (0, PAD + row * rowH() - 4, getWidth(), rowH());
        }
        if (chanRect (row).intersects (area))
            paintChannel (g, row);
        if (const auto strip = stripRect (row); strip.intersects (area))
        {
            // the insert strip scrolls on its own: clip to it, and fade the edges where inserts are hidden
            const int ch = engine.order[(size_t) row];
            scrollX[(size_t) ch] = jmin (scrollX[(size_t) ch], maxStripScroll (ch));
            Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (strip.expanded (0, 2));
            for (int s = 0; s < engine.channel (ch).slots.size(); ++s)
                if (const auto r = slotRect (row, s); r.intersects (strip) && r.intersects (area))
                    paintSlot (g, row, s);
            auto fade = [&] (bool left)
            {
                const auto edge = left ? strip.withWidth (28) : strip.withLeft (strip.getRight() - 28);
                g.drawImage (stripFade (edge.getHeight(), left), edge.toFloat());
            };
            if (stripScroll (ch) > 0.5f) fade (true);
            if (stripScroll (ch) < maxStripScroll (ch) - 0.5f) fade (false);
        }
    }

    if (! marquee.isEmpty())
    {
        g.setColour (blue.withAlpha (0.18f));
        g.fillRect (marquee);
        g.setColour (blue.withAlpha (0.85f));
        g.drawRect (marquee, 1.0f);
    }
    if (touchUi() && longPressed && gesture == Gesture::pending && pressed.ch >= 0)
    {
        // a long press: the card or track lights up (lift the finger for its menu, or move to reorder)
        const auto r = pressed.part == Part::slotBody ? slotRect (pressed.row, pressed.slot) : chanRect (pressed.row);
        g.setColour (sel);
        g.drawRoundedRectangle (r.toFloat().expanded (2.0f), 5.0f, 2.5f);
    }
    if (draggingSlot && pressed.ch >= 0)
    {
        auto ghost = slotRect (pressed.row, pressed.slot).withCentre (dragPos);
        g.setColour (sel.withAlpha (0.25f));
        g.fillRoundedRectangle (ghost.toFloat(), 4.0f);
        g.setColour (sel);
        g.drawRoundedRectangle (ghost.toFloat(), 4.0f, 1.5f);
        g.setFont (FontOptions (12.0f, Font::bold));
        g.drawText (engine.channel (pressed.ch).slots[pressed.slot].name, ghost.reduced (8, 0), Justification::centred, true);
        // a vertical line marking where the plugin will land
        const auto h = hitTest (dragPos);
        if (h.slot >= 0)
        {
            const auto target = slotRect (h.row, h.slot);
            g.setColour (sel);
            g.fillRect (target.getX() - 1, target.getY(), 3, target.getHeight());
        }
    }
    if (draggingRow && pressed.row >= 0)
    {
        const int target = jlimit (0, engine.visibleChannels, (dragPos.y - PAD + rowH() / 2) / rowH());
        g.setColour (sel);
        g.fillRect (0, PAD + target * rowH() - 5, getWidth(), 3);
        auto ghost = chanRect (pressed.row).withCentre ({ chanRect (pressed.row).getCentreX(), dragPos.y });
        g.setColour (sel.withAlpha (0.25f));
        g.fillRoundedRectangle (ghost.toFloat(), 4.0f);
        g.setColour (sel);
        g.drawRoundedRectangle (ghost.toFloat(), 4.0f, 1.5f);
        g.setFont (FontOptions (13.0f, Font::bold));
        g.drawText (engine.channel (pressed.ch).name, ghost.reduced (10, 0), Justification::centred, true);
    }
}

void RackView::paintChannel (Graphics& g, int row)
{
    auto& c = engine.channel (engine.order[row]);
    const auto r = chanRect (row);
    const auto tag = channelColour (c, c.active);
    g.setColour ((c.active ? card : cardDim).interpolatedWith (tag, c.colour >= 0 ? 0.10f : 0.0f));
    g.fillRoundedRectangle (r.toFloat(), 4.0f);
    if (isSelected (engine.order[row]))
    {
        g.setColour (sel.withAlpha (0.10f));
        g.fillRoundedRectangle (r.toFloat(), 4.0f);
    }

    auto num = numRect (r).toFloat();
    g.setColour (tag);
    if (squareCard (r))   // the number and the name on one band in the track's colour
    {
        Path band;
        band.addRoundedRectangle (r.toFloat().getX(), r.toFloat().getY(), r.toFloat().getWidth(), num.getHeight(), 4.0f, 4.0f, true, true, false, false);
        g.fillPath (band);
        g.setColour (Colours::black.withAlpha (0.18f));   // the number's own square a shade darker
        g.fillRect (num.withTrimmedTop (0.0f).withWidth (num.getWidth()));
        g.setColour (tag);
    }
    else
    {
        g.fillRoundedRectangle (num, 4.0f);
        g.fillRect (num.withTrimmedLeft (20));
    }
    g.setColour (Colours::white);
    g.setFont (FontOptions (13.0f, Font::bold));
    g.drawText (String (row + 1), num.toNearestInt(), Justification::centred, false);

    if (engine.order[row] != renamingCh)
    {
        g.setColour (squareCard (r) ? Colours::white : text);
        g.drawText (c.name, nameRect (r), Justification::centredLeft, true);
    }

    const float gain = c.gain;
    g.setColour (gain == 1.0f ? dim : amber);
    g.setFont (FontOptions (11.0f));
    const String gainText = gain <= 0.0f ? "-inf" : String (Decibels::gainToDecibels (gain), 1) + " dB";
    g.drawText (gainText, gainRect (r), squareCard (r) ? Justification::centredLeft : Justification::centredRight, false);

    const bool inSet = c.inL >= 0 || c.inR >= 0, outSet = c.outL >= 0 || c.outR >= 0;
    drawButton (g, inRect (r), ioLabel (c, true), inSet ? header : dark, inSet ? text : dim);
    drawButton (g, outRect (r), ioLabel (c, false), outSet ? header : dark, outSet ? text : dim);
    const bool groupMuted = c.muteGroupActive.load (std::memory_order_relaxed);
    const bool groupFlash = groupMuted && (Time::getMillisecondCounter() / 350) % 2 == 0;
    drawButton (g, muteRect (r), squareCard (r) ? "MUTE" : "M",
                c.mute ? mute : groupFlash ? Palette::amber : off,
                c.mute || groupFlash ? Colours::white : dim);

    paintMeters (g, row);
    if (isSelected (engine.order[row]))
    {
        g.setColour (sel);
        g.drawRoundedRectangle (r.toFloat().reduced (0.75f), 4.0f, 1.5f);
    }
}

void RackView::paintMeters (Graphics& g, int row)
{
    const int ch = engine.order[row];
    const auto m = meterRect (row);
    // input level: one wide meter on a mono track, L and R on an ST track
    const bool st = engine.channel (ch).stereo;
    const int w = st ? (m.getWidth() - 3) / 2 : m.getWidth();
    auto bar1 = m.withWidth (w);
    auto bar2 = m.withTrimmedLeft (w + 3);
    g.setColour (meterBg);
    g.fillRect (bar1);
    if (st) g.fillRect (bar2);

    auto level = [&] (Rectangle<int> b, float peak, Colour col)
    {
        const int h = roundToInt (meterNorm (peak) * (float) b.getHeight());
        g.setColour (col);
        g.fillRect (b.withTop (b.getBottom() - h));
        if (peak >= 0.999f)
        {
            g.setColour (clip);
            g.fillRect (b.withHeight (3));
        }
    };
    level (bar1, st ? meterL[ch] : jmax (meterL[ch], meterR[ch]), Palette::meterIn);
    if (st) level (bar2, meterR[ch], Palette::meterIn);
}

float RackView::bakeScale() const
{
    return pixelScale > 0.0f ? pixelScale : scale * (float) Component::getApproximateScaleFactorForComponent (this);
}

Image RackView::slotStill (const PluginDescription& d, Rectangle<int> r)
{
    // the size it will occupy on screen, in physical pixels
    const float k = bakeScale();
    const int w = jmax (1, roundToInt ((float) r.getWidth() * k)), h = jmax (1, roundToInt ((float) r.getHeight() * k));
    const auto key = d.createIdentifierString() + "|" + String (w) + "x" + String (h) + "|" + String (thumbs.generation());
    if (auto it = slotStills.find (key); it != slotStills.end())
        return it->second;
    Image out;
    if (const auto img = thumbs.get (d); img.isValid())
    {
        out = Image (Image::ARGB, w, h, true);
        Graphics g (out);
        Path corners;
        corners.addRoundedRectangle (0.0f, 0.0f, (float) w, (float) h, 4.0f * k);
        g.reduceClipRegion (corners);
        drawStill (g, img, Rectangle<float> (0.0f, 0.0f, (float) w, (float) h));
    }
    else if (remoteSlots && onNeedStill && stillAsked.insert (ThumbStore::stillKey (d)).second)
        onNeedStill (d);   // controlling: the still lives on the PC, ask for it once
    if (slotStills.size() > 600)
        slotStills.clear();
    slotStills[key] = out;
    return out;
}

Image RackView::slotCard (const PluginDescription& d, Rectangle<int> r, bool on, int colour)
{
    const float k = bakeScale();
    const int w = jmax (1, roundToInt ((float) r.getWidth() * k)), h = jmax (1, roundToInt ((float) r.getHeight() * k));
    const auto key = "card|" + d.createIdentifierString() + "|" + String (w) + "x" + String (h) + "|" + String (thumbs.generation())
                   + (on ? "|on|" : "|off|") + String (colour);
    if (auto it = slotStills.find (key); it != slotStills.end())
        return it->second;
    Image out (Image::ARGB, w, h, true);
    {
        Graphics g (out);
        const auto rf = Rectangle<float> ((float) w, (float) h);
        const float corner = 4.0f * k, ribbonH = 20.0f * k;
        if (const auto still = slotStill (d, r); still.isValid())
            g.drawImageAt (still, 0, 0);
        else
        {
            g.setColour (on ? card : cardDim);
            g.fillRoundedRectangle (rf, corner);
        }
        if (! on)
        {
            g.setColour (Colours::black.withAlpha (0.55f));
            g.fillRoundedRectangle (rf, corner);
        }
        Path ribbon;   // the ribbon under the power button, the name and the label
        ribbon.addRoundedRectangle (0.0f, 0.0f, rf.getWidth(), ribbonH, corner, corner, true, true, false, false);
        g.setColour (Colours::black.withAlpha (0.78f));
        g.fillPath (ribbon);
        if (colour >= 0 && colour < numChannelColours)
        {
            g.setColour (channelColours[colour]);
            g.fillRect (rf.reduced (3.0f * k, 0.0f).withTop (rf.getBottom() - 2.0f * k));
        }
        g.setColour (on ? Colours::white.withAlpha (0.12f) : border);
        g.drawRoundedRectangle (rf.reduced (0.5f * k), corner, k);
    }
    if (slotStills.size() > 600)
        slotStills.clear();
    slotStills[key] = out;
    return out;
}

Image RackView::stripFade (int height, bool left)
{
    const float k = bakeScale();
    const int w = jmax (1, roundToInt (28.0f * k)), h = jmax (1, roundToInt ((float) height * k));
    const auto key = String (w) + "x" + String (h) + (left ? "L" : "R");
    if (auto it = stripFades.find (key); it != stripFades.end())
        return it->second;
    Image out (Image::ARGB, w, h, true);
    {
        Graphics g (out);
        const float x0 = left ? 0.0f : (float) w, x1 = left ? (float) w : 0.0f;
        g.setGradientFill (ColourGradient (bg, x0, 0.0f, bg.withAlpha (0.0f), x1, 0.0f, false));
        g.fillAll();
        Path arrow;   // a small chevron: there's more this way
        const float cx = left ? x0 + 9.0f * k : x0 - 9.0f * k, cy = (float) h * 0.5f, dir = left ? -1.0f : 1.0f;
        arrow.startNewSubPath (cx - 3.0f * k * dir, cy - 6.0f * k);
        arrow.lineTo (cx + 3.0f * k * dir, cy);
        arrow.lineTo (cx - 3.0f * k * dir, cy + 6.0f * k);
        g.setColour (text.withAlpha (0.8f));
        g.strokePath (arrow, PathStrokeType (2.0f * k));
    }
    if (stripFades.size() > 64) stripFades.clear();
    stripFades[key] = out;
    return out;
}

String RackView::getTooltip()
{
    const auto h = hitTest (toDesign (getMouseXYRelative()));
    if ((h.part != Part::slotBody && h.part != Part::slotLabel) || h.ch < 0) return {};
    auto& sl = engine.channel (h.ch).slots[h.slot];
    if (sl.plugin == nullptr) return sl.name;
    const double ms = sl.plugin->getLatencySamples() * 1000.0 / engine.sampleRate();
    return sl.name + "  -  " + (ms >= 0.05 ? "latência "_t + String (ms, 1) + " ms" : String ("sem latência"_t));
}

void RackView::paintSlot (Graphics& g, int row, int s)
{
    const int ch = engine.order[row];
    auto& c = engine.channel (ch);
    auto& slot = c.slots[s];
    const auto r = slotRect (row, s);
    const auto rf = r.toFloat();

    if (slot.isEmpty())
    {
        // the same dashed square as the add-track slot, so every empty insert reads as "put something here"
        g.setColour (cardDim.withAlpha (0.55f));
        g.fillRoundedRectangle (rf, 4.0f);
        Path outline;
        outline.addRoundedRectangle (rf.reduced (0.5f), 4.0f);
        const float dash[] = { 5.0f, 4.0f };
        PathStrokeType (1.0f).createDashedStroke (outline, outline, dash, 2);
        g.setColour (blue.withAlpha (0.7f));
        g.fillPath (outline);
        g.setColour (blue);
        g.setFont (FontOptions (30.0f));
        g.drawText ("+", r, Justification::centred, false);
        return;
    }

    const bool on = ! slot.bypass;
    constexpr float ribbonH = 20.0f;
    pixelScale = g.getInternalContext().getPhysicalPixelScaleFactor();
    // the card, baked: one image copy per repaint (no see-through layers stacked live over the still)
    g.drawImage (slotCard (slot.desc, r, on, c.colour), rf);
    if (! slotStill (slot.desc, r).isValid())
    {
        g.setColour (dim);
        g.setFont (FontOptions (11.0f));
        g.drawText (slot.vendor, rf.withTrimmedTop (ribbonH), Justification::centred, true);
    }

    // (no power button any more: Ctrl+click the card bypasses it, see mouseDown)

    String label;
    Colour labelColour = amber;
    if (slot.plugin == nullptr) label = remoteSlots ? String() : "OFFLINE";   // kept from the session, but can't be loaded here
    else if (! on) label = {};   // bypassed: the dimmed card says it
    else if (slot.mix.load() < 0.999f) { label = "Mix " + String (roundToInt (slot.mix.load() * 100.0f)) + "%"; labelColour = sel; }
    // the latency: in the tooltip (getTooltip), not on the card
    auto ribbon = r.withHeight ((int) ribbonH).withTrimmedLeft (6).withTrimmedRight (5);   // the whole ribbon: the power button used to take its left
    g.setFont (FontOptions (10.0f, Font::bold));
    if (label.isNotEmpty())
    {
        g.setColour (labelColour);
        g.drawText (label, ribbon.removeFromRight (jmin (54, ribbon.getWidth() / 2)), Justification::centredRight, true);
    }
    g.setColour (on ? Colours::white : dim);
    g.setFont (FontOptions (11.5f, Font::bold));
    g.drawText (slot.name, ribbon, Justification::centredLeft, true);

    // small tags at the bottom: the LiveRig preset and the sidechain source
    auto tag = [&] (const String& tagText, Colour col, bool right)
    {
        g.setFont (FontOptions (10.0f, Font::bold));
        const int w = jmin (r.getWidth() / 2 - 6, (int) GlyphArrangement::getStringWidth (g.getCurrentFont(), tagText) + 10);
        auto box = Rectangle<int> (right ? r.getRight() - 4 - w : r.getX() + 4, r.getBottom() - 18, w, 14);
        g.setColour (Colours::black.withAlpha (0.75f));
        g.fillRoundedRectangle (box.toFloat(), 3.0f);
        g.setColour (col);
        g.drawText (tagText, box.reduced (4, 0), Justification::centred, true);
    };
    if (slot.preset.isNotEmpty())
        tag (slot.preset, sel, false);
    if (slot.sidechain >= 0 && slot.sidechain < engine.numChannels())
        tag ("SC: " + engine.channel (slot.sidechain).name, amber, true);
}

//==============================================================================
void RackView::tickMeters (Rectangle<int> viewArea)
{
    fitChannelState();
    const auto view = viewArea.toFloat().transformedBy (AffineTransform::scale (1.0f / scale)).getSmallestIntegerContainer();
    const int first = jmax (0, (view.getY() - PAD) / rowH());
    const int last = jmin (engine.visibleChannels - 1, (view.getBottom() - PAD) / rowH());
    for (int row = first; row <= last; ++row)
    {
        const int ch = engine.order[row];
        auto& c = engine.channel (ch);
        const float pl = c.peakL.exchange (0.0f), pr = c.peakR.exchange (0.0f);
        const float nl = jmax (pl, meterL[ch] * 0.82f), nr = jmax (pr, meterR[ch] * 0.82f);
        const bool moved = std::abs (meterNorm (nl) - meterNorm (meterL[ch])) > 0.004f
                        || std::abs (meterNorm (nr) - meterNorm (meterR[ch])) > 0.004f;
        meterL[ch] = nl < 0.0005f ? 0.0f : nl;
        meterR[ch] = nr < 0.0005f ? 0.0f : nr;
        if (moved)
            repaintDesign (meterRect (row));
        if (c.muteGroupActive.load (std::memory_order_relaxed))
            repaintDesign (muteRect (chanRect (row)));
    }
}

RackView::Hit RackView::hitTest (Point<int> p) const
{
    Hit h;
    if (p.y < PAD)
        return h;
    const int row = (p.y - PAD) / rowH();
    if (row > engine.visibleChannels || (p.y - PAD) % rowH() > rowContentH())
        return h;
    if (row == engine.visibleChannels)
    {
        if (chanRect (row).contains (p))
        {
            h.part = Part::addRow;
            h.row = row;
        }
        return h;
    }
    h.row = row;
    h.ch = engine.order[row];

    const auto c = chanRect (row);
    if (c.contains (p))
    {
        h.part = inRect (c).contains (p) ? Part::chanIn
               : outRect (c).contains (p) ? Part::chanOut
               : muteRect (c).contains (p) ? Part::chanMute
               : gainRect (c).contains (p) ? Part::chanGain
               : numRect (c).contains (p) ? Part::chanNum
               : Part::chanName;
        return h;
    }
    if (! stripRect (row).contains (p))
        return {};
    for (int s = 0; s < engine.channel (h.ch).slots.size(); ++s)
    {
        const auto r = slotRect (row, s);
        if (! r.contains (p))
            continue;
        h.slot = s;
        if (engine.channel (h.ch).slots[s].isEmpty())
            h.part = Part::slotEmpty;
        else
            h.part = p.y < r.getY() + 20 ? Part::slotLabel    // the name ribbon: click = replace the plugin
                                         : Part::slotBody;
        return h;
    }
    return {};
}

//==============================================================================
// touch mode
void RackView::touchDown (const MouseEvent& e)
{
    stoppedGlide = glide.isTimerRunning();   // a touch stops a glide (and isn't a tap)
    glide.stopTimer();
    pressed = hitTest (toDesign (e.getPosition()));
    draggingSlot = draggingRow = draggingStrip = false;
    gesture = Gesture::pending;
    longPressed = false;
    swipeSamples.clear();
    marquee = {};
    marqueeStart = pressed.part == Part::none ? toDesign (e.getPosition()) : juce::Point<int>();
    if (pressed.part == Part::addRow)
    {
        engine.addTrack();
        updateSize();
        changed();
        pressed = {};
        gesture = Gesture::none;
        return;
    }
    // held still for 450 ms: a long press
    const int token = ++pressToken;
    SafePointer<RackView> safe (this);
    Timer::callAfterDelay (450, [safe, token]
    {
        if (safe == nullptr || safe->pressToken != token || safe->gesture != Gesture::pending) return;
        safe->longPressed = true;
        if (safe->pressed.part == Part::slotBody || safe->pressed.part == Part::chanNum || safe->pressed.part == Part::chanName)
        {
            safe->dragPos = safe->pressed.part == Part::slotBody ? safe->slotRect (safe->pressed.row, safe->pressed.slot).getCentre()
                                                                 : safe->chanRect (safe->pressed.row).getCentre();
            safe->repaint (safe->getLocalBounds());
        }
    });
}

float RackView::swipeVelocity() const
{
    if (swipeSamples.size() < 2) return 0.0f;
    const auto& last = swipeSamples.back();
    for (auto it = swipeSamples.rbegin(); it != swipeSamples.rend(); ++it)
        if (last.ms - it->ms >= 80.0 || it + 1 == swipeSamples.rend())
            return last.ms - it->ms > 1.0 ? (float) ((last.pos - it->pos) / (last.ms - it->ms)) : 0.0f;
    return 0.0f;
}

void RackView::touchDrag (const MouseEvent& e)
{
    // in screen pixels: the rack itself moves under the finger while it scrolls
    const auto moved = e.getScreenPosition() - e.getMouseDownScreenPosition();
    const auto now = Time::getMillisecondCounterHiRes();
    if (gesture == Gesture::pending)
    {
        if (moved.getDistanceFromOrigin() < 10)
            return;
        if (pressed.part == Part::none)   // empty rack: drag a selection box
            gesture = Gesture::marquee;
        else if (longPressed && (pressed.part == Part::slotBody || pressed.part == Part::chanNum))
        {
            gesture = Gesture::reorder;
            draggingSlot = pressed.part == Part::slotBody;
            draggingRow = ! draggingSlot;
        }
        else if (std::abs (moved.x) > std::abs (moved.y) && pressed.ch >= 0 && pressed.row >= 0 && pressed.slot >= 0)
        {
            gesture = Gesture::sideways;
            swipeOrigin = stripScroll (pressed.ch);
        }
        else if (auto* v = scroller())
        {
            gesture = Gesture::vertical;
            swipeOrigin = (float) v->getViewPositionY();
        }
        else
            gesture = Gesture::none;
    }
    switch (gesture)
    {
        case Gesture::vertical:
            if (auto* v = scroller())
            {
                v->setViewPosition (v->getViewPositionX(), roundToInt (swipeOrigin - (float) moved.y));
                swipeSamples.push_back ({ now, (float) e.getScreenY() });
            }
            break;
        case Gesture::sideways:
            scrollStrip (pressed.ch, swipeOrigin - (float) moved.x / scale - stripScroll (pressed.ch));
            swipeSamples.push_back ({ now, (float) e.getScreenX() });
            break;
        case Gesture::reorder:
            dragPos = toDesign (e.getPosition());
            repaint();
            break;
        case Gesture::marquee:
        {
            const auto p = toDesign (e.getPosition());
            marquee = Rectangle<int>::leftTopRightBottom (jmin (marqueeStart.x, p.x), jmin (marqueeStart.y, p.y),
                                                          jmax (marqueeStart.x, p.x), jmax (marqueeStart.y, p.y));
            repaint();
            break;
        }
        default: break;
    }
    if (swipeSamples.size() > 32)
        swipeSamples.erase (swipeSamples.begin(), swipeSamples.begin() + 16);
}

void RackView::touchUp (const MouseEvent& e)
{
    const auto g = gesture;
    gesture = Gesture::none;
    ++pressToken;
    if (g == Gesture::pending)
    {
        const auto h = pressed;
        if (longPressed)   // held without moving: the card's or the track's menu
        {
            draggingSlot = draggingRow = false;
            repaint();
            if (h.part == Part::slotBody || h.part == Part::slotLabel) showSlotMenu (h.ch, h.slot);
            else if (h.slot < 0 && h.ch >= 0) showChannelMenu (h.ch);
        }
        else if (h.part != Part::none && ! stoppedGlide)
            tap (h, e);
        pressed = {};
        return;
    }
    if (g == Gesture::reorder)
    {
        mouseUpDesktop (e);   // the same drop as the desktop's drag
        return;
    }
    if (g == Gesture::marquee)
    {
        fitChannelState();
        const auto before = selection;
        std::fill (selection.begin(), selection.end(), (char) 0);
        for (int r = 0; r < engine.visibleChannels; ++r)
            if (chanRect (r).getUnion (stripRect (r)).intersects (marquee))
                selection[(size_t) engine.order[(size_t) r]] = 1;
        std::vector<int> changed;
        for (int r = 0; r < engine.visibleChannels; ++r)
        {
            const int c = engine.order[(size_t) r];
            if (before[(size_t) c] != selection[(size_t) c])
            {
                changed.push_back (c);
                repaintDesign (chanRect (r).getUnion (stripRect (r)));
            }
        }
        marquee = {};
        anchorRow = -1;
        repaint();
        if (onSelectionChanged) onSelectionChanged (changed);
        pressed = {};
        return;
    }
    // a swipe keeps gliding and slows down
    float v = -swipeVelocity();
    const int ch = pressed.ch;
    pressed = {};
    if (std::abs (v) < 0.05f)
        return;
    SafePointer<RackView> safe (this);
    glide.start ([safe, g, ch, v] (double dt) mutable
    {
        if (safe == nullptr) return false;
        const float delta = v * (float) dt;
        if (g == Gesture::vertical)
        {
            auto* vp = safe->scroller();
            if (vp == nullptr) return false;
            const int before = vp->getViewPositionY();
            vp->setViewPosition (vp->getViewPositionX(), before + roundToInt (delta));
            if (vp->getViewPositionY() == before && std::abs (delta) >= 1.0f) return false;   // hit an end
        }
        else
            safe->scrollStrip (ch, delta / safe->scale);
        v *= (float) std::pow (0.9965, dt);   // friction
        return std::abs (v) > 0.02f;
    });
}

void RackView::tap (const Hit& h, const MouseEvent& e)
{
    auto& c = engine.channel (h.ch);
    switch (h.part)
    {
        case Part::chanName:
        case Part::chanNum:   selectClick (h.ch, e.mods); break;
        case Part::chanIn:    showIOMenu (h.ch, true); break;
        case Part::chanOut:   showIOMenu (h.ch, false); break;
        case Part::chanSt:    toggleStereo (h.ch); break;
        case Part::chanMute:  setMute (h.ch, ! c.mute); break;
        case Part::slotBody:
            openInsertTabs (h.ch, h.slot);
            break;   // the insert tabs, focused on this slot
        case Part::slotLabel: showPicker (h.ch, h.slot); break;   // the name: choose another plugin
        case Part::slotEmpty: showPicker (h.ch, h.slot); break;
        default: break;
    }
}

void RackView::mouseDown (const MouseEvent& e)
{
    if (touchUi())
    {
        touchDown (e);
        return;
    }
    if (nameEditor.isVisible() && ! nameEditor.getBounds().contains (e.getPosition()))
        finishRename (true);   // a click anywhere else commits the name
    if (e.getNumberOfClicks() >= 2)
    {
        doubleClickHandled = true;
        mouseDoubleClick (e);
        pressed = {};
        return;
    }
    pressed = hitTest (toDesign (e.getPosition()));
    draggingSlot = draggingRow = draggingPan = false;
    const auto h = pressed;
    if (h.part == Part::none)
    {
        clearSelection();   // clicking the empty rack background drops the selected channels
        pressed = {};
        return;
    }

    if (h.part == Part::addRow)
    {
        engine.addTrack();
        updateSize();
        changed();
        pressed = {};
        return;
    }

    if (e.mods.isPopupMenu())
    {
        if (h.slot < 0) showChannelMenu (h.ch);
        else if (h.part == Part::slotEmpty) showInsertAddMenu (h.ch, h.slot);
        else showSlotMenu (h.ch, h.slot);
        pressed = {};
        return;
    }

    // Ctrl on an insert: bypass it. Alt-click removes it; Alt-drag copies it.
    if (e.mods.isCommandDown() && h.part == Part::slotBody && h.slot >= 0)
    {
        setBypass (h.ch, h.slot, ! engine.channel (h.ch).slots[h.slot].bypass);
        pressed = {};
        return;
    }

    auto& c = engine.channel (h.ch);
    switch (h.part)
    {
        case Part::chanName:
        case Part::chanNum:   selectClick (h.ch, e.mods); break;
        case Part::chanIn:    showIOMenu (h.ch, true); break;
        case Part::chanOut:   showIOMenu (h.ch, false); break;
        case Part::chanSt:    toggleStereo (h.ch); break;
        case Part::chanMute:  setMute (h.ch, ! c.mute); break;
        case Part::slotEmpty: stripDragStart = stripScroll (h.ch); break;   // picker on release, unless dragged
        default: break;
    }
}

void RackView::mouseDrag (const MouseEvent& e)
{
    if (touchUi())
    {
        touchDrag (e);
        return;
    }
    if (pressed.part == Part::chanName)
    {
        // the track's card pans the rack; the coloured number is the reorder handle
        if (! draggingPan && e.getDistanceFromDragStart() > 6)
        {
            draggingPan = true;
            ++pressToken;
            if (auto* v = scroller()) panStart = v->getViewPositionY();
        }
        if (draggingPan)
        {
            if (auto* v = scroller()) v->setViewPosition (v->getViewPositionX(), panStart - e.getDistanceFromDragStartY());
            return;
        }
    }
    const bool rowHandle = pressed.part == Part::chanNum;
    if (pressed.part == Part::slotEmpty)
    {
        // dragging an empty slot sideways scrolls that track's inserts
        if (! draggingStrip && std::abs (e.getDistanceFromDragStartX()) > 6)
            draggingStrip = true;
        if (draggingStrip)
            scrollStrip (pressed.ch, stripDragStart - (float) e.getDistanceFromDragStartX() / scale - stripScroll (pressed.ch));
        return;
    }
    if (pressed.part != Part::slotBody && pressed.part != Part::slotLabel && ! rowHandle)
        return;
    if (! draggingSlot && ! draggingRow && e.getDistanceFromDragStart() > 6)
    {
        draggingSlot = pressed.part == Part::slotBody || pressed.part == Part::slotLabel;
        draggingRow = rowHandle;
        dragCopy = draggingSlot && e.mods.isAltDown();   // Alt held as the drag starts: a copy on release
    }
    if (draggingSlot || draggingRow)
    {
        dragPos = toDesign (e.getPosition());
        repaint();
    }
}

void RackView::mouseUp (const MouseEvent& e)
{
    if (touchUi())
    {
        touchUp (e);
        return;
    }
    mouseUpDesktop (e);
}

void RackView::mouseUpDesktop (const MouseEvent& e)
{
    if (draggingPan)
    {
        draggingPan = false;
        pressed = {};
        return;
    }
    const auto h = hitTest (toDesign (e.getPosition()));
    if (draggingSlot)
    {
        if (h.slot >= 0)
        {
            closeEditor (pressed.ch, pressed.slot);
            closeEditor (h.ch, h.slot);
            if (dragCopy)
            {
                // an insert shifts the target's later inserts along: any editor open on that strip would
                // now belong to another plugin
                for (int s = 0; s < (int) engine.channel (h.ch).slots.size(); ++s)
                    closeEditor (h.ch, s);
                engine.copyPlugin (pressed.ch, pressed.slot, h.ch, h.slot);
            }
            else
                engine.movePlugin (pressed.ch, pressed.slot, h.ch, h.slot);
        }
        dragCopy = false;
        changed();
    }
    else if (draggingRow)
    {
        int target = jlimit (0, engine.visibleChannels, (toDesign (e.getPosition()).y - PAD + rowH() / 2) / rowH());
        if (target > pressed.row) --target;   // the row leaves its own place first
        engine.moveRow (pressed.row, jmin (target, engine.visibleChannels - 1));
        changed();
    }
    else if (e.mods.isAltDown() && (pressed.part == Part::slotBody || pressed.part == Part::slotLabel)
             && h.ch == pressed.ch && h.slot == pressed.slot && h.slot >= 0 && ! e.mods.isPopupMenu())
    {
        const auto targets = targetsFor (h.ch);
        for (int target : targets)
            if (h.slot < engine.channel (target).slots.size() && ! engine.channel (target).slots[h.slot].isEmpty())
            {
                closeEditor (target, h.slot);
                engine.removePlugin (target, h.slot);
            }
        channelsChanged (targets);
        changed();
    }
    else if (pressed.part == Part::slotBody && h.ch == pressed.ch && h.slot == pressed.slot && ! e.mods.isPopupMenu())
    {
        openInsertTabs (h.ch, h.slot);
    }
    else if (pressed.part == Part::slotLabel && h.ch == pressed.ch && h.slot == pressed.slot && ! e.mods.isPopupMenu())
    {
        showPicker (h.ch, h.slot);   // the name ribbon: choose another plugin for this insert
    }
    else if (pressed.part == Part::slotEmpty && ! draggingStrip && h.ch == pressed.ch && h.slot == pressed.slot && ! e.mods.isPopupMenu())
    {
        showPicker (h.ch, h.slot);
    }
    draggingSlot = draggingRow = draggingStrip = false;
    pressed = {};
}

void RackView::mouseDoubleClick (const MouseEvent& e)
{
    if (doubleClickHandled)
    {
        doubleClickHandled = false;
        return;
    }
    const auto h = hitTest (toDesign (e.getPosition()));
    if (h.part == Part::chanNum)
        showColours (h.ch);
    else if (h.part == Part::chanName)
        startRename (h.row);
    else if (h.part == Part::chanGain)
    {
        const auto targets = targetsFor (h.ch);
        for (int t : targets)
            engine.channel (t).gain = 1.0f;
        channelsChanged (targets);
    }
}

void RackView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    const auto p = toDesign (e.getPosition());
    const int row = (p.y - PAD) / rowH();
    if (row >= 0 && row < engine.visibleChannels && stripRect (row).contains (p) && (w.deltaX != 0.0f || e.mods.isShiftDown()))
    {
        // over a track's inserts: sideways wheel (or Shift+wheel) scrolls just that strip
        const float delta = w.deltaX != 0.0f ? -w.deltaX : -w.deltaY;
        scrollStrip (engine.order[(size_t) row], delta * (float) (fxW() + GAP) * 1.5f);
        return;
    }
    Component::mouseWheelMove (e, w);   // the viewport always scrolls; the wheel never changes a fader
}

//==============================================================================
void RackView::startRename (int row)
{
    if (touchUi())
    {
        // no keyboard: pick a name from the list
        SafePointer<RackView> safe (this);
        const int ch = engine.order[(size_t) row];
        askName ("Renomear canal"_t, engine.channel (ch).name, [safe, ch] (String name)
        {
            if (safe == nullptr) return;
            safe->engine.channel (ch).name = name;
            safe->changed();
        });
        return;
    }
    finishRename (true);
    renamingCh = engine.order[row];
    nameEditor.setBounds (nameRect (chanRect (row)).expanded (2, 1).toFloat().transformedBy (AffineTransform::scale (scale)).getSmallestIntegerContainer());
    nameEditor.applyFontToAllText (FontOptions (13.0f * scale, Font::bold));
    nameEditor.setText (engine.channel (renamingCh).name, false);
    nameEditor.setVisible (true);
    nameEditor.grabKeyboardFocus();
    nameEditor.selectAll();
    repaintDesign (chanRect (row));
}

void RackView::finishRename (bool commit)
{
    if (renamingCh < 0)
        return;
    const int ch = renamingCh;
    renamingCh = -1;   // first: hiding the editor triggers focus-lost again
    const auto name = nameEditor.getText().trim();
    if (commit && name.isNotEmpty())
        engine.channel (ch).name = name;
    nameEditor.setVisible (false);
    changed();
}

void RackView::askName (const String& title, const String& initial, std::function<void (String)> done)
{
    if (! touchUi())
    {
        Overlay::prompt (title, initial, "OK", std::move (done));
        return;
    }
    // touch mode: never the on-screen keyboard; names and numbers come from a list
    StringArray options;
    if (initial.containsOnly ("0123456789"))
        options.addTokens ("1 2 4 6 8 12 16 24 32 48 64", " ", {});
    else if (title == "Renomear canal"_t)
    {
        options.addTokens ("Kick In|Kick Out|Snare Top|Snare Bottom|Hi-Hat|Tom 1|Tom 2|Floor Tom|Overheads|Room|Bass DI|Bass Amp|"
                           "Guitar|Guitar 2|Acoustic|Keys|Piano|Synth|Lead Vocal|Backing Vox|Choir|Speech Mic|Sax|Trumpet|"
                           "Percussion|Playback|Click|FX Return", "|", {});
        // more than one track with the same name: suggest a numbered one too
        if (! options.contains (initial)) options.insert (0, initial);
    }
    else
    {
        options.add (initial);
        for (int i = 2; i <= 4; ++i) options.add (initial + " " + String (i));
        options.addTokens ("Ao vivo|Ensaio|Show|A|B|C", "|", {});
    }
    Overlay::choose (title, options, initial, std::move (done));
}
void RackView::toggleStereo (int ch)
{
    auto& c = engine.channel (ch);
    c.stereo = ! c.stereo;
    int inL = c.inL, inR = c.inR, outL = c.outL, outR = c.outR;
    if (c.stereo)
    {
        // start as the obvious pair; L and R can then be picked independently
        auto available = [this] (bool input)
        {
            auto* d = engine.deviceManager.getCurrentAudioDevice();
            return d == nullptr ? 0 : (input ? d->getActiveInputChannels() : d->getActiveOutputChannels()).countNumberOfSetBits();
        };
        if (inL >= 0 && inR < 0 && inL + 1 < available (true)) inR = inL + 1;
        if (outL >= 0 && outR < 0 && outL + 1 < available (false)) outR = outL + 1;
    }
    else
        inR = outR = -1;
    c.dualOut = false;
    engine.setIO (ch, inL, inR, outL, outR);
    changed();
}

//==============================================================================
void RackView::showPicker (int ch, int slot, std::function<void()> onPicked)
{
    closeAllEditors();   // a plugin's editor closes when the picker opens over it
    auto types = engine.knownPlugins.getTypes();
   #if JUCE_ANDROID
    // the list copied from the PC names Windows plugins: offer only what this device can load -- unless this
    // device is controlling the PC, where those Windows plugins are exactly what should be added (they run there)
    if (! remoteSlots)
        types.removeIf ([] (const PluginDescription& d)
        {
            return d.pluginFormatName != LiveRigPluginFormat::formatName && ! (File::isAbsolutePath (d.fileOrIdentifier) && File (d.fileOrIdentifier).exists());
        });
   #endif
    // a VST3 copy with the same name as a built-in would open without LiveRig's panel: keep only the built-in
    {
        StringArray builtinNames;
        for (const auto& d : types)
            if (d.pluginFormatName == LiveRigPluginFormat::formatName) builtinNames.addIfNotAlreadyThere (d.name);
        types.removeIf ([&] (const PluginDescription& d)
        {
            return d.pluginFormatName != LiveRigPluginFormat::formatName && builtinNames.contains (d.name);
        });
    }
    if (types.isEmpty())
    {
        PopupMenu m;
        m.addItem (1, "Nenhum plugin ainda - procurar plugins..."_t);
        m.showMenuAsync (menuOptions(), [this] (int r)
        {
            if (r == 1 && onNeedPlugins) onNeedPlugins();
        });
        return;
    }
    auto* host = findParentComponentOfClass<MainComponent>();
    if (host == nullptr)
        return;

    SafePointer<RackView> safe (this);
    const auto targets = (engine.isBus (ch) || engine.isAux (ch) || engine.isMatrix (ch)) ? std::vector<int> { ch } : targetsFor (ch);
    auto title = engine.channel (ch).name + "  -  insert "_t + String (slot + 1);
    if (targets.size() > 1)
        title << "  -  " << (int) targets.size() << " canais selecionados"_t;
    // default to the track's own format; the switch in the picker changes it
    const auto& tc = engine.channel (ch);
    const auto variant = tc.stereo ? PluginPicker::Variant::stereo : PluginPicker::Variant::mono;
    picker = std::make_unique<PluginPicker> (types, thumbs, favourites, *engine.latencies, title, variant,
        [safe, ch, slot, targets, onPicked] (const PluginDescription& d)
        {
            if (safe == nullptr) return;
            String err;
            MouseCursor::showWaitCursor();
            bool ok = true;
            for (int t : targets)   // the clicked track and every other selected one, same slot
            {
                String e;
                if (t != ch) safe->closeEditor (t, slot);
                if (safe->remoteSlots)   // controlling: the plugin runs on the controlled device, its window comes from there
                {
                    safe->engine.addOfflineSlot (t, slot, d);
                    continue;
                }
                if (! safe->engine.loadPlugin (t, slot, d, e))
                {
                    ok = ok && t != ch;
                    err << safe->engine.channel (t).name << ": " << e << "\n";
                }
            }
            MouseCursor::hideWaitCursor();
            safe->changed();
            if (err.isNotEmpty())
                Overlay::message ("Não foi possível carregar o plugin"_t, d.name + "\n\n" + err);
            if (ok && ! safe->engine.channel (ch).slots[slot].isEmpty())
            {
                if (onPicked != nullptr)
                    onPicked();   // e.g. reopen the touch channel screen on this new insert
                else if (safe->remoteSlots)   // let the slots reach the PC first, so its window opens on a loaded plugin
                    Timer::callAfterDelay (600, [safe, ch, slot] { if (safe != nullptr) safe->openInsertTabs (ch, slot); });
                else
                    safe->openInsertTabs (ch, slot);
            }
        },
        [safe]
        {
            MessageManager::callAsync ([safe] { if (safe != nullptr) safe->picker.reset(); });
        });
    showOverlay (*picker);
    picker->focusSearch();   // a no-op in touch mode (no search box)
}

static void addChunked (PopupMenu& m, int baseId, const StringArray& names, int ticked)
{
    // long device lists are split into groups of 16
    auto item = [&] (PopupMenu& into, int i) { into.addItem (baseId + i, String (i + 1) + ": " + names[i], true, i == ticked); };
    if (names.size() <= 16)
    {
        for (int i = 0; i < names.size(); ++i) item (m, i);
        return;
    }
    for (int start = 0; start < names.size(); start += 16)
    {
        PopupMenu sub;
        const int end = jmin (names.size(), start + 16);
        for (int i = start; i < end; ++i) item (sub, i);
        m.addSubMenu (String (start + 1) + " - " + String (end), sub, true, Image(), ticked >= start && ticked < end);
    }
}

void RackView::showIOMenu (int ch, bool input)
{
    auto* dev = engine.deviceManager.getCurrentAudioDevice();
    if (dev == nullptr)
    {
        Overlay::message ("Nenhum dispositivo de áudio"_t, "Escolha um dispositivo de áudio primeiro (botão Áudio)."_t);
        return;
    }
    // the callback only receives active channels, packed in order: index menus by that order
    const auto allNames = input ? dev->getInputChannelNames() : dev->getOutputChannelNames();
    const auto activeBits = input ? dev->getActiveInputChannels() : dev->getActiveOutputChannels();
    StringArray names;
    for (int i = 0; i < allNames.size() && names.size() < kMaxDeviceChannels; ++i)
        if (activeBits[i])
            names.add (allNames[i]);

    auto& c = engine.channel (ch);
    const int curL = input ? c.inL.load() : c.outL.load();
    const int curR = input ? c.inR.load() : c.outR.load();

    PopupMenu m;
    const bool pair = c.stereo || (! input && c.dualOut);
    const bool summed = ! input && c.stereo && curR < 0 && curL >= 0;   // a stereo track on one output: L + R summed
    m.addSectionHeader (c.name + (input ? " IN" : " OUT") + (summed ? "  (ST em 1 OUT)" : c.stereo ? "  (ST)" : pair ? "  (mono para 2 OUT)" : ""));
    if (! input && ! c.stereo)
    {
        m.addItem (2, "Mono para 2 OUT (L/R)", true, c.dualOut);
        m.addSeparator();
    }
    if (! input && c.stereo)
    {
        m.addItem (4, "Estéreo para 1 OUT (L+R somados)"_t, curL >= 0, summed);
        m.addSeparator();
    }
    m.addItem (1, "Nenhuma"_t, true, curL < 0 && curR < 0);
    if (pair && ! summed)
    {
        PopupMenu left, right;
        addChunked (left, 1000, names, curL);
        addChunked (right, 3000, names, curR);
        m.addSubMenu ("Esquerda"_t + String (curL >= 0 ? "  (" + String (curL + 1) + ")" : ""), left);
        m.addSubMenu ("Direita"_t + String (curR >= 0 ? "  (" + String (curR + 1) + ")" : ""), right);
    }
    else
        addChunked (m, 1000, names, curL);

    SafePointer<RackView> safe (this);
    m.showMenuAsync (menuOptions(), [safe, ch, input] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto& cc = safe->engine.channel (ch);
        int l = input ? cc.inL.load() : cc.outL.load();
        int rr = input ? cc.inR.load() : cc.outR.load();
        if (r == 2)
        {
            // mono track: one input, two outputs; R starts as the next output when there is one
            cc.dualOut = ! cc.dualOut;
            int outs = 0;
            if (auto* dv = safe->engine.deviceManager.getCurrentAudioDevice())
                outs = dv->getActiveOutputChannels().countNumberOfSetBits();
            rr = cc.dualOut && l >= 0 && l + 1 < outs ? l + 1 : -1;
        }
        if (r == 4)
        {
            // stereo on one output (R off, summed into L), or back to two: R the next output when there is one
            int outs = 0;
            if (auto* dv = safe->engine.deviceManager.getCurrentAudioDevice())
                outs = dv->getActiveOutputChannels().countNumberOfSetBits();
            rr = rr >= 0 ? -1 : (l >= 0 && l + 1 < outs ? l + 1 : l);
        }
        if (r == 1) l = rr = -1;
        else if (r >= 3000) rr = r - 3000;
        else if (r >= 1000) l = r - 1000;
        if (input) safe->engine.setIO (ch, l, rr, cc.outL, cc.outR);
        else safe->engine.setIO (ch, cc.inL, cc.inR, l, rr);
        safe->changed();
    });
}

void RackView::showChannelMenu (int ch)
{
    auto& c = engine.channel (ch);
    PopupMenu m;
    m.addSectionHeader (c.name);
    m.addItem (1, "Renomear..."_t);
    m.addItem (9, "Escolher cor..."_t);
    if (hasUi24RInput (ch))
        m.addItem (13, "Ganho físico UI24R (Input "_t + String (c.inL.load() - 9) + ")..."_t);
    m.addItem (2, "Estéreo (ST)"_t, true, c.stereo);
    m.addItem (3, "Mudo"_t, true, c.mute);
    m.addItem (4, "Zerar ganho (0 dB)"_t, c.gain != 1.0f);
    if (! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMatrix (ch))
        m.addItem (14, "Adicionar send..."_t);
    m.addSeparator();

    m.addItem (5, "Salvar chain..."_t);
    const int nSel = isSelected (ch) ? selectedCount() : 1;
    m.addItem (7, nSel > 1 ? "Carregar chain nos "_t + String (nSel) + " canais selecionados..." : String ("Carregar chain..."_t));
    m.addSeparator();
    m.addItem (6, nSel > 1 ? "Remover todos os plugins dos "_t + String (nSel) + " canais selecionados" : String ("Remover todos os plugins"_t));
    m.addItem (8, "Excluir canal..."_t);
    if (selectedCount() > 1)
        m.addItem (12, "Excluir canais selecionados ("_t + String (selectedCount()) + ")...");
    m.addSeparator();
    m.addItem (10, "Selecionar todos os canais"_t, engine.visibleChannels > 0);
    m.addItem (11, "Limpar seleção"_t, selectedCount() > 0);

    SafePointer<RackView> safe (this);
    m.showMenuAsync (menuOptions(), [safe, ch] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto& self = *safe;
        auto& cc = self.engine.channel (ch);
        if (r == 1)
        {
            if (self.isShowing())
                self.startRename (self.rowOf (ch));
            else
                self.askName ("Renomear canal"_t, cc.name, [safe, ch] (String name)
                {
                    if (safe == nullptr) return;
                    safe->engine.channel (ch).name = name;
                    safe->changed();
                });
        }
        if (r == 9) self.showColours (ch);
        if (r == 13) self.showUi24RGain (ch);
        if (r == 14) self.showSendMenu (ch);
        if (r == 10)
        {
            for (int row = 0; row < self.engine.visibleChannels; ++row)
                self.selection[(size_t) self.engine.order[row]] = true;
        }
        if (r == 11) self.clearSelection();
        if (r == 2) self.toggleStereo (ch);
        if (r == 3) self.setMute (ch, ! cc.mute);
        if (r == 4) cc.gain = 1.0f;
        if (r == 5)
            self.askName ("Salvar chain"_t, cc.name, [safe, ch] (String name)
            {
                if (safe != nullptr && ! safe->engine.saveChain (ch, name))
                    Overlay::message ("Falha ao salvar"_t, name);
            });
        if (r == 7) self.showChains (ch);
        if (r == 6)
            for (int t : self.targetsFor (ch))
            {
                for (int sl = 0; sl < self.engine.channel (t).slots.size(); ++sl)
                    self.closeEditor (t, sl);
                self.engine.clearChannel (t);
                self.engine.channel (t).chain = {};   // no chain left on it
            }
        if (r == 8)
        {
            self.deleteTrack (ch);
            return;
        }
        if (r == 12)
        {
            self.deleteSelectedTracks();
            return;
        }
        self.changed();
    });
}

void RackView::showInsertAddMenu (int ch, int slot)
{
    SafePointer<RackView> safe (this);
    PopupMenu m;
    m.addItem (1, "Adicionar plugin..."_t);
    if (! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMatrix (ch))
    {
        if (engine.numAux() > 0)
        {
            PopupMenu auxes;
            for (int a = 0; a < engine.numAux(); ++a)
            {
                const int ac = engine.auxChannel (a);
                auxes.addItem (100 + a, ac >= 0 ? engine.channel (ac).name : "Aux " + String (a + 1),
                               true, engine.hasAuxSend (ch, a));
            }
            m.addSubMenu ("Enviar para aux"_t, auxes);
        }
        m.addItem (2, "Novo aux..."_t);
    }
    m.showMenuAsync (menuOptions(), [safe, ch, slot] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 1) { safe->showPicker (ch, slot); return; }
        if (r == 2)
        {
            const int a = safe->engine.addAux();
            if (a >= 0) safe->engine.addAuxSend (ch, a);
            safe->changed();
            return;
        }
        if (r >= 100)
        {
            const int a = r - 100;
            if (safe->engine.hasAuxSend (ch, a)) safe->engine.removeAuxSend (ch, a);
            else safe->engine.addAuxSend (ch, a);
            safe->changed();
        }
    });
}

void RackView::showSendMenu (int ch, std::function<void()> onChanged)
{
    SafePointer<RackView> safe (this);
    PopupMenu m;
    if (! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMatrix (ch))
    {
        if (engine.numAux() > 0)
        {
            PopupMenu auxes;
            for (int a = 0; a < engine.numAux(); ++a)
            {
                const int ac = engine.auxChannel (a);
                auxes.addItem (100 + a, ac >= 0 ? engine.channel (ac).name : "Aux " + String (a + 1),
                               true, engine.hasAuxSend (ch, a));
            }
            m.addSubMenu ("Enviar para aux"_t, auxes);
        }
        m.addItem (2, "Novo aux..."_t);
    }
    else
        m.addItem (1, "Este canal não tem envios de aux"_t, false);
    m.showMenuAsync (menuOptions(), [safe, ch, onChanged] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 2)
        {
            const int a = safe->engine.addAux();
            if (a >= 0) safe->engine.addAuxSend (ch, a);
            safe->changed();
            if (onChanged) onChanged();
            return;
        }
        if (r >= 100)
        {
            const int a = r - 100;
            if (safe->engine.hasAuxSend (ch, a)) safe->engine.removeAuxSend (ch, a);
            else safe->engine.addAuxSend (ch, a);
            safe->changed();
            if (onChanged) onChanged();
        }
    });
}

void RackView::showSlotMenu (int ch, int s){
    auto& slot = engine.channel (ch).slots[s];
    auto presets = engine.presetFolder (slot.desc).findChildFiles (File::findFiles, false, "*.lrpreset");
    presets.sort();

    PopupMenu m, load, remove;
    m.addSectionHeader (slot.name + (slot.preset.isNotEmpty() ? "  -  " + slot.preset : String()));
    m.addItem (1, "Abrir editor"_t);
    m.addItem (2, "Bypass", true, slot.bypass);
    m.addItem (3, "Substituir..."_t);
    m.addSeparator();
    m.addItem (7, "Salvar preset..."_t);
    for (int i = 0; i < presets.size(); ++i)
    {
        const auto n = presets[i].getFileNameWithoutExtension();
        load.addItem (100 + i, n, true, n == slot.preset);
        remove.addItem (200 + i, n);
    }
    if (presets.isEmpty())
        load.addItem (-1, "(nenhum preset ainda)"_t, false);
    m.addSubMenu ("Carregar preset"_t, load);
    m.addSubMenu ("Excluir preset"_t, remove, ! presets.isEmpty());
    PopupMenu side;
    if (engine.hasSidechainInput (ch, s))
    {
        side.addItem (5000, "Nenhum (o próprio sinal)"_t, true, slot.sidechain < 0);
        for (int row = 0; row < engine.visibleChannels; ++row)
        {
            const int src = engine.order[(size_t) row];
            if (src == ch) continue;
            side.addItem (6000 + src, String (row + 1) + ": " + engine.channel (src).name + "  (" + ioLabel (engine.channel (src), true) + ")",
                          true, slot.sidechain == src);
        }
        m.addSeparator();
        m.addSubMenu ("Sidechain (chave de outro canal)"_t, side);
    }
    m.addSeparator();
    m.addItem (4, "Mover para a esquerda"_t, s > 0);
    m.addItem (5, "Mover para a direita"_t, s < engine.channel (ch).slots.size() - 1);
    m.addSeparator();
    m.addItem (6, "Remover"_t + (isSelected (ch) && selectedCount() > 1 ? "  (" + String (selectedCount()) + " canais selecionados)"_t : String()));

    SafePointer<RackView> safe (this);
    m.showMenuAsync (menuOptions(), [safe, ch, s, presets] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto& self = *safe;
        auto& sl = self.engine.channel (ch).slots[s];
        if (r == 1) self.openInsertTabs (ch, s);
        if (r == 2) self.setBypass (ch, s, ! sl.bypass);
        if (r == 3) self.showPicker (ch, s);
        if (r == 4 || r == 5)
        {
            const int to = s + (r == 4 ? -1 : 1);
            self.closeEditor (ch, s);
            self.closeEditor (ch, to);
            self.engine.movePlugin (ch, s, ch, to);
        }
        if (r == 5000) self.engine.setSidechain (ch, s, -1);
        if (r >= 6000) self.engine.setSidechain (ch, s, r - 6000);
        if (r == 6)
            for (int t : self.targetsFor (ch))
                if (! self.engine.channel (t).slots[s].isEmpty())
                    self.engine.removePlugin (t, s);
        if (r == 7)
            self.askName ("Salvar preset - "_t + sl.name, sl.preset.isNotEmpty() ? sl.preset : String ("Preset 1"), [safe, ch, s] (String name)
            {
                if (safe == nullptr) return;
                if (! safe->engine.savePreset (ch, s, name))
                    Overlay::message ("Falha ao salvar"_t, name);
                safe->changed();
            });
        if (r >= 100 && r < 200 && r - 100 < presets.size())
            self.engine.loadPreset (ch, s, presets[r - 100]);
        if (r >= 200 && r - 200 < presets.size())
        {
            if (presets[r - 200].getFileNameWithoutExtension() == sl.preset)
                sl.preset = {};
            presets[r - 200].moveToTrash();
        }
        self.changed();
    });
}

//==============================================================================
void RackView::openInsertTabs (int ch, int slot)
{
    if (auto* host = findParentComponentOfClass<MainComponent>())
        host->mixer.showInsertList (ch, slot);
    else
        openEditor (ch, slot);
}

void RackView::openEditor (int ch, int slot, int minTop)
{
    auto& sl = engine.channel (ch).slots[slot];
    if (sl.plugin == nullptr)
    {
        if (sl.offline != nullptr && openRemote && openRemote (ch, slot))
            return;
        if (sl.offline != nullptr)
            Overlay::message (sl.name + "  -  OFFLINE",
                             "Este plugin está na sessão, mas não pode ser carregado aqui"_t
                           #if JUCE_ANDROID
                             + " - plugins VST3 de Windows não rodam no Android."_t
                           #else
                             + " (não está instalado neste computador)."_t
                           #endif
                             + "\n\nO áudio passa direto por ele. As configurações dele ficam guardadas e voltam a valer quando a sessão for aberta num computador que tenha o plugin."_t);
        return;
    }
    const auto key = keyOf (ch, slot);
    if (key == editorKey && editorOverlay != nullptr)
        return;
    if (onOpeningHere) onOpeningHere (ch, slot);   // streamed to a controller now: it comes back here
    closeAllEditors();   // one editor at a time, in the overlay
    auto* host = findParentComponentOfClass<MainComponent>();
    if (host == nullptr)
        return;

    AudioProcessorEditor* ed = sl.plugin->hasEditor() ? sl.plugin->createEditorIfNeeded() : nullptr;
    if (ed == nullptr)
        ed = new GenericAudioProcessorEditor (*sl.plugin);
    // the panel adds 32 x 62 around the editor (margins and title bar) plus the Mix bar; shrink a resizable editor that wouldn't fit
    // touch mode: the window takes the whole screen (no margins) and the editor grows or shrinks to fill it
    const bool fill = touchUi();
    // touch mode: the editor gets everything under a 44 px title bar (which also holds the Mix)
    const int maxW = fill ? host->getWidth() - 4 : host->getWidth() - 40 - 32,
              maxH = fill ? host->getHeight() - 44 - 4 : host->getHeight() - 40 - 62 - EditorPanel::mixBarH();
    if (fill && ed->isResizable())
        ed->setSize (maxW, maxH);   // touch mode: the plugin fills its window, edge to edge
    else if (ed->isResizable() && (ed->getWidth() > maxW || ed->getHeight() > maxH))
    {
        if (auto* c = ed->getConstrainer(); c != nullptr && c->getFixedAspectRatio() > 0.0)
        {
            // keep the shape (LiveRig's drawn panels): scale to fit both ways
            const double k = jmin ((double) maxW / ed->getWidth(), (double) maxH / ed->getHeight());
            ed->setSize (roundToInt (ed->getWidth() * k), roundToInt (ed->getHeight() * k));
        }
        else
            ed->setSize (jmin (ed->getWidth(), maxW), jmin (ed->getHeight(), maxH));
    }

    SafePointer<RackView> safe (this);
    const bool builtIn = sl.desc.pluginFormatName == LiveRigPluginFormat::formatName;
    auto panel = std::make_unique<EditorPanel> (ed, sl.desc, thumbs, forceStills && ! builtIn, [safe]
    {
        if (safe == nullptr) return;
        ++safe->stillsCaptured;
        safe->changed();
    });
    auto* raw = panel.get();
    // the room on this screen (it may change, e.g. the window resized): the editor is kept inside it
    raw->room = [host = SafePointer<MainComponent> (host), fill]
    {
        if (host == nullptr) return juce::Point<int> (4096, 4096);
        return fill ? juce::Point<int> (host->getWidth() - 4, host->getHeight() - 44 - 4)
                    : juce::Point<int> (host->getWidth() - 40 - 32, host->getHeight() - 40 - 62 - EditorPanel::mixBarH());
    };
    raw->fitEditor();   // a fixed-size editor that opens too big
    raw->logSizes ("opened");
    raw->attachMix (sl.mix.load(), [safe, ch, slot] (float v)
    {
        if (safe == nullptr) return;
        safe->engine.setMix (ch, slot, v);
        safe->changed();
    });
    const auto size = raw->editorSize();
    auto title = engine.channel (ch).name + "  -  " + sl.name;
    if (sl.preset.isNotEmpty())
        title << "  -  " << sl.preset;
   #if JUCE_WINDOWS
    // a VST3's window shows a stale picture (often the last plugin's) before it draws: a placeholder in the dialog's
    // colour is put where the plugin will be before its window exists, so that never shows; it goes once the plugin
    // has drawn. Nothing heavy here (no snapshot): the dialog itself appears at once
    if (! builtIn)
        if (auto* peer = host->getPeer())
        {
            const float k = (float) peer->getPlatformScaleFactor();
            const auto area = Overlay::hostArea().withSizeKeepingCentre (size.x + 32, size.y + 62).reduced (16).withTrimmedTop (30);
            const auto at = (peer->getAreaCoveredBy (*host).toFloat().getTopLeft() + area.toFloat().getTopLeft());
            const auto r = (Rectangle<float> (at.x, at.y, (float) area.getWidth(), (float) area.getHeight()) * k).getSmallestIntegerContainer().expanded (4);
            raw->cover = wingui::coverShow (peer->getNativeHandle(), nullptr, r.getX(), r.getY(), r.getWidth(), r.getHeight(), (unsigned) (Palette::bar.getARGB() & 0xffffff));
        }
   #endif
    auto* o = Overlay::panel (title, std::move (panel), size.x + 32, size.y + 62);
    if (o == nullptr)
        return;
    if (minTop >= 0) o->setPanelTop (minTop);
    if (fill)
        o->setFillScreen();
    o->setHeader (&raw->mixStrip(), true);   // Mix beside the plugin title, not under the editor
    o->hint = editorHint;
    o->setPanelOnlyHits();   // an insert can still be clicked (it replaces this editor) while this one is open
    SafePointer<Overlay> safeOverlay (o);
    raw->onEditorResized = [raw, safeOverlay]
    {
        if (safeOverlay == nullptr) return;
        const auto sz = raw->editorSize();
        safeOverlay->setPanelSize (sz.x + 32, sz.y + 62);
    };
    // a plugin may resize while its window is being attached (Virtual Mix Rack grows from 823 to 1313 px wide), before
    // the line above listened: the dialog takes the editor's real size now, and again once the plugin has settled
    raw->onEditorResized();
    Timer::callAfterDelay (300, [safeRaw = SafePointer<EditorPanel> (raw)]
    {
        if (safeRaw == nullptr) return;
        safeRaw->fitEditor();
        if (safeRaw->onEditorResized) safeRaw->onEditorResized();
        safeRaw->logSizes ("settled");
    });
    o->onCancel = [safe, key]
    {
        if (safe != nullptr && safe->editorKey == key)
        {
            safe->closeAllEditors();
            if (safe->onEditorCancelled) safe->onEditorCancelled();
        }
    };
    editorOverlay = o;
    editorPanel = raw;
    editorKey = key;
    if (! builtIn)   // a VST3's native window: covered until it has drawn and settled
        raw->coverUntilSettled();
}

void RackView::closeEditor (int ch, int slot)
{
    if (keyOf (ch, slot) == editorKey)
        closeAllEditors();
}

void RackView::closeAllEditors()
{
    editorKey = -1;
    if (editorOverlay != nullptr)   // out of sight first: the plugin's window never shows going black
        editorOverlay->setVisible (false);
    if (editorPanel != nullptr)
        editorPanel->destroyEditor();
    if (editorOverlay != nullptr)
        editorOverlay->close();
    editorPanel = nullptr;
    editorOverlay = nullptr;
}

// defined here, where EditorPanel is complete (a plugin's editor may own a native window that sits
// above anything the app paints, so menus must not be drawn inside the window while one is open)
bool RackView::editorOpen() const
{
    return editorPanel != nullptr;
}
void RackView::setMute (int ch, bool on)
{
    const auto targets = targetsFor (ch);
    for (int t : targets)
        engine.channel (t).mute = on;
    channelsChanged (targets);
}

void RackView::setBypass (int ch, int slot, bool on)
{
    const auto targets = targetsFor (ch);
    for (int t : targets)
        if (! engine.channel (t).slots[slot].isEmpty())
            engine.channel (t).slots[slot].bypass = on;
    channelsChanged (targets);
}

void RackView::showColours (int ch)
{
    const auto targets = targetsFor (ch);
    auto grid = std::make_unique<ColourGrid> (engine.channel (ch).colour);
    auto* raw = grid.get();
    auto title = "Cor  -  "_t + engine.channel (ch).name;
    if (targets.size() > 1) title = "Cor  -  "_t + String ((int) targets.size()) + " canais selecionados"_t;
    auto* o = Overlay::panel (title, std::move (grid), 520, ColourGrid::height() + 62);
    if (o == nullptr)
        return;
    raw->onChosen = [safe = SafePointer<RackView> (this), targets, overlay = SafePointer<Overlay> (o)] (int colour)
    {
        if (safe != nullptr)
        {
            for (int t : targets)
                safe->engine.channel (t).colour = colour;
            safe->changed();
            safe->repaint();
        }
        if (overlay != nullptr)
            overlay->close();
    };
}

void RackView::showGroupColours (int group)
{
    if (group < 0 || group >= engine.numGroups()) return;
    auto grid = std::make_unique<ColourGrid> (engine.group (group).colour);
    auto* raw = grid.get();
    auto* o = Overlay::panel ("Cor  -  "_t + engine.group (group).name, std::move (grid), 520, ColourGrid::height() + 62);
    if (o == nullptr) return;
    raw->onChosen = [safe = SafePointer<RackView> (this), group, overlay = SafePointer<Overlay> (o)] (int colour)
    {
        if (safe != nullptr && group < safe->engine.numGroups())
        {
            safe->engine.group (group).colour = colour;
            safe->changed();
            safe->repaint();
        }
        if (overlay != nullptr) overlay->close();
    };
}

void RackView::showOverlay (Component& c)
{
    if (auto* host = findParentComponentOfClass<MainComponent>())
    {
        host->addAndMakeVisible (c);
        c.setBounds (Overlay::hostArea());
    }
}

void RackView::addTracksPrompt()
{
    SafePointer<RackView> safe (this);
    askName ("Quantos canais adicionar?"_t, "8", [safe] (String value)
    {
        const int n = jlimit (0, 4096, value.getIntValue());   // no channel limit; a sane amount per click
        if (safe == nullptr || n <= 0) return;
        for (int i = 0; i < n; ++i)
            safe->engine.addTrack();
        safe->updateSize();
        safe->changed();
    });
}

void RackView::showChains (int ch)
{
    SafePointer<RackView> safe (this);
    const auto targets = ch < 0 ? std::vector<int>() : targetsFor (ch);
    const auto title = ch < 0 ? String ("Chains  -  adicionar como novo canal"_t)
                     : targets.size() > 1 ? "Chains  -  "_t + String ((int) targets.size()) + " canais selecionados"
                                          : "Chains  -  "_t + engine.channel (ch).name;
    const auto label = ch < 0 ? String ("Adicionar como novo canal"_t)
                     : targets.size() > 1 ? "Carregar nos "_t + String ((int) targets.size()) + " canais selecionados"
                                          : "Carregar em "_t + engine.channel (ch).name;
    chains = std::make_unique<ChainBrowser> (engine, thumbs, title, label,
        [safe, ch, targets] (const File& f)
        {
            if (safe == nullptr) return;
            auto& eng = safe->engine;
            auto list = targets;
            if (ch < 0)
            {
                const int fresh = eng.addTrack();
                if (fresh < 0)
                    return;
                list = { fresh };
            }
            StringArray errors;
            MouseCursor::showWaitCursor();
            for (int t : list)
            {
                for (int s = 0; s < eng.channel (t).slots.size(); ++s)
                    safe->closeEditor (t, s);
                eng.loadChain (t, f, errors);   // replaces the track's plugins, keeps its routing
            }
            MouseCursor::hideWaitCursor();
            errors.removeDuplicates (false);
            if (ch < 0)
                eng.channel (list[0]).name = eng.channel (list[0]).chain;
            safe->updateSize();
            safe->changed();
            if (! errors.isEmpty())
                Overlay::message ("Alguns plugins não puderam ser carregados"_t, errors.joinIntoString ("\n"),
                                  "Remover plugins não carregados"_t,
                                  [safe]
                                  {
                                      if (safe != nullptr)
                                          if (auto* mc = safe->findParentComponentOfClass<MainComponent>())
                                              mc->removeUnloadedPlugins();
                                  });
        },
        [safe]
        {
            MessageManager::callAsync ([safe] { if (safe != nullptr) safe->chains.reset(); });
        });
    showOverlay (*chains);
    chains->focusSearch();
}

// every selected track, after one question (Del, or the track menu)
void RackView::deleteSelectedTracks()
{
    std::vector<int> chans;
    for (int row = 0; row < engine.visibleChannels; ++row)
        if (isSelected (engine.order[(size_t) row])) chans.push_back (engine.order[(size_t) row]);
    if (chans.empty()) return;
    if (chans.size() == 1) { deleteTrack (chans[0]); return; }
    SafePointer<RackView> safe (this);
    Overlay::confirm ("Excluir canais"_t, "Excluir os "_t + String ((int) chans.size()) + " canais selecionados e os seus plugins?"_t,
                      { "Excluir"_t, "Cancelar"_t }, [safe, chans] (int r)
    {
        if (safe == nullptr || r != 0) return;
        for (int ch : chans)
        {
            if ((size_t) ch < safe->selection.size()) safe->selection[(size_t) ch] = 0;
            if (const int row = safe->rowOf (ch); row >= 0) safe->engine.deleteTrack (row);
        }
        safe->anchorRow = -1;
        safe->updateSize();
        safe->changed();
    });
}

void RackView::deleteTrack (int ch)
{
    int plugins = 0;
    for (auto& s : engine.channel (ch).slots)
        plugins += s.isEmpty() ? 0 : 1;

    SafePointer<RackView> safe (this);
    auto doDelete = [safe, ch]
    {
        if (safe == nullptr) return;
        if ((size_t) ch < safe->selection.size())
            safe->selection[(size_t) ch] = 0;
        safe->anchorRow = -1;
        safe->engine.deleteTrack (safe->rowOf (ch));
        safe->updateSize();
        safe->changed();
    };
    if (plugins == 0)
    {
        doDelete();
        return;
    }
    Overlay::confirm ("Excluir canal"_t, "Excluir "_t + engine.channel (ch).name + " e seus "_t + String (plugins)
                                          + (plugins == 1 ? " plugin?" : " plugins?"),
                      { "Excluir"_t, "Cancelar"_t }, [doDelete] (int r) { if (r == 0) doDelete(); });}

//==============================================================================
//==============================================================================
// a row of buttons above the mixer: Main, every bus, and a new-bus button. Clicking the bus already selected
// goes back to Main.
class BusBar : public Component
{
public:
    static constexpr int height = 64;
    BusBar (Engine& e, MixerView& m, std::function<void (int)> select, std::function<void (int)> selectMatrix,
            std::function<void()> changed)
        : engine (e), mixer (m), onSelect (std::move (select)), onSelectMatrix (std::move (selectMatrix)),
          onChanged (std::move (changed))
    {
        setOpaque (true);
    }
    void paint (Graphics& g) override
    {
        scroll = jlimit (0, maxScroll(), scroll);
        g.fillAll (bg);
        g.setColour (border);
        g.fillRect (0, getHeight() - 1, getWidth(), 1);
        for (auto& b : buttons())
        {
            if (! b.r.intersects (getLocalBounds()))
                continue;
            const bool sel = mixer.matrixSofBar ? (b.id >= 1000 && mixer.sofMatrix == b.id - 1000)
                                                : (b.id == -1 && mixer.sofBus < 0 && mixer.sofMatrix < 0)
                                                    || (b.id >= 0 && b.id < 1000 && mixer.sofBus == b.id);
            bool tinted = false;
            Colour bgc = cardDim;
            if (b.id == -1)
            {
                const int mch = engine.masterChannel();
                if (mch >= 0 && engine.channel (mch).colour >= 0 && engine.channel (mch).colour < numChannelColours)
                {
                    bgc = channelColours[engine.channel (mch).colour];
                    tinted = true;
                }
            }
            else if (b.id >= 0 && b.id < 1000)
            {
                if (const int ch = engine.busChannel (b.id); ch >= 0)
                    if (const auto& c = engine.channel (ch); c.colour >= 0 && c.colour < numChannelColours)
                    {
                        bgc = channelColours[c.colour];
                        tinted = true;
                    }
            }
            else if (b.id >= 1000)
            {
                if (const int ch = engine.matrixChannel (b.id - 1000); ch >= 0)
                    if (const auto& c = engine.channel (ch); c.colour >= 0 && c.colour < numChannelColours)
                    {
                        bgc = channelColours[c.colour];
                        tinted = true;
                    }
            }
            if (b.id == -2) bgc = cardDim;
            else if (! tinted) bgc = sel ? (b.id == -1 ? blue.darker (0.35f) : blue.darker (0.2f)) : card;
            g.setColour (tinted && ! sel ? bgc.withAlpha (0.2f) : bgc);
            g.fillRoundedRectangle (b.r.toFloat(), 5.0f);
            if (sel)
            {
                g.setColour (Colours::white);
                g.drawRoundedRectangle (b.r.toFloat().reduced (1.0f), 5.0f, 1.5f);
            }
            g.setColour (sel || tinted ? Colours::white : b.id == -2 ? dim : text);
            g.setFont (FontOptions ((b.id == -2 ? 24.0f : 18.0f) * (touchUi() ? 0.5f : 1.0f), Font::bold));
            g.drawFittedText (b.label, b.r, Justification::centred, 1, 0.7f);
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            for (auto& b : buttons())
                if (b.id >= 1000 && b.r.contains (e.getPosition())) { showSofMatrixMenu (b.id - 1000); return; }
                else if (b.id >= 0 && b.r.contains (e.getPosition()))
                {
                    showSofBusMenu (b.id);
                    return;
                }
            return;
        }
        dragging = false;
        dragStart = scroll;
        down = e.getPosition();
        pressedId = -3;
        for (auto& b : buttons())
            if (b.r.contains (e.getPosition()))
            {
                pressedId = b.id;   // chosen on release, so a drag scrolls without selecting anything
                return;
            }
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (! dragging && std::abs (e.getPosition().x - down.x) > 6)
        {
            dragging = true;
            pressedId = -3;
        }
        if (dragging)
        {
            scroll = jlimit (0, maxScroll(), dragStart - (e.getPosition().x - down.x));
            repaint();
        }
    }
    void mouseUp (const MouseEvent& e) override
    {
        const bool wasDragging = dragging;
        dragging = false;
        const int id = pressedId;
        pressedId = -3;
        if (wasDragging || id == -3)
            return;
        for (auto& b : buttons())
            if (b.id == id && b.r.contains (e.getPosition()))
            {
                if (b.id == -2)
                {
                    if (mixer.matrixSofBar)
                    {
                        const int slot = engine.addMatrix();
                        if (slot >= 0) onSelectMatrix (slot);
                    }
                    else
                    {
                        const int slot = engine.addBus();
                        if (slot >= 0) onSelect (slot);
                    }
                }
                else if (b.id >= 1000) onSelectMatrix (b.id - 1000);
                else if (b.id == mixer.sofBus) onSelect (-1);
                else onSelect (b.id);
                return;
            }
    }
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override
    {
        scroll = jlimit (0, maxScroll(), scroll - roundToInt ((w.deltaX != 0.0f ? w.deltaX : w.deltaY) * 120.0f));
        repaint();
    }
private:
    struct Btn { int id; juce::String label; juce::Rectangle<int> r; };
    int maxScroll() const
    {
        const int step = MixerView::STRIP_W + MixerView::GAP;
        const int n = mixer.matrixSofBar ? engine.numMatrices() : engine.numBuses();
        return juce::jmax (0, 8 + (n + 2) * step - getWidth());
    }
    std::vector<Btn> buttons() const
    {
        std::vector<Btn> out;
        const bool small = touchUi();   // Android/touch: half-height and half-font buttons
        const int w = MixerView::STRIP_W;   // exactly the channel strip width
        const int h = small ? 28 : getHeight() - 8;
        const int step = w + MixerView::GAP;
        int x = 8 - scroll;
        auto add = [&] (int id, const String& label)
        {
            out.push_back ({ id, label, { x, small ? (getHeight() - h) / 2 : 4, w, h } });
            x += step;
        };
        if (mixer.matrixSofBar)
        {
            for (int m = 0; m < engine.numMatrices(); ++m)
            {
                const int ch = engine.matrixChannel (m);
                add (1000 + m, ch >= 0 ? engine.channel (ch).name : "Matriz " + String (m + 1));
            }
            add (-2, "+");
            return out;
        }
        add (-1, "Main LR");
        for (int b = 0; b < engine.numBuses(); ++b)
        {
            const int ch = engine.busChannel (b);
            add (b, ch >= 0 ? engine.channel (ch).name : "Bus " + String (b + 1));
        }
        add (-2, "+");
        return out;
    }
    void showSofBusMenu (int slot)
    {
        SafePointer<BusBar> safe (this);
        PopupMenu m;
        m.addItem (1, "Renomear..."_t);
        m.addItem (2, "Remover"_t);
        m.showMenuAsync (RackView::menuOptions(), [safe, slot] (int r)
        {
            if (safe == nullptr || r == 0) return;
            if (r == 1) safe->renameBus (slot);
            else if (r == 2) safe->removeBusSlot (slot);
        });
    }
    void showSofMatrixMenu (int slot)
    {
        const int ch = engine.matrixChannel (slot);
        if (ch < 0) return;
        SafePointer<BusBar> safe (this);
        PopupMenu m;
        m.addItem (1, "Renomear..."_t);
        m.showMenuAsync (RackView::menuOptions(), [safe, ch] (int r)
        {
            if (safe == nullptr || r != 1) return;
            Overlay::prompt ("Renomear matriz"_t, safe->engine.channel (ch).name, "Renomear"_t, [safe, ch] (String name)
            {
                if (safe == nullptr || name.trim().isEmpty()) return;
                safe->engine.channel (ch).name = name.trim();
                if (safe->onChanged) safe->onChanged();
                safe->repaint();
            });
        });
    }
    void renameBus (int slot)
    {
        const int ch = engine.busChannel (slot);
        if (ch < 0) return;
        SafePointer<BusBar> safe (this);
        Overlay::prompt ("Renomear bus"_t, engine.channel (ch).name, "Renomear"_t, [safe, ch] (String name)
        {
            if (safe == nullptr || name.trim().isEmpty()) return;
            safe->engine.channel (ch).name = name.trim();
            if (safe->onChanged) safe->onChanged();
            safe->repaint();
        });
    }
    void removeBusSlot (int slot)
    {
        const int current = mixer.sofBus;
        if (! engine.removeBus (slot)) return;
        const int next = current == slot ? -1 : current > slot ? current - 1 : current;
        if (onSelect) onSelect (next);
        if (onChanged) onChanged();
    }
    Engine& engine;
    MixerView& mixer;
    std::function<void (int)> onSelect, onSelectMatrix;
    std::function<void()> onChanged;
    int scroll = 0, dragStart = 0, pressedId = -3;
    bool dragging = false;
    juce::Point<int> down;
};

// A matrix card: the matrix name, a tap picks it as the mixer's SOF target, a long press/right click manages it.
class MatrixCard : public Button
{
public:
    explicit MatrixCard (const String& name) : Button (name), label (name) {}
    void paintButton (Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (down || over ? Palette::card.brighter (0.08f) : Palette::cardDim);
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (Palette::border);
        g.drawRoundedRectangle (r, 5.0f, 1.0f);
        g.setColour (Palette::text);
        g.setFont (FontOptions (ModalMetrics::fontSize, Font::bold));
        g.drawFittedText (label, getLocalBounds().reduced (8), Justification::centred, 1, 0.75f);
    }
    std::function<void()> onPick, onMenu;
    void clicked() override
    {
        if (suppressClick) { suppressClick = false; return; }
        if (onPick) onPick();
    }
    void mouseDown (const MouseEvent& e) override { downMs = Time::getMillisecondCounter(); Button::mouseDown (e); }
    void mouseUp (const MouseEvent& e) override
    {
        if ((e.mods.isPopupMenu() || Time::getMillisecondCounter() - downMs >= 500) && onMenu != nullptr)
        {
            suppressClick = true;
            auto fn = onMenu;
            MessageManager::callAsync ([fn] { fn(); });
        }
        Button::mouseUp (e);
    }
private:
    String label;
    bool suppressClick = false;
    double downMs = 0.0;
};

class MatrixPickerPanel : public Component, public FitsContent
{
public:
    MatrixPickerPanel (Engine& e, std::function<void (int)> pick, std::function<void (int)> changed)
        : engine (e), onPick (std::move (pick)), onChanged (std::move (changed))
    {
        view.setViewedComponent (&list, false);
        view.setScrollBarsShown (true, false);
        view.setScrollBarThickness (8);
        addAndMakeVisible (view);
        if (touchUi()) scroller = std::make_unique<TouchScroller> (view);
        rebuild();
    }
    int preferredWidth() override { return touchUi() ? 760 : 620; }
    int heightForWidth (int width) override
    {
        const int w = jmax (150, width - 8), gap = ModalMetrics::gap;
        const int cw = cardWidthFor (w);
        const int cols = jmax (1, (w + gap) / (cw + gap));
        const int rows = jmax (1, ((int) cards.size() + cols - 1) / cols);
        return rows * (ModalMetrics::cardHeight + gap) - gap + 16;
    }
    int addMatrix()
    {
        const int slot = engine.addMatrix();
        if (slot >= 0) rebuild();
        return slot;
    }
    void resized() override
    {
        view.setBounds (getLocalBounds());
        layout();
    }
private:
    int cardWidthFor (int width) const
    {
        int widest = 0;
        for (auto& c : cards)
            if (const int ch = engine.matrixChannel (c->index); ch >= 0)
                widest = jmax (widest, (int) GlyphArrangement::getStringWidth (Font (FontOptions (ModalMetrics::fontSize, Font::bold)),
                                                                              engine.channel (ch).name) + 32);
        return fixedCardWidth (widest, width);
    }
    void rebuild()
    {
        list.removeAllChildren();
        cards.clear();
        for (int m = 0; m < engine.numMatrices(); ++m)
        {
            const int ch = engine.matrixChannel (m);
            if (ch < 0) continue;
            auto c = std::make_unique<CardWithIndex> (engine.channel (ch).name);
            c->index = m;
            auto* raw = c.get();
            raw->onPick = [this, m] { pick (m); };
            raw->onMenu = [this, m, raw] { menu (m, raw); };
            list.addAndMakeVisible (*raw);
            cards.push_back (std::move (c));
        }
        resized();
        if (auto* o = findParentComponentOfClass<Overlay>()) o->resized();
    }
    void pick (int slot)
    {
        if (onPick) onPick (slot);
        if (auto* o = findParentComponentOfClass<Overlay>()) o->close();
    }
    void menu (int slot, Component* target)
    {
        if (slot < 0 || slot >= engine.numMatrices()) return;
        PopupMenu m;
        m.addItem (1, "Renomear..."_t);
        m.addItem (2, "Remover"_t);
        SafePointer<MatrixPickerPanel> safe (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (target)
                                               .withStandardItemHeight (touchUi() ? 44 : 28),
            [safe, slot] (int r)
            {
                if (safe == nullptr || r == 0) return;
                const int ch = safe->engine.matrixChannel (slot);
                if (ch < 0) return;
                if (r == 1)
                {
                    SafePointer<MatrixPickerPanel> sp (safe);
                    Overlay::prompt ("Renomear matriz"_t, safe->engine.channel (ch).name, "Renomear"_t,
                                     [sp, ch] (String name)
                                     {
                                         if (sp == nullptr || name.trim().isEmpty()) return;
                                         sp->engine.channel (ch).name = name.trim();
                                         if (sp->onChanged) sp->onChanged (-1);
                                         sp->rebuild();
                                     });
                    return;
                }
                SafePointer<MatrixPickerPanel> sp (safe);
                Overlay::confirm ("Remover matriz"_t,
                                  "Remover "_t + safe->engine.channel (ch).name + "?"_t,
                                  { "Remover"_t, "Cancelar"_t }, [sp, slot] (int r)
                                  {
                                      if (sp == nullptr || r != 0) return;
                                      sp->engine.removeMatrix (slot);
                                      if (sp->onChanged) sp->onChanged (slot);
                                      sp->rebuild();
                                  });
            });
    }
    void layout()
    {
        const int gap = ModalMetrics::gap;
        const int w = jmax (150, view.getMaximumVisibleWidth() - 8);
        const int cw = cardWidthFor (w);
        const int cols = jmax (1, (w + gap) / (cw + gap));
        const int rows = cards.empty() ? 0 : ((int) cards.size() + cols - 1) / cols;
        const int contentH = rows > 0 ? rows * (ModalMetrics::cardHeight + gap) - gap : 0;
        const int listH = jmax (view.getMaximumVisibleHeight(), contentH + 16);
        const int y0 = jmax (8, (listH - contentH) / 2);
        for (int i = 0; i < (int) cards.size(); ++i)
        {
            const int row = i / cols, col = i % cols;
            const int rowCount = jmin (cols, (int) cards.size() - row * cols);
            const int rowW = rowCount * cw + (rowCount - 1) * gap;
            const int x0 = (w - rowW) / 2;
            cards[(size_t) i]->setBounds (x0 + col * (cw + gap), y0 + row * (ModalMetrics::cardHeight + gap), cw, ModalMetrics::cardHeight);
        }
        list.setSize (w, listH);
    }

    struct CardWithIndex : MatrixCard { using MatrixCard::MatrixCard; int index = 0; };
    Engine& engine;
    std::function<void (int)> onPick;
    std::function<void (int)> onChanged;
    Viewport view;
    Component list;
    std::unique_ptr<TouchScroller> scroller;
    std::vector<std::unique_ptr<CardWithIndex>> cards;
};

void MainComponent::showMatrixSofDialog()
{
    auto panel = std::make_unique<MatrixPickerPanel> (engine,
        [safe = SafePointer<MainComponent> (this)] (int slot)
        {
            if (safe != nullptr) safe->setSofMatrix (slot);
        },
        [safe = SafePointer<MainComponent> (this)] (int removedSlot)
        {
            if (safe == nullptr) return;
            if (removedSlot >= 0)
            {
                if (safe->mixer.sofMatrix == removedSlot) safe->mixer.sofMatrix = -1;
                else if (safe->mixer.sofMatrix > removedSlot) --safe->mixer.sofMatrix;
            }
            safe->rack.changed();
            safe->mixer.updateSize (safe->mixerViewport.getWidth(), safe->mixerViewport.getHeight() - safe->mixerViewport.getScrollBarThickness());
            safe->mixer.repaint();
            if (safe->busBar != nullptr) safe->busBar->repaint();
        });
    auto* raw = panel.get();
    if (auto* o = Overlay::panel ("Matrizes  -  escolha o SOF"_t, std::move (panel),
                                  touchUi() ? 760 : 620, touchUi() ? 560 : 420))
    {
        o->addButton ("Nova matriz"_t, false,
                      [raw, safe = SafePointer<MainComponent> (this)]
                      {
                          const int slot = raw->addMatrix();
                          if (slot < 0) return;
                          if (auto* ov = raw->findParentComponentOfClass<Overlay>()) ov->close();
                          if (safe != nullptr) safe->setSofMatrix (slot);
                      });
        o->addButton ("Fechar"_t, true, {});
    }
}

MainComponent::MainComponent (Engine& e)
    : engine (e), thumbs (e.dataDir.getChildFile ("Stills")), rack (e, thumbs), mixer (e, rack, thumbs)
{
    const auto ui24rSettings = e.dataDir.getChildFile ("ui24r.txt");
    ui24r = std::make_unique<Ui24RClient> (ui24rSettings);
    rack.ui24R = mixer.ui24R = ui24r.get();
    if (ui24rSettings.existsAsFile() && ui24r->savedIp().isNotEmpty())
        ui24r->connectTo (ui24r->savedIp());
    rack.onNeedStill = [this] (const PluginDescription& d) { requestRemoteStill (d); };
   #if ! JUCE_ANDROID
    // A desktop is always exposed for control: a controller can connect at any time, no "permitir" step.
    // A tablet only controls another device and is never controlled, so it never hosts.
    if (! touchUi())
    {
        if (auto* app = JUCEApplication::getInstance())
        {
            const auto args = app->getCommandLineParameters();
            if (! args.contains ("--test-link") && ! args.contains ("--remote-host") && ! args.contains ("--remote-shots"))
                MessageManager::callAsync ([safe = SafePointer<MainComponent> (this)]
                {
                    if (safe == nullptr || safe->link != nullptr) return;
                    safe->link = std::make_unique<RemoteLink> (*safe);
                    safe->link->startHosting();
                });
        }
    }
   #endif
    viewport.setViewedComponent (&rack, false);
    viewport.setScrollBarsShown (true, false);
    if (touchUi())   // the rack scrolls itself (swipes with a glide); the viewport mustn't also drag
        viewport.setScrollOnDragMode (Viewport::ScrollOnDragMode::never);
    viewport.setScrollBarThickness (10);
    addAndMakeVisible (viewport);
    mixerViewport.setViewedComponent (&mixer, false);
    mixerViewport.setScrollBarsShown (false, true, true, true);
    mixerViewport.setScrollBarThickness (12);
    if (touchUi())
        mixerScroller = std::make_unique<TouchScroller> (mixerViewport, true,
            [this] (const MouseEvent& e)
            {
                return ! mixer.dragStartsOnControl (mixer.getLocalPoint (nullptr, e.getScreenPosition()));
            });
    addChildComponent (mixerViewport);
    busBar = std::make_unique<BusBar> (engine, mixer, [this] (int b) { setSofBus (b); },
                                       [this] (int m) { setSofMatrix (m); },
                                       [this] { tracksChanged(); rack.changed(); });
    addChildComponent (*busBar);

    for (auto* b : { &addTracksBtn, &chainsBtn, &audioBtn, &pluginsBtn, &sessionBtn, &routeBtn, &matrixBtn, &recordBtn, &stressBtn, &viewBtn, &tracksFilterBtn, &groupsFilterBtn, &busesFilterBtn, &auxFilterBtn, &allFilterBtn, &viewsBtn, &menuBtn, &muteGroupsBtn, &matricesBtn, &paflBtn, &statusBtn, &gainBtn })
    {
        addAndMakeVisible (b);
        // open on the press, not on the release: a release-triggered button only starts working once the
        // button comes back up, so every click carries the time the finger stays down (150 ms or so) --
        // the rack's own clicks have always answered on the press, which is why they felt instant
        b->setTriggeredOnMouseDown (true);
    }
    recordBtn.onClick = [this] { showRecorder(); };
    stressBtn.onClick = [this] { stressButton(); };
    remoteBtn.onClick = [this] { showRemote(); };
    // Android/touch: the top bar is just this gear; it opens every action
    gearBtn = std::make_unique<ShapeButton> ("gear", text, text, amber);
    {
        Path gear;
        const float cx = 16.0f, cy = 16.0f, outer = 14.0f, inner = 10.5f;
        for (int i = 0; i < 32; ++i)
        {
            const float a = MathConstants<float>::twoPi * (float) i / 32.0f;
            const float rad = i % 4 < 2 ? outer : inner;
            const float px = cx + std::cos (a) * rad, py = cy + std::sin (a) * rad;
            if (i == 0) gear.startNewSubPath (px, py);
            else gear.lineTo (px, py);
        }
        gear.closeSubPath();
        Path hole;
        hole.addEllipse (cx - 4.5f, cy - 4.5f, 9.0f, 9.0f);
        gear.addPath (hole);
        gear.setUsingNonZeroWinding (false);
        gearBtn->setShape (gear, true, true, true);
    }
    gearBtn->onClick = [this] { showPhoneMenu(); };
    addChildComponent (*gearBtn);
    gearBtn->setVisible (touchUi());
    // blinking green console: lit while a UI24R is connected; click opens the console panel
    consoleLed = std::make_unique<ShapeButton> ("UI24R", Colours::lightgreen, Colours::lightgreen, Colours::lightgreen);
    {
        Path console;
        console.addRoundedRectangle (2.0f, 5.0f, 22.0f, 16.0f, 2.0f);
        for (int i = 0; i < 4; ++i) console.addRectangle (5.0f + i * 5.0f, 8.0f, 2.0f, 6.0f);
        console.setUsingNonZeroWinding (false);
        consoleLed->setShape (console, true, true, true);
    }
    consoleLed->onClick = [this] { showUi24R(); };
    consoleLed->setTooltip ("Console UI24R conectado"_t);
    addChildComponent (*consoleLed);
    consoleLed->setVisible (false);
    gainBtn.setClickingTogglesState (false);
    gainBtn.setColour (TextButton::buttonOnColourId, Colours::lightgreen.darker (0.25f));
    gainBtn.setTooltip ("Ganho dos pré-amplificadores do console no fader. Clique para entrar/sair."_t);
    gainBtn.onClick = [this]
    {
        if (ui24r != nullptr && ui24r->isConnected())
            setGainMode (! gainMode);
    };
    gainBtn.setVisible (false);
    remoteBtn.setTooltip ("Controle remoto: controlar outro aparelho com o LiveRig, ou ser controlado"_t);
    addAndMakeVisible (remoteBtn);   // PC and Android: a PC is controlled from a tablet, a tablet controls
    stressBtn.setTooltip ("Teste de carga: quantos plugins este aparelho aguenta com o buffer atual"_t);
    recordBtn.setTooltip ("Gravar as entradas, uma faixa por entrada"_t);
    menuBtn.onClick = [this] { showPhoneMenu(); };
    muteGroupsBtn.onClick = [this] { showMuteGroupsMenu(); };
    matricesBtn.setClickingTogglesState (false);
    matricesBtn.setColour (TextButton::buttonOnColourId, blue.darker (0.3f));
    matricesBtn.setTooltip ("Matrizes: mostra as matrizes na barra de SOF. Clique de novo para voltar."_t);
    matricesBtn.onClick = [this]
    {
        if (mixer.matrixSofBar)
        {
            mixer.matrixSofBar = false;
            matricesBtn.setToggleState (false, dontSendNotification);
            setSofBus (-1);
            setMixerFilter (true, true, true, true);   // back to the normal mixer view
        }
        else
        {
            mixer.matrixSofBar = true;
            matricesBtn.setToggleState (true, dontSendNotification);
            showMixer (true);
            if (engine.numMatrices() > 0)
                setSofMatrix (mixer.sofMatrix >= 0 ? mixer.sofMatrix : 0);
            else
            {
                mixer.sofBus = -1;
                mixer.sofMatrix = -1;
                setMixerFilter (false, false, true, false);
                mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
                resized();
                mixer.repaint();
                if (busBar != nullptr) busBar->repaint();
            }
        }
    };
    paflBtn.setTooltip ("Limpa todos os PAFL. Sem PAFL, a saída PAFL recebe o Main LR."_t);
    paflBtn.onClick = [this]
    {
        engine.clearPafl();
        mixer.repaint();
        repaint();
    };
    statusBtn.setTooltip ("Carregando informacoes..."_t);
    statusBtn.onClick = [this] { showAbout(); };
    // one Rack/Mixer button: its label is the view it switches to, and its width is fixed to "Mixer"
    viewBtn.setClickingTogglesState (false);
    viewBtn.setTooltip ("Alterna entre o Rack e o Mixer"_t);
    viewBtn.onClick = [this] { showMixer (! mixerShown); };
    viewsBtn.setClickingTogglesState (false);
    viewsBtn.setColour (TextButton::buttonOnColourId, blue.darker (0.2f));
    viewsBtn.setTooltip ("Views: mostre só as faixas de uma view. Segure numa view para escolher as faixas."_t);
    viewsBtn.onClick = [this] { showViewsPanel(); };
    for (auto* b : { &tracksFilterBtn, &groupsFilterBtn, &busesFilterBtn, &auxFilterBtn, &allFilterBtn })
    {
        b->setClickingTogglesState (false);   // one filter at a time, chosen below
        b->setColour (TextButton::buttonOnColourId, blue.darker (0.2f));
    }
    tracksFilterBtn.onClick  = [this] { setMixerFilter (true, false, false, false); };
    groupsFilterBtn.onClick  = [this] { setMixerFilter (false, true, false, false); };
    busesFilterBtn.onClick   = [this] { setMixerFilter (false, false, true, false); };
    auxFilterBtn.onClick     = [this] { setMixerFilter (false, false, false, true); };
    allFilterBtn.onClick     = [this] { setMixerFilter (true, true, true, true); };
    setMixerFilter (true, true, true, true);
    audioBtn.onClick = [this] { showAudioSettings(); };
    pluginsBtn.onClick = [this] { showPluginManager(); };
    sessionBtn.onClick = [this] { showSessionMenu(); };
    routeBtn.onClick = [this] { autoRoute(); };
    matrixBtn.onClick = [this] { showMatrix(); };
    addTracksBtn.onClick = [this] { rack.addTracksPrompt(); };
    chainsBtn.onClick = [this] { rack.showChains (-1); };
    rack.onNeedPlugins = [this] { openPluginManager (true); };
    rack.openRemote = [this] (int ch, int slot) { return openRemotePluginWindow (ch, slot); };
    rack.onPluginRemoving = [this] (int ch, int slot) { if (link != nullptr) link->releaseGui (ch, slot, "O plugin foi trocado ou removido no PC."_t); };
    rack.onOpeningHere = [this] (int ch, int slot) { if (link != nullptr) link->releaseGui (ch, slot, "O plugin foi aberto na tela do PC."_t); };
    rack.onChanged = [this]
    {
        if (matrix != nullptr) matrix->refresh();
        if (mixerShown) mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
        if (busBar != nullptr) busBar->repaint();
    };
    // selection, mute, bypass: a light change, only those tracks' strips change, no relayout anywhere
    rack.onSelectionChanged = [this] (const std::vector<int>& chans) { if (mixerShown) mixer.repaintChannels (chans); };
    rack.onChannelsChanged = [this] (const std::vector<int>& chans) { if (mixerShown) mixer.repaintChannels (chans); };


    PropertiesFile::Options o;
    o.applicationName = "scan";
    o.filenameSuffix = ".settings";
    o.folderName = engine.dataDir.getFullPathName();
    scanProps = std::make_unique<PropertiesFile> (engine.dataDir.getChildFile ("scan.settings"), o);

    engine.knownPlugins.addChangeListener (this);
    engine.deviceManager.addChangeListener (this);
    setWantsKeyboardFocus (true);
    Overlay::setHost (this);
    // the rig was restored from last.liverig: restore the session name too, when that file still exists
    const File lastSession (engine.dataDir.getChildFile ("session.txt").loadFileAsString().trim());
    if (lastSession.existsAsFile() && engine.dataDir.getChildFile ("last.liverig").existsAsFile())
        sessionFile = lastSession;
    MessageManager::callAsync ([safe = SafePointer<MainComponent> (this)]
    {
        // read at execution time: --session may have opened a different file during initialise
        if (safe != nullptr) safe->setSessionFile (safe->sessionFile);
    });
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    engine.knownPlugins.removeChangeListener (this);
    engine.deviceManager.removeChangeListener (this);
}

void MainComponent::paint (Graphics& g)
{
    const int top = safe.getTop();
    g.fillAll (bg);
    if (touchUi())   // Android/touch: a real top bar with the logo, the gear, mute groups and mixer filters
    {
        g.setColour (bar);
        g.fillRect (0, 0, getWidth(), top + 36);
        g.setColour (border);
        g.fillRect (0, top + 35, getWidth(), 1);
        g.setColour (blue);
        g.setFont (FontOptions (17.0f, Font::bold));
        g.drawText ("LIVERIG", 14, top, 92, 36, Justification::centredLeft, false);
        if (fineFaderMode())
        {
            g.setColour (fineBlinkOn ? amber : dim);
            g.setFont (FontOptions (11.0f, Font::bold));
            g.drawText ("FINE MODE", muteGroupsBtn.getX() - 92, top, 84, 36, Justification::centredRight, false);
        }
        return;
    }
    g.setColour (bar);
    g.fillRect (0, 0, getWidth(), top + 46);   // Android: the status bar's strip in the bar's colour too
    g.setColour (border);
    g.fillRect (0, top + 45, getWidth(), 1);
    g.setColour (blue);
    g.setFont (FontOptions (20.0f, Font::bold));
    g.drawText ("LIVERIG", 14, top, 110, 46, Justification::centredLeft, false);
    const int badgeW = remoteNote.isNotEmpty() ? 88 : 0;
    const int badgeX = getWidth() - 14 - 28 - 8 - badgeW;   // left of the i button
    const int fineW = fineFaderMode() ? 82 : 0;
    const int fineRight = badgeX - (badgeW > 0 ? 10 : 0);
    if (fineW > 0)
    {
        g.setColour (fineBlinkOn ? amber : dim);
        g.setFont (FontOptions (11.0f, Font::bold));
        g.drawText ("FINE MODE", fineRight - fineW, top, fineW, 46, Justification::centredRight, false);
    }
    if (badgeW > 0)   // this device is being controlled: the window stays usable, this just blinks
    {
        const auto b = Rectangle<int> (badgeX, top + 9, badgeW, 28).toFloat();
        g.setColour (remoteBlinkOn ? Palette::red : Palette::red.withAlpha (0.25f));
        g.fillRoundedRectangle (b, 6.0f);
        g.setColour (remoteBlinkOn ? Colours::white : Palette::dim);
        g.setFont (FontOptions (12.0f, Font::bold));
        g.drawText ("REMOTE", b, Justification::centred, false);
    }
}

// Android draws the app under its status and navigation bars: the room they take, from the display's safe area
void MainComponent::updateSafeArea()
{
    BorderSize<int> insets;
   #if JUCE_ANDROID
    if (auto* d = Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds()))
        insets = BorderSize<int> (d->safeAreaInsets.getTop(), 0, d->safeAreaInsets.getBottom(), 0);
   #endif
    if (insets == safe) return;
    safe = insets;
    Overlay::setSafeInsets (safe);
    for (auto* c : getChildren())   // dialogs already open follow
        if (dynamic_cast<Overlay*> (c) != nullptr) c->setBounds (Overlay::hostArea());
    resized();
    repaint();
}

void MainComponent::resized()
{
    const bool touch = touchUi();
    const bool roomyTouch = touch && getWidth() >= 900 && getHeight() >= 560;
    rack.visibleSlots = touch ? (roomyTouch ? 8 : 5) : 10;
    mixer.visiblePills = touch ? 1 : 10;   // touch: a single insert row, the rest of every list opens in a modal
    const int topH = touch ? 36 : 46;
    if (touch)
    {
        // Android/touch: one top bar with the gear, the mute groups, Rack/Mixer, Views and the mixer filters
        for (auto* b : { &addTracksBtn, &chainsBtn, &audioBtn, &pluginsBtn, &sessionBtn, &routeBtn, &matrixBtn,
                         &recordBtn, &stressBtn, &remoteBtn, &menuBtn, &statusBtn })
            b->setVisible (false);
        const int y = safe.getTop() + 4;
        const int gearX = getWidth() - safe.getRight() - 36;
        if (gearBtn != nullptr)
        {
            gearBtn->setVisible (true);
            gearBtn->setBounds (gearX, y, 32, 28);
        }
        const int paflW = jmax (56, paflBtn.getBestWidthForHeight (28));
        paflBtn.setBounds (gearX - 8 - paflW, y, paflW, 28);   // far right, next to the gear
        paflBtn.setVisible (engine.anyPafl());
        muteGroupsBtn.setVisible (true);
        muteGroupsBtn.setBounds (paflBtn.getX() - 8 - 104, y, 104, 28);
        int fx = 108;
        const int viewW = jmax (64, mixerBtn.getBestWidthForHeight (28));
        viewBtn.setVisible (true);
        viewBtn.setBounds (fx, y, viewW, 28); fx += viewW + 4;
        for (auto* b : { &tracksFilterBtn, &groupsFilterBtn, &busesFilterBtn, &auxFilterBtn, &allFilterBtn })
            b->setVisible (mixerShown);
        if (mixerShown)
        {
            tracksFilterBtn.setBounds (fx, y, 64, 28); fx += 68;
            busesFilterBtn.setBounds (fx, y, 72, 28); fx += 76;
            groupsFilterBtn.setBounds (fx, y, 64, 28); fx += 68;
            auxFilterBtn.setBounds (fx, y, 48, 28); fx += 52;
            allFilterBtn.setBounds (fx, y, 52, 28); fx += 56;
        }
        viewsBtn.setVisible (true);
        viewsBtn.setBounds (fx, y, jmax (64, viewsBtn.getBestWidthForHeight (28)), 28);
        fx += jmax (64, viewsBtn.getBestWidthForHeight (28)) + 6;
        matricesBtn.setVisible (true);
        matricesBtn.setBounds (fx, y, jmax (80, matricesBtn.getBestWidthForHeight (28)), 28);
        fx += jmax (80, matricesBtn.getBestWidthForHeight (28)) + 6;
        if (gainBtn.isVisible())
        {
            consoleLed->setBounds (fx, y, 26, 28); fx += 30;
            gainBtn.setBounds (fx, y, 64, 28); fx += 70;
        }
    }
    else
    {
        if (gearBtn != nullptr) gearBtn->setVisible (false);
        muteGroupsBtn.setVisible (true);
        const int y = safe.getTop() + 9;   // the top bar's buttons (under the status bar on Android)
        int x = 128;
        // one Menu for everything (PC and phone): the bar keeps Menu, Gravar, Rack/Mixer and i, the status gets the rest
        constexpr bool compactBar = true;
        for (auto [b, w] : { std::pair<TextButton*, int> { &addTracksBtn, 132 }, { &chainsBtn, 74 }, { &audioBtn, 64 }, { &pluginsBtn, 70 },
                             { &sessionBtn, 76 }, { &routeBtn, 86 }, { &matrixBtn, 66 } })
        {
            b->setVisible (! compactBar);
            if (compactBar)
                continue;
            const int width = jmax (w, b->getBestWidthForHeight (28));   // never narrower than its label
            b->setBounds (x, y, width, 28);
            x += width + 6;
        }
        menuBtn.setVisible (compactBar);
        if (compactBar)
        {
            const int mw = jmax (80, menuBtn.getBestWidthForHeight (28));
            menuBtn.setBounds (x, y, mw, 28);
            x += mw + 6;
            sessionBtn.setVisible (false);   // session lives in the Menu now, not on the bar
        }
        recordBtn.setVisible (! compactBar);
        stressBtn.setVisible (! compactBar);
        remoteBtn.setVisible (! compactBar);
        // one Rack/Mixer toggle on every platform, with a fixed "Mixer"-sized width
        const int viewW = jmax (64, mixerBtn.getBestWidthForHeight (28));
        viewBtn.setVisible (true);
        viewBtn.setBounds (x, y, viewW, 28);
        int fx = x + viewW + 6;
        for (auto* b : { &tracksFilterBtn, &groupsFilterBtn, &busesFilterBtn, &auxFilterBtn, &allFilterBtn }) b->setVisible (mixerShown);
        if (mixerShown)
        {
            tracksFilterBtn.setBounds (fx, y, 64, 28); fx += 70;
            busesFilterBtn.setBounds (fx, y, 76, 28); fx += 82;
            groupsFilterBtn.setBounds (fx, y, 64, 28); fx += 70;
            auxFilterBtn.setBounds (fx, y, 48, 28); fx += 54;
            allFilterBtn.setBounds (fx, y, 56, 28); fx += 62;
        }
        viewsBtn.setVisible (true);
        viewsBtn.setBounds (fx, y, jmax (64, viewsBtn.getBestWidthForHeight (28)), 28);
        fx += jmax (64, viewsBtn.getBestWidthForHeight (28)) + 6;
        matricesBtn.setVisible (true);
        matricesBtn.setBounds (fx, y, jmax (80, matricesBtn.getBestWidthForHeight (28)), 28);
        fx += jmax (80, matricesBtn.getBestWidthForHeight (28)) + 6;
        if (gainBtn.isVisible())
        {
            consoleLed->setBounds (fx, y, 26, 28); fx += 30;
            gainBtn.setBounds (fx, y, 64, 28); fx += 70;
        }
        muteGroupsBtn.setBounds (fx, y, 104, 28);
        const int paflW = jmax (56, paflBtn.getBestWidthForHeight (28));
        paflBtn.setBounds (muteGroupsBtn.getRight() + 6, y, paflW, 28);
        paflBtn.setVisible (engine.anyPafl());
        statusBtn.setVisible (true);
        statusBtn.setBounds (getWidth() - 14 - 28, y, 28, 28);   // right-most corner
    }
    viewport.setBounds (getLocalBounds().withTrimmedTop (safe.getTop() + topH).withTrimmedBottom (safe.getBottom()));
    auto mixerArea = viewport.getBounds();
    if (mixerShown)
    {
        if (busBar != nullptr)
        {
            const bool showBus = ! gainMode;
            busBar->setVisible (showBus);
            if (showBus) busBar->setBounds (mixerArea.removeFromTop (touchUi() ? 36 : busBarHeight));
        }
        mixerViewport.setBounds (mixerArea);
    }
    else
    {
        if (busBar != nullptr) busBar->setVisible (false);
        mixerViewport.setBounds (viewport.getBounds());
    }
    mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    rack.setScale ((float) (viewport.getWidth() - viewport.getScrollBarThickness()) / (float) rack.contentWidth());
    rack.updateSize();
}

// the session items, as a submenu of the Menu (and on their own, below)
PopupMenu MainComponent::buildSessionMenu (StringArray& recent)
{
    recent.clear();
    recent.addLines (engine.dataDir.getChildFile ("recent.txt").loadFileAsString());
    recent.removeEmptyStrings();

    PopupMenu m, recentMenu;
    m.addSectionHeader (sessionFile == File() ? String ("Sessão sem título"_t) : sessionFile.getFileNameWithoutExtension());
    m.addItem (51, "Nova sessão"_t, true, false);
    m.addItem (52, "Abrir..."_t);
    for (int i = 0; i < recent.size(); ++i)
        recentMenu.addItem (500 + i, File (recent[i]).getFileNameWithoutExtension(), File (recent[i]).existsAsFile(),
                            File (recent[i]) == sessionFile);
    m.addSubMenu ("Abrir recente"_t, recentMenu, ! recent.isEmpty());
    m.addSeparator();
    m.addItem (53, "Salvar"_t + String (sessionFile == File() ? "..." : ""));
    m.addItem (54, "Salvar como..."_t);
    m.addSeparator();
    m.addItem (55, "Mostrar pasta de sessões"_t);
    PopupMenu templatesMenu;
    const auto tfs = templatesFolder (engine).findChildFiles (File::findFiles, false, "*.liverig");
    for (int i = 0; i < tfs.size(); ++i)
        templatesMenu.addItem (600 + i, tfs.getReference (i).getFileNameWithoutExtension());
    m.addSeparator();
    m.addItem (57, "Salvar sessão como modelo"_t);
    m.addSubMenu ("Novo a partir de modelo"_t, templatesMenu, ! tfs.isEmpty());
    m.addItem (58, "Mostrar pasta de modelos"_t);
    return m;
}

void MainComponent::handleSessionChoice (int r, const StringArray& recent)
{
    if (r == 51) confirmDiscard ([this] { newSession(); });
    if (r == 52) confirmDiscard ([this] { openSessionDialog(); });
    if (r >= 500 && r - 500 < recent.size())
    {
        const File f (recent[r - 500]);
        confirmDiscard ([this, f] { openSession (f); });
    }
    if (r == 53) saveSession ({});
    if (r == 54) saveSessionAs ({});
    if (r == 55) { sessionsFolder (engine).createDirectory(); sessionsFolder (engine).startAsProcess(); }
    if (r == 57)   // the current rig as a template
    {
        templatesFolder (engine).createDirectory();
        const auto base = sessionFile != File() ? sessionFile.getFileNameWithoutExtension() : String ("Modelo"_t);
        auto f = templatesFolder (engine).getChildFile (base + " (modelo).liverig");
        for (int n = 2; f.existsAsFile(); ++n)
            f = templatesFolder (engine).getChildFile (base + " (modelo " + String (n) + ").liverig");
        if (engine.saveRig()->writeTo (f))
            Overlay::message ("Modelo salvo"_t, f.getFileNameWithoutExtension() + "\n" + f.getParentDirectory().getFullPathName());
        else
            Overlay::message ("Falha ao salvar o modelo"_t, f.getFullPathName());
    }
    if (r == 58) { templatesFolder (engine).createDirectory(); templatesFolder (engine).startAsProcess(); }
    if (r >= 600)
    {
        const auto tfs = templatesFolder (engine).findChildFiles (File::findFiles, false, "*.liverig");
        if (const int i = r - 600; i >= 0 && i < tfs.size())
        {
            const File f (tfs.getReference (i));
            confirmDiscard ([this, f] { openSession (f); setSessionFile ({}); });
        }
    }
}

//==============================================================================
// Custom views: a top-bar panel lists them (tap: show it, hold: edit its tracks), and the
// editor is a modal of compact insert-like cards grouped by type.
namespace
{
class ViewRow : public Component, private Timer
{
public:
    ViewRow (Engine& e, int v)
        : engine (e), index (v)
    {
        setInterceptsMouseClicks (true, false);
    }
    std::function<void()> onPick, onEdit, onRelease;
    void paint (Graphics& g) override
    {
        auto& v = engine.view (index);
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        auto bg = active ? Palette::blue.darker (0.2f) : Palette::cardDim;
        if (isMouseButtonDown()) bg = bg.darker (0.12f);
        else if (isMouseOver()) bg = bg.brighter (0.07f);
        g.setColour (bg);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour ((active ? Palette::blue : bg.darker (0.22f)).withAlpha (0.9f));
        g.drawRoundedRectangle (r, 6.0f, 1.0f);
        g.setColour (Palette::text);
        g.setFont (FontOptions (ModalMetrics::fontSize, Font::bold));
        g.drawFittedText (v.name, getLocalBounds().reduced (8), Justification::centred, 1, 0.75f);
    }
    bool active = false;
    void mouseDown (const MouseEvent&) override
    {
        longFired = dragged = false;
        startTimer (450);
        repaint();
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.getDistanceFromDragStart() > 8) { dragged = true; stopTimer(); }
    }
    void mouseUp (const MouseEvent& e) override
    {
        stopTimer();
        if (! longFired && ! dragged && getLocalBounds().contains (e.getPosition()))
        {
            auto pick = onPick;
            if (onRelease != nullptr) onRelease();   // hide the modal first: the view applies after it is gone
            if (pick != nullptr) MessageManager::callAsync ([pick] { pick(); });
        }
        dragged = false;
        repaint();
    }
    void mouseExit (const MouseEvent&) override { stopTimer(); repaint(); }
private:
    void timerCallback() override
    {
        stopTimer();
        longFired = true;
        if (onEdit != nullptr) onEdit();
    }
    Engine& engine;
    int index;
    bool longFired = false, dragged = false;
};

// the "+" view card: the same dashed add-slot look as an empty insert card, at the view-card size
class AddViewCard : public Component
{
public:
    std::function<void()> onClick;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (Palette::cardDim.withAlpha (0.55f));
        g.fillRoundedRectangle (r, 6.0f);
        Path outline;
        outline.addRoundedRectangle (r.reduced (1.0f), 6.0f);
        const float dash[] = { 6.0f, 5.0f };
        PathStrokeType (1.2f).createDashedStroke (outline, outline, dash, 2);
        g.setColour (Palette::blue.withAlpha (0.7f));
        g.fillPath (outline);
        g.setColour (Palette::blue);
        g.setFont (FontOptions (jmin (34.0f, (float) getHeight() * 0.55f)));
        g.drawText ("+", getLocalBounds(), Justification::centred, false);
    }
    void mouseUp (const MouseEvent& e) override
    {
        if (getLocalBounds().contains (e.getPosition()) && onClick) onClick();
    }
};

class ViewsPanel : public Component
{
public:
    ViewsPanel (Engine& e, std::function<void (int)> pick, std::function<void (int)> edit, std::function<void()> add)
        : engine (e), onPick (std::move (pick)), onEdit (std::move (edit)), onAdd (std::move (add))
    {
        for (int i = 0; i < engine.numViews(); ++i)
        {
            auto row = std::make_unique<ViewRow> (engine, i);
            auto* raw = row.get();
            raw->onPick = [this, i] { if (onPick) onPick (i); };   // the view applies on the press
            raw->onRelease = [this] { closeSelf(); };
            raw->onEdit = [this, i] { closeSelf(); if (onEdit) onEdit (i); };
            addAndMakeVisible (*row);
            rows.push_back (std::move (row));
        }
        addCard = std::make_unique<AddViewCard>();
        addCard->onClick = [this] { closeSelf(); if (onAdd) onAdd(); };
        addAndMakeVisible (*addCard);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (14, 10);
        // the same card grid as the other binders: one width from the widest name, six per row at most
        const Font cardFont { FontOptions (ModalMetrics::fontSize, Font::bold) };
        int widest = 0;
        for (int i = 0; i < engine.numViews(); ++i)
            widest = jmax (widest, (int) GlyphArrangement::getStringWidth (cardFont, engine.view (i).name) + 24);
        const int cw = fixedCardWidth (widest, r.getWidth());
        const int cols = jmax (1, (r.getWidth() + ModalMetrics::gap) / (cw + ModalMetrics::gap));
        const int total = (int) rows.size() + (addCard != nullptr ? 1 : 0);
        for (int i = 0; i < total; ++i)
        {
            const int row = i / cols, col = i % cols;
            const int rowCount = jmin (cols, total - row * cols);
            const int rowW = rowCount * cw + (rowCount - 1) * ModalMetrics::gap;
            const int x0 = r.getX() + (r.getWidth() - rowW) / 2;
            auto bounds = Rectangle<int> (x0 + col * (cw + ModalMetrics::gap),
                                          r.getY() + row * (ModalMetrics::cardHeight + ModalMetrics::gap),
                                          cw, ModalMetrics::cardHeight);
            if (i < (int) rows.size()) rows[(size_t) i]->setBounds (bounds);
            else if (addCard != nullptr) addCard->setBounds (bounds);
        }
    }
    void setActive (int v) { for (int i = 0; i < (int) rows.size(); ++i) rows[(size_t) i]->active = i == v; repaint(); }
private:
    void closeSelf()
    {
        if (auto* o = findParentComponentOfClass<Overlay>()) o->close();
    }
    Engine& engine;
    std::function<void (int)> onPick, onEdit;
    std::function<void()> onAdd;
    std::vector<std::unique_ptr<ViewRow>> rows;
    std::unique_ptr<AddViewCard> addCard;
};

class AddItemsPanel : public Component, public FitsContent
{
public:
    using Item = std::pair<int, int>;   // quantity, kind (tracks, bus, group, mute group, aux)
    AddItemsPanel()
    {
        quantityLabel.setText ("Quantidade"_t, dontSendNotification);
        typeLabel.setText ("Tipo"_t, dontSendNotification);
        for (auto* label : { &quantityLabel, &typeLabel })
        {
            label->setColour (Label::textColourId, dim);
            label->setFont (FontOptions (12.0f, Font::bold));
            addAndMakeVisible (*label);
        }
        appendRow (1, 1);
        addButton.setTriggeredOnMouseDown (true);
        addButton.setColour (TextButton::buttonColourId, blue.darker (0.2f));
        addButton.onClick = [this]
        {
            std::vector<Item> items;
            for (auto& row : rows)
                items.emplace_back (jlimit (1, 999, row->quantity.getText().getIntValue()), row->type.getSelectedId());
            if (onAdd) onAdd (items);
            if (auto* o = findParentComponentOfClass<Overlay>()) o->close();
        };
        addAndMakeVisible (addButton);
    }

    std::function<void (const std::vector<Item>&)> onAdd;

    int preferredWidth() override { return 560; }
    int heightForWidth (int) override { return 90 + (int) rows.size() * (ModalMetrics::cardHeight + 8); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 6);
        auto header = r.removeFromTop (24);
        quantityLabel.setBounds (header.removeFromLeft (142));
        header.removeFromLeft (8);
        typeLabel.setBounds (header.removeFromLeft (jmax (100, header.getWidth() - 42)));
        header.removeFromLeft (4);
        plusLabel.setBounds (header);
        int y = r.getY();
        const int h = ModalMetrics::cardHeight;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            auto& row = *rows[i];
            row.quantity.setBounds (r.getX(), y, 142, h);
            row.type.setBounds (r.getX() + 150, y, r.getWidth() - 242, h);   // stops before the X and + keys
            row.plus.setBounds (r.getRight() - 42, y, 42, h);
            row.remove.setBounds (r.getRight() - 88, y, 40, h);
            row.remove.setEnabled (rows.size() > 1);
            y += h + 8;
        }
        addButton.setBounds (r.withY (y + 6).withHeight (ModalMetrics::buttonHeight)
                              .removeFromRight (fittedButtonWidth (addButton)));
    }

private:
    struct Row
    {
        CentredTextEditor quantity;
        ComboBox type;
        TextButton plus { "+" }, remove { "X" };
    };

    void appendRow (int quantity, int type)
    {
        if (rows.size() >= 8) return;
        auto row = std::make_unique<Row>();
        row->quantity.setInputRestrictions (3, "0123456789");   // integers only
        row->quantity.setText (String (jlimit (1, 999, quantity)), false);
        row->quantity.setJustification (Justification::centred);
        row->quantity.setFont (FontOptions (16.0f));
        row->quantity.setSelectAllWhenFocused (true);
        row->quantity.setColour (TextEditor::backgroundColourId, card);
        row->quantity.setColour (TextEditor::textColourId, Palette::text);
        row->quantity.setColour (TextEditor::outlineColourId, Palette::border);
        row->quantity.setColour (TextEditor::focusedOutlineColourId, Palette::blue);
        row->quantity.setColour (TextEditor::highlightColourId, Palette::blue.withAlpha (0.35f));
        row->quantity.setColour (CaretComponent::caretColourId, Palette::text);
        row->type.addItem ("Faixas"_t, 1);
        row->type.addItem ("Buses"_t, 2);
        row->type.addItem ("Grupos"_t, 3);
        row->type.addItem ("Grupos de mute"_t, 4);
        row->type.addItem ("Aux"_t, 5);
        row->type.addItem ("Matrizes"_t, 6);
        row->type.setSelectedId (jlimit (1, 6, type), dontSendNotification);
        row->plus.setTriggeredOnMouseDown (true);
        row->plus.setColour (TextButton::buttonColourId, card);
        row->plus.setTooltip ("Adicionar outra linha com os mesmos valores"_t);
        row->plus.onClick = [this, raw = row.get()]
        {
            appendRow (raw->quantity.getText().getIntValue(), raw->type.getSelectedId());
            resized();
            if (auto* o = findParentComponentOfClass<Overlay>()) { o->resized(); o->repaint(); }
        };
        row->remove.setTriggeredOnMouseDown (true);
        row->remove.setColour (TextButton::buttonColourId, card);
        row->remove.setTooltip ("Remover esta linha"_t);
        row->remove.onClick = [this, raw = row.get()]
        {
            if (rows.size() <= 1) return;
            rows.erase (std::remove_if (rows.begin(), rows.end(), [raw] (const auto& p) { return p.get() == raw; }), rows.end());
            rebuildChildren();
            resized();
            if (auto* o = findParentComponentOfClass<Overlay>()) { o->resized(); o->repaint(); }
        };
        addAndMakeVisible (row->quantity);
        addAndMakeVisible (row->type);
        addAndMakeVisible (row->plus);
        addAndMakeVisible (row->remove);
        rows.push_back (std::move (row));
    }

    void rebuildChildren()
    {
        removeAllChildren();
        addAndMakeVisible (quantityLabel);
        addAndMakeVisible (typeLabel);
        addAndMakeVisible (plusLabel);
        for (auto& row : rows)
        {
            addAndMakeVisible (row->quantity);
            addAndMakeVisible (row->type);
            addAndMakeVisible (row->plus);
            addAndMakeVisible (row->remove);
        }
        addAndMakeVisible (addButton);
    }

    Label quantityLabel, typeLabel, plusLabel { {}, "+" };
    TextButton addButton { "Adicionar"_t };
    std::vector<std::unique_ptr<Row>> rows;
};

class ViewCard : public Button
{
public:
    ViewCard() : Button ({}) { setWantsKeyboardFocus (false); }
    void paintButton (Graphics& g, bool over, bool down) override
    {
        const bool on = getToggleState();
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (on ? Palette::blue.darker (0.25f)
                        : (over || down ? Palette::card.brighter (0.08f) : Palette::cardDim));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (on ? Palette::blue : Palette::border);
        g.drawRoundedRectangle (r, 4.0f, 1.0f);
        g.setColour (on ? Colours::white : Palette::text);
        g.setFont (FontOptions (ModalMetrics::fontSize, Font::bold));
        g.drawFittedText (getButtonText(), getLocalBounds().reduced (4), Justification::centred, 1, 0.75f);
    }
};

class ViewGrid : public Component
{
public:
    ViewGrid (Engine& e, int v, int cardHeight, std::function<void()> changed)
        : engine (e), viewIndex (v), cardH (cardHeight), onChanged (std::move (changed)) { rebuild(); }
    void rebuild()
    {
        sections.clear();
        Section tracks { "Tracks" };
        for (int r = 0; r < engine.visibleChannels; ++r)
            tracks.cards.push_back ({ 0, engine.order[(size_t) r], {} });
        sections.push_back (std::move (tracks));
        if (engine.numBuses() > 0)
        {
            Section buses { "Masters" };
            for (int b = 0; b < engine.numBuses(); ++b)
                buses.cards.push_back ({ 2, b, {} });
            sections.push_back (std::move (buses));
        }
        if (engine.numGroups() > 0)
        {
            Section groups { "Groups" };
            for (int g = 0; g < engine.numGroups(); ++g)
                groups.cards.push_back ({ 1, g, {} });
            sections.push_back (std::move (groups));
        }
    }
    void layout (int width)
    {
        const int gap = ModalMetrics::gap, headH = 26;
        const float modalFontSize = ModalMetrics::fontSize;
        const Font cardFont { FontOptions (modalFontSize) };
        int widest = 0;
        for (auto& s : sections)
            for (auto& c : s.cards)
                widest = jmax (widest, (int) GlyphArrangement::getStringWidth (cardFont, cardText (c)) + 24);
        const int cardW = fixedCardWidth (widest, width);   // one width for every card, six per row at most
        const int cols = jmax (2, (width + gap) / (cardW + gap));
        int y = 2;
        for (auto& s : sections)
        {
            s.header = { 2, y, width - 4, headH };
            y += headH;
            int col = 0;
            for (auto& c : s.cards)
            {
                c.r = { 2 + col * (cardW + gap), y, cardW, cardH };
                if (++col == cols) { col = 0; y += cardH + gap; }
            }
            if (col != 0) y += cardH + gap;
            y += 8;
        }
        setSize (width, y + 4);
    }
    void paint (Graphics& g) override
    {
        for (auto& s : sections)
        {
            g.setColour (Palette::dim);
            g.setFont (FontOptions (11.0f, Font::bold));
            g.drawText (s.title.toUpperCase(), s.header, Justification::centredLeft, false);
            for (auto& c : s.cards)
            {
                if (! c.r.isEmpty()) paintCard (g, c);
            }
        }
    }
    void mouseUp (const MouseEvent&) override { pressCard = false; }
    void mouseDown (const MouseEvent& e) override
    {
        pressCard = false;
        if (e.getNumberOfClicks() > 1)   // a quick second click must not undo the first
            return;
        if (auto* c = cardAt (e.getPosition()))
        {
            pressKind = c->kind;
            pressIndex = c->index;
            pressWasOn = engine.viewHas (viewIndex, pressKind, pressIndex);
            pressCard = true;
            engine.toggleViewItem (viewIndex, pressKind, pressIndex);   // on the press, not the release
            if (onChanged) onChanged();
            repaint();
        }
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (pressCard && (std::abs (e.getDistanceFromDragStartY()) > 10 || e.getDistanceFromDragStart() > 16))
        {
            // a scroll, not a tap: put the card back and let the viewport move
            if (engine.viewHas (viewIndex, pressKind, pressIndex) != pressWasOn)
            {
                engine.toggleViewItem (viewIndex, pressKind, pressIndex);
                if (onChanged) onChanged();
                repaint();
            }
            pressCard = false;
        }
    }
private:
    struct Card { int kind, index; Rectangle<int> r; };
    struct Section { String title; std::vector<Card> cards; Rectangle<int> header; };
    Card* cardAt (juce::Point<int> p)
    {
        for (auto& s : sections)
            for (auto& c : s.cards)
                if (c.r.contains (p)) return &c;
        return nullptr;
    }
    String cardText (const Card& c) const
    {
        if (c.kind == 0)
        {
            const int ch = engine.order[(size_t) c.index];
            return engine.channel (ch).name;
        }
        if (c.kind == 1) return "G " + String (c.index + 1) + "  " + engine.group (c.index).name;
        const int ch = engine.busChannel (c.index);
        return ch >= 0 ? engine.channel (ch).name : "Bus " + String (c.index + 1);
    }
    void paintCard (Graphics& g, const Card& c)
    {
        const bool on = engine.viewHas (viewIndex, c.kind, c.index);
        auto r = c.r.toFloat().reduced (0.5f);
        g.setColour (on ? Palette::blue.darker (0.25f) : Palette::cardDim);
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (on ? Palette::blue : Palette::border);
        g.drawRoundedRectangle (r, 4.0f, 1.0f);
        g.setColour (on ? Colours::white : Palette::text);
        g.setFont (FontOptions (ModalMetrics::fontSize));   // the group binder's card text size
        g.drawFittedText (cardText (c), c.r.reduced (5, 0), Justification::centred, 1, 0.75f);
    }
    Engine& engine;
    int viewIndex;
    int cardH;
    bool pressCard = false;
    int pressKind = -1, pressIndex = -1;
    bool pressWasOn = false;
    std::function<void()> onChanged;
    std::vector<Section> sections;
};

class ViewEditor : public Component
{
public:
    ViewEditor (Engine& e, int v, int cardH, std::function<void()> changed)
        : grid (e, v, cardH, std::move (changed))
    {
        viewport.setViewedComponent (&grid, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);
        addAndMakeVisible (viewport);
        done.onClick = [this] { if (auto* o = findParentComponentOfClass<Overlay>()) o->close(); };
        done.setTriggeredOnMouseDown (true);
        done.setColour (TextButton::buttonColourId, Palette::blue.darker (0.2f));
        addAndMakeVisible (done);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        done.setBounds (r.removeFromBottom (ModalMetrics::buttonHeight).reduced (12, 0)
                         .removeFromRight (fittedButtonWidth (done)));
        viewport.setBounds (r);
        const int w = jmax (220, viewport.getMaximumVisibleWidth() - 10);
        grid.layout (w);
    }
private:
    ViewGrid grid;
    Viewport viewport;
    TextButton done { "Concluir"_t };
};
}   // namespace

void MainComponent::showViewsPanel()
{
    const Font cardFont { FontOptions (ModalMetrics::fontSize, Font::bold) };
    int widest = 0;
    for (int i = 0; i < engine.numViews(); ++i)
        widest = jmax (widest, (int) GlyphArrangement::getStringWidth (cardFont, engine.view (i).name) + 24);
    const int contentW = 470 - 32 - 28;
    const int cw = fixedCardWidth (widest, contentW);
    const int cols = jmax (1, (contentW + ModalMetrics::gap) / (cw + ModalMetrics::gap));
    const int cardRows = jmax (1, (engine.numViews() + 1 + cols - 1) / cols);
    const int h = jmin (640, 84 + cardRows * (ModalMetrics::cardHeight + ModalMetrics::gap) + 20);
    SafePointer<MainComponent> safe (this);
    auto panel = std::make_unique<ViewsPanel> (engine,
        [safe] (int v) { if (safe != nullptr) safe->applyView (v); },
        [safe] (int v) { if (safe != nullptr) MessageManager::callAsync ([safe, v] { if (safe != nullptr) safe->openViewEditor (v); }); },
        [safe] { if (safe != nullptr) MessageManager::callAsync ([safe] { if (safe != nullptr) safe->newViewAndEdit(); }); });
    panel->setActive (mixer.activeView);
    Overlay::panel ("Views"_t, std::move (panel), 470, h);
}

void MainComponent::setMixerFilter (bool tracks, bool groups, bool buses, bool aux)
{
    rack.mixerAnchorRow = -1;
    mixer.showTracks = tracks;
    mixer.showGroups = groups;
    mixer.showBuses = buses;
    mixer.showAux = aux;
    mixer.activeView = -1;
    const bool all = tracks && groups && buses && aux;
    tracksFilterBtn.setToggleState (tracks && ! all, dontSendNotification);
    groupsFilterBtn.setToggleState (groups && ! all, dontSendNotification);
    busesFilterBtn.setToggleState (buses && ! all, dontSendNotification);
    auxFilterBtn.setToggleState (aux && ! all, dontSendNotification);
    allFilterBtn.setToggleState (all, dontSendNotification);
    viewsBtn.setToggleState (false, dontSendNotification);
    mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    mixer.repaint();
}

void MainComponent::applyView (int v)
{
    if (v < 0 || v >= engine.numViews()) return;
    rack.mixerAnchorRow = -1;
    mixer.activeView = mixer.activeView == v ? -1 : v;
    const bool on = mixer.activeView >= 0;
    viewsBtn.setToggleState (on, dontSendNotification);
    if (on)
    {
        for (auto* b : { &tracksFilterBtn, &groupsFilterBtn, &busesFilterBtn, &auxFilterBtn, &allFilterBtn })
            b->setToggleState (false, dontSendNotification);
    }
    else   // back to everything
    {
        mixer.showTracks = mixer.showGroups = mixer.showBuses = true;
        mixer.showAux = true;
        allFilterBtn.setToggleState (true, dontSendNotification);
    }
    showMixer (true);
    mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    resized();
    mixer.repaint();
}

void MainComponent::openViewEditor (int v)
{
    if (v < 0 || v >= engine.numViews()) return;
    Overlay::panel (engine.view (v).name + "  -  " + "Faixas da view"_t,
                    std::make_unique<ViewEditor> (engine, v, ModalMetrics::cardHeight, [this]
                    {
                        rack.changed();
                        mixer.repaint();
                    }), 780, 640);
}

void MainComponent::newViewAndEdit()
{
    const int v = engine.addView();
    MessageManager::callAsync ([safe = SafePointer<MainComponent> (this), v]
    {
        if (safe != nullptr) safe->openViewEditor (v);
    });
}


void MainComponent::showPhoneMenu()
{
    PopupMenu m;
    StringArray recent;
    // touch: bigger items, and a column break before each section so a section title never ends a column with
    // its items at the top of the next one
    const bool big = touchUi();
   #if ! JUCE_WINDOWS
    m.addSectionHeader (status.isNotEmpty() ? status : String ("LiveRig Host"));
   #endif
    if (big)
    {
        // touch: the gear is the only entry point for the view/filter buttons
        m.addItem (20, "Rack", true, ! mixerShown);
        m.addItem (21, "Mixer", true, mixerShown);
        if (mixerShown)
        {
            m.addSeparator();
            m.addItem (30, "Tracks", true, mixer.showTracks);
            m.addItem (31, "Masters", true, mixer.showBuses);
            m.addItem (32, "Groups", true, mixer.showGroups);
            m.addItem (33, "Aux", true, mixer.showAux);
            m.addItem (34, "Tudo"_t, true, mixer.showTracks && mixer.showBuses && mixer.showGroups && mixer.showAux);
        }
        m.addItem (35, "Views..."_t);
        m.addItem (36, "Grupos de mute..."_t);
        m.addColumnBreak();
    }
    // Windows: everything that already has a top-bar button is left out of the Menu
    m.addSectionHeader ("Rig");
    m.addItem (15, "Adicionar itens..."_t);
    if (big) m.addItem (16, "Matrizes..."_t);
    m.addItem (11, "Novo grupo"_t);
    m.addItem (13, "Novo aux"_t);
    m.addItem (12, "Adicionar grupos..."_t);
    m.addItem (2, "Chains");
    m.addSubMenu ("Sessão"_t, buildSessionMenu (recent));
    if (big) m.addColumnBreak();
    m.addSectionHeader ("Áudio e rotas"_t);
   #if ! JUCE_ANDROID
    m.addItem (3, "Áudio"_t);
   #endif
    m.addItem (6, "Rotear 1:1"_t);
    m.addItem (7, "I/O");
    m.addSectionHeader ("Ferramentas"_t);
    m.addItem (60, "Modo fino dos faders", true, fineFaderMode());
    m.addItem (61, "Sensibilidade do modo fino ("_t + String (fineFaderSensitivity(), 2) + ")...");
    {
        PopupMenu paflOut;
        paflOut.addItem (7000, "Desligado"_t, true, engine.paflOutputL() < 0);
        if (auto* d = engine.deviceManager.getCurrentAudioDevice())
        {
            const auto names = d->getOutputChannelNames();
            const auto active = d->getActiveOutputChannels();
            const int n = jmin (names.size(), kMaxDeviceChannels);
            PopupMenu pairs, monos;
            for (int i = 0; i + 1 < n; ++i)
                if (active[i] && active[i + 1])
                    pairs.addItem (7100 + i, names[i] + " / " + names[i + 1], true,
                                   engine.paflOutputL() == i && engine.paflOutputR() == i + 1);
            for (int i = 0; i < n; ++i)
                if (active[i])
                    monos.addItem (7200 + i, names[i], true, engine.paflOutputL() == i && engine.paflOutputR() < 0);
            paflOut.addSubMenu ("Estéreo"_t, pairs, pairs.getNumItems() > 0);
            paflOut.addSubMenu ("Mono"_t, monos, monos.getNumItems() > 0);
        }
        PopupMenu paflMenu;
        paflMenu.addItem (62, "Vários canais ao mesmo tempo"_t, true, engine.paflMultiple());
        paflMenu.addSubMenu ("Saída PAFL"_t, paflOut);
        m.addSubMenu ("PAFL"_t, paflMenu);
    }
    m.addSeparator();
    m.addItem (4, "Plugins");
   #if ! JUCE_ANDROID
    m.addItem (8, "Gravar"_t);
    m.addItem (9, "Teste de carga (Stress)"_t);
   #endif
    m.addSeparator();
    m.addItem (10, "Controle remoto (Wi-Fi)..."_t);
    m.addItem (64, "Chat (OpenCode Go)..."_t);
    {
        PopupMenu consoles;
        const auto& models = ConsoleCatalog::all();
        for (int i = 0; i < (int) models.size();)
        {
            const auto maker = models[(size_t) i].manufacturer;
            PopupMenu makerMenu;
            while (i < (int) models.size() && models[(size_t) i].manufacturer == maker)
            {
                const auto series = models[(size_t) i].series;
                PopupMenu seriesMenu;
                while (i < (int) models.size() && models[(size_t) i].manufacturer == maker
                       && models[(size_t) i].series == series)
                {
                    const auto& mInfo = models[(size_t) i];
                    seriesMenu.addItem (30000 + i, mInfo.model + (mInfo.liveControl ? String() : "  (perfil)"_t));
                    ++i;
                }
                makerMenu.addSubMenu (series, seriesMenu);
            }
            consoles.addSubMenu (maker, makerMenu);
        }
        m.addSubMenu ("Consoles"_t, consoles);
    }
    m.addItem (14, "Sobre..."_t);
    auto* target = touchUi() && gearBtn != nullptr ? (Component*) gearBtn.get() : (Component*) &menuBtn;
    auto options = PopupMenu::Options().withTargetComponent (target).withStandardItemHeight (big ? 48 : 28);
    if (big) options = options.withMinimumWidth (280).withMaximumNumColumns (3);
    m.showMenuAsync (options, [this, recent] (int r)
    {
        if (r == 2) rack.showChains (-1);
        if (r == 3) showAudioSettings();
        if (r == 4) showPluginManager();
        if (r == 6) autoRoute();
        if (r == 7) showMatrix();
        if (r == 8) showRecorder();
        if (r == 9) stressButton();
        if (r == 60) { fineFaderMode() = ! fineFaderMode(); repaint(); }
        if (r == 61)
            Overlay::prompt ("Sensibilidade do modo fino"_t, String (fineFaderSensitivity(), 2), "OK"_t,
                             [] (String v)
                             {
                                 const float f = v.getFloatValue();
                                 if (f >= 0.05f && f <= 1.0f) fineFaderSensitivity() = f;
                             });
        if (r == 62)
        {
            const bool multiple = ! engine.paflMultiple();
            engine.setPaflMultiple (multiple);
            if (! multiple) engine.clearPafl();   // single mode starts with nothing soloed
            mixer.repaint();
            repaint();
        }
        if (r == 7000) engine.setPaflOut (-1, -1);
        else if (r >= 7100 && r < 7100 + kMaxDeviceChannels) engine.setPaflOut (r - 7100, r - 7100 + 1);
        else if (r >= 7200 && r < 7200 + kMaxDeviceChannels) engine.setPaflOut (r - 7200, -1);
        if (r == 10) showRemote();
        if (r == 64) showChat();
        if (r >= 30000) showConsoleProfile (r - 30000);
        if (r == 63) showUi24R();
        if (r == 11) addGroup();
        if (r == 12) addGroupsPrompt();
        if (r == 13) addAux();
        if (r == 14) showAbout();
        if (r == 15) showAddItemsDialog();
        if (r == 16) showMatrixSofDialog();
        if (r == 20) showMixer (false);
        if (r == 21) showMixer (true);
        if (r == 30) setMixerFilter (true, false, false, false);
        if (r == 31) setMixerFilter (false, false, true, false);
        if (r == 32) setMixerFilter (false, true, false, false);
        if (r == 33) setMixerFilter (false, false, false, true);
        if (r == 34) setMixerFilter (true, true, true, true);
        if (r == 35) showViewsPanel();
        if (r == 36) showMuteGroupsMenu();
        handleSessionChoice (r, recent);
    });
}

void MainComponent::showAddItemsDialog()
{
    auto panel = std::make_unique<AddItemsPanel>();
    auto* raw = panel.get();
    raw->onAdd = [safe = SafePointer<MainComponent> (this)] (const std::vector<AddItemsPanel::Item>& items)
    {
        if (safe == nullptr) return;
        for (const auto [quantity, type] : items)
            for (int i = 0; i < quantity; ++i)
            {
                if (type == 1 && safe->engine.addTrack() < 0) break;
                if (type == 2 && safe->engine.addBus() < 0) break;
                if (type == 3) safe->engine.addGroup();
                if (type == 4) safe->engine.addMuteGroup();
                if (type == 5 && safe->engine.addAux() < 0) break;
                if (type == 6 && safe->engine.addMatrix() < 0) break;
            }
        safe->tracksChanged();
        safe->rack.changed();
        safe->mixer.repaint();
    };
    Overlay::panel ("Adicionar itens"_t, std::move (panel), 580, 86 + ModalMetrics::cardHeight + 8);
}

// one muted-group card: the full group name, the same card metrics as every other binder; a tap toggles the
// group and a long press (or a right click) opens its member/remove menu
class MuteGroupSquare : public Button
{
public:
    MuteGroupSquare (const String& name, bool active)
        : Button (name), label (name), isActive (active)
    {
        setClickingTogglesState (false);
        setTooltip (name + (active ? String ("  (ativo)") : String()));
    }

    void setActive (bool a) { isActive = a; repaint(); }
    std::function<void()> onToggle, onMenu;

    // the binder's own card look: full name, cardDim off, blue when active, white text
    void paintButton (Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        auto bg = isActive ? Palette::blue.darker (0.2f) : Palette::cardDim;
        if (down) bg = bg.darker (0.12f);
        else if (over) bg = bg.brighter (0.07f);
        g.setColour (bg);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour ((isActive ? Palette::blue : bg.darker (0.22f)).withAlpha (0.9f));
        g.drawRoundedRectangle (r, 6.0f, 1.0f);
        g.setColour (Palette::text);
        g.setFont (FontOptions (ModalMetrics::fontSize, Font::bold));
        g.drawFittedText (label, getLocalBounds().reduced (8), Justification::centred, 1, 0.75f);
    }

    void clicked() override
    {
        if (suppressClick) { suppressClick = false; return; }
        if (onToggle) onToggle();
    }

    void mouseDown (const MouseEvent& e) override
    {
        downMs = Time::getMillisecondCounter();
        Button::mouseDown (e);
    }

    void mouseUp (const MouseEvent& e) override
    {
        if ((e.mods.isPopupMenu() || Time::getMillisecondCounter() - downMs >= 500) && onMenu != nullptr)
        {
            suppressClick = true;
            auto fn = onMenu;
            MessageManager::callAsync ([fn] { fn(); });
        }
        Button::mouseUp (e);
    }

private:
    String label;
    bool isActive = false, suppressClick = false;
    double downMs = 0.0;
};

class MuteGroupsPanel : public Component, public FitsContent
{
public:
    int preferredWidth() override { return touchUi() ? 760 : 620; }
    int heightForWidth (int width) override
    {
        const int gap = ModalMetrics::gap;
        const int w = jmax (150, width - 8);
        const int cw = cardWidthFor (w);
        const int cols = jmax (1, (w + gap) / (cw + gap));
        const int rows = jmax (1, ((int) squares.size() + cols - 1) / cols);
        return rows * (ModalMetrics::cardHeight + gap) - gap + 16;
    }

    MuteGroupsPanel (Engine& e, std::function<void()> changed, std::function<void (int)> edit)
        : engine (e), onChanged (std::move (changed)), onEdit (std::move (edit))
    {
        view.setViewedComponent (&list, false);
        view.setScrollBarsShown (true, false);
        view.setScrollBarThickness (8);
        addAndMakeVisible (view);
        if (touchUi()) scroller = std::make_unique<TouchScroller> (view);
        rebuild();
    }

    void addGroup()
    {
        const int g = engine.addMuteGroup();
        rebuild();
        if (onChanged) onChanged();
        if (onEdit) onEdit (g);   // straight to its members, as before
    }

    void resized() override
    {
        view.setBounds (getLocalBounds());
        layout();
    }

private:
    int cardWidthFor (int width) const
    {
        const Font font { FontOptions (ModalMetrics::fontSize, Font::bold) };
        int widest = 0;
        for (int i = 0; i < engine.numMuteGroups(); ++i)
            widest = jmax (widest, (int) GlyphArrangement::getStringWidth (font, engine.muteGroup (i).name) + 24);
        return fixedCardWidth (widest, width);
    }
    void rebuild()
    {
        list.removeAllChildren();
        squares.clear();
        for (int i = 0; i < engine.numMuteGroups(); ++i)
        {
            auto b = std::make_unique<MuteGroupSquare> (engine.muteGroup (i).name, engine.muteGroup (i).active);
            auto* raw = b.get();
            raw->onToggle = [this, i, raw]
            {
                if (i >= engine.numMuteGroups()) return;
                const bool on = ! engine.muteGroup (i).active;
                engine.setMuteGroupActive (i, on);
                raw->setActive (on);
                if (onChanged) onChanged();
            };
            raw->onMenu = [this, i, raw] { showMenu (i, raw); };
            list.addAndMakeVisible (*raw);
            squares.push_back (std::move (b));
        }
        resized();
        if (auto* o = findParentComponentOfClass<Overlay>()) o->resized();   // the panel fits the new grid
    }

    void showMenu (int group, Component* target)
    {
        if (group < 0 || group >= engine.numMuteGroups()) return;
        PopupMenu m;
        m.addItem (1, "Editar membros..."_t);
        m.addItem (2, "Remover"_t);
        SafePointer<MuteGroupsPanel> safe (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (target)
                                               .withStandardItemHeight (touchUi() ? 44 : 28),
            [safe, group] (int r)
            {
                if (safe == nullptr || r == 0 || group >= safe->engine.numMuteGroups()) return;
                if (r == 1)
                {
                    if (safe->onEdit) safe->onEdit (group);
                    return;
                }
                safe->engine.removeMuteGroup (group);
                safe->rebuild();
                if (safe->onChanged) safe->onChanged();
            });
    }

    void layout()
    {
        const int gap = ModalMetrics::gap;
        const int w = jmax (150, view.getMaximumVisibleWidth() - 8);   // room for the scrollbar
        const int cw = cardWidthFor (w);   // one width for every card, six per row at most
        const int cols = jmax (1, (w + gap) / (cw + gap));
        const int rows = squares.empty() ? 0 : ((int) squares.size() + cols - 1) / cols;
        const int contentH = rows > 0 ? rows * (ModalMetrics::cardHeight + gap) - gap : 0;
        const int listH = jmax (view.getMaximumVisibleHeight(), contentH + 16);
        const int y0 = jmax (8, (listH - contentH) / 2);
        for (int i = 0; i < (int) squares.size(); ++i)
        {
            const int row = i / cols, col = i % cols;
            const int rowCount = jmin (cols, (int) squares.size() - row * cols);
            const int rowW = rowCount * cw + (rowCount - 1) * gap;
            const int x0 = (w - rowW) / 2;
            squares[(size_t) i]->setBounds (x0 + col * (cw + gap), y0 + row * (ModalMetrics::cardHeight + gap),
                                            cw, ModalMetrics::cardHeight);
        }
        list.setSize (w, listH);
    }

    Engine& engine;
    std::function<void()> onChanged;
    std::function<void (int)> onEdit;
    Viewport view;
    Component list;
    std::unique_ptr<TouchScroller> scroller;
    std::vector<std::unique_ptr<MuteGroupSquare>> squares;
};

void MainComponent::showMuteGroupsMenu()
{
    auto panel = std::make_unique<MuteGroupsPanel> (engine,
        [safe = SafePointer<MainComponent> (this)]
        {
            if (safe == nullptr) return;
            safe->rack.changed();
            safe->mixer.repaint();
            safe->rack.repaint();
        },
        [safe = SafePointer<MainComponent> (this)] (int group)
        {
            if (safe != nullptr) safe->mixer.showMuteGroupBinder (group);
        });
    auto* raw = panel.get();
    if (auto* o = Overlay::panel ("Grupos de mute"_t, std::move (panel), touchUi() ? 760 : 620, touchUi() ? 560 : 420))
    {
        o->addButton ("Novo grupo"_t, false, [raw] { raw->addGroup(); });
        o->addButton ("Concluir"_t, true, {});
    }
}

void MainComponent::timerCallback()
{
    // Ctrl+Alt+C anywhere in the app (a modal can have the focus, so this is polled, not a key listener)
    {
        const auto mods = ModifierKeys::getCurrentModifiers();
        const bool down = Process::isForegroundProcess() && KeyPress::isKeyCurrentlyDown ('C')
                       && mods.isCtrlDown() && mods.isAltDown();
        if (down && ! chatShortcutDown)
        {
            bool chatOpen = false;
            for (auto* child : getChildren())
                if (auto* o = dynamic_cast<Overlay*> (child); o != nullptr && o->titleText().startsWith ("Chat LiveRig"))
                    chatOpen = true;
            if (! chatOpen) showChat();
        }
        chatShortcutDown = down;
    }
    if (gearBtn != nullptr && touchUi())
    {
        bool anyMuteGroup = false;
        for (int i = 0; i < engine.numMuteGroups(); ++i)
            anyMuteGroup = anyMuteGroup || engine.muteGroup (i).active;
        const bool flash = anyMuteGroup && (Time::getMillisecondCounter() / 350) % 2 == 0;
        const auto colour = flash ? amber : text;
        gearBtn->setColours (colour, colour, colour);
    }
    // a menu or dialog is open: don't spend the message thread repainting meters behind it. When it closes,
    // repaint the window once: a menu drawn inside it (not a window of its own) can otherwise leave its
    // pixels behind on the software renderer, since nothing under it was marked dirty.
    if (Component::getCurrentlyModalComponent() != nullptr)
    {
        hadModal = true;
        return;
    }
    if (hadModal)
    {
        hadModal = false;
        repaint();
    }
    // an active mute group blinks its members' M buttons: repaint them whenever the phase flips
    bool anyMuteGroup = false;
    for (int i = 0; i < engine.numMuteGroups(); ++i)
        anyMuteGroup = anyMuteGroup || engine.muteGroup (i).active;
    const bool flash = anyMuteGroup && (Time::getMillisecondCounter() / 350) % 2 == 0;
    if (flash != groupFlash)
    {
        groupFlash = flash;
        if (mixerShown) mixer.repaint();
        else rack.repaint();
    }
    // FINE MODE badge: blink while the mode is on, repaint the bar only when the phase flips
    const bool fineOn = fineFaderMode() && (Time::getMillisecondCounter() / 400) % 2 == 0;
    if (fineOn != fineBlinkOn)
    {
        fineBlinkOn = fineOn;
        repaint (0, 0, getWidth(), safe.getTop() + 46);
    }
    // PAFL clear key: flashes while any channel is soloed
    const bool anyPafl = engine.anyPafl();
    const bool paflPhase = anyPafl && (Time::getMillisecondCounter() / 350) % 2 == 0;
    if (anyPafl != paflWasAny || paflPhase != paflBlinkOn)
    {
        paflWasAny = anyPafl;
        paflBlinkOn = paflPhase;
        paflBtn.setVisible (anyPafl);   // only shown while something is soloed
        paflBtn.setColour (TextButton::buttonColourId,
                           anyPafl ? (paflPhase ? amber : amber.darker (0.6f))
                                   : getLookAndFeel().findColour (TextButton::buttonColourId));
        paflBtn.repaint();
        repaint (0, 0, getWidth(), safe.getTop() + 46);
    }
    // UI24R: the GAIN button and console LED exist only while a console is connected
    const bool consoleOn = ui24r != nullptr && ui24r->isConnected();
    if (gainBtn.isVisible() != consoleOn)
    {
        if (! consoleOn && gainMode) setGainMode (false);
        gainBtn.setVisible (consoleOn);
        if (consoleLed != nullptr) consoleLed->setVisible (consoleOn);
        consoleBlinkOn = false;
        resized();
        repaint();
    }
    if (consoleOn)
    {
        const bool phase = (Time::getMillisecondCounter() / 500) % 2 == 0;
        if (phase != consoleBlinkOn)
        {
            consoleBlinkOn = phase;
            if (consoleLed != nullptr)
            {
                const auto c = Colours::lightgreen.withAlpha (phase ? 1.0f : 0.22f);
                consoleLed->setColours (c, c, c);
                consoleLed->repaint();
            }
        }
        if (gainMode && tick % 4 == 0)
            mixer.repaint();   // console gain state may have changed
    }
    // a dialog (the recorder, an editor, a panel) covers the mixer: stop repainting the hidden meters behind it,
    // so their timer doesn't compete with the dialog's own 30 Hz meter updates
    bool dialogOpen = false;
    for (auto* child : getChildren())
        if (auto* overlay = dynamic_cast<Overlay*> (child); overlay != nullptr && overlay->isVisible())
        {
            dialogOpen = true;
            break;
        }
    if (! dialogOpen)
    {
        if (mixerShown) mixer.tickMeters (mixerViewport.getViewArea());
        else rack.tickMeters (viewport.getViewArea());
    }
    if (++tick % 8 != 0)
        return;

    String s;
    if (auto* d = engine.deviceManager.getCurrentAudioDevice())
    {
        const int bs = d->getCurrentBufferSizeSamples();
        const double sr = d->getCurrentSampleRate();
        int plugins = 0, activeCh = 0;
        for (int ch = 0; ch < engine.numChannels(); ++ch)
        {
            auto& c = engine.channel (ch);
            activeCh += c.active ? 1 : 0;
            for (auto& sl : c.slots)
                plugins += sl.plugin != nullptr ? 1 : 0;
        }
        s << d->getTypeName() << ": " << d->getName() << "   |   " << String (sr / 1000.0, 1) << " kHz   |   "
          << bs << " smp (" << String (bs * 1000.0 / sr, 1) << " ms)   |   " << engine.visibleChannels << " canais ("_t << activeCh << " ativos), "_t << plugins
          << " plugins   |   DSP " << roundToInt (dspLoad() * 100.0) << "%";
    }
    else
        s = "Nenhum dispositivo de áudio - clique em Áudio"_t;
    if (capturing)
        s = captureStatus + "   |   " + s;
    // recording: the button turns red with the time, and the status says so
    const auto rec = recordingStatus();
    recordBtn.setButtonText (rec.isNotEmpty() ? rec : "Gravar"_t);
    recordBtn.setColour (TextButton::buttonColourId, rec.isNotEmpty() ? red.darker (0.2f) : getLookAndFeel().findColour (TextButton::buttonColourId));
    if (rec.isNotEmpty())
        s = "GRAVANDO "_t + rec.fromFirstOccurrenceOf (" ", false, false) + " - processamento parado   |   "_t + s;
    if (s != status)
    {
        status = s;
        statusBtn.setTooltip (s.replace ("|", "\n").trim());   // one block per line
        repaint (0, 0, getWidth(), safe.getTop() + 46);
    }
    if (remoteNote.isNotEmpty())   // the badge blinks while a controller is connected
    {
        const bool on = (Time::getMillisecondCounter() / 500) % 2 == 0;
        if (on != remoteBlinkOn) { remoteBlinkOn = on; repaint (0, 0, getWidth(), safe.getTop() + 46); }
    }
    updateSafeArea();   // the bars can change (a gesture bar shown, another phone setting)
}

void MainComponent::changeListenerCallback (ChangeBroadcaster*)
{
    // the device closed or changed rate under a take: the files so far are kept
    if (engine.recorder.isRecording())
    {
        auto* d = engine.deviceManager.getCurrentAudioDevice();
        if (d == nullptr || std::abs (d->getCurrentSampleRate() - engine.recorder.takeRate()) > 1.0)
        {
            const auto where = engine.recorder.takeFolder();
            engine.recorder.stop();
            Overlay::message ("Gravar"_t, "O dispositivo de áudio mudou e a gravação parou. O que foi gravado está em:\n"_t + where.getFullPathName());
        }
    }
    if (! skipAutosave)
        engine.saveSettings();
    rack.repaint();
    mixer.repaint();
    if (matrix != nullptr) matrix->refresh();
}

void MainComponent::showMixer (bool show)
{
    rack.finishRename (true);   // a name being edited commits when the view changes
    mixer.commitRename();
    mixerShown = show;
    viewport.setVisible (! show);
    mixerViewport.setVisible (show);
    if (busBar != nullptr) busBar->setVisible (show);
    viewBtn.setButtonText (show ? "Mixer" : "Rack");
    if (show)
        mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    else
        rack.repaint();
    resized();
    repaint();
}

void MainComponent::setGainMode (bool on)
{
    if (on && (ui24r == nullptr || ! ui24r->isConnected())) return;
    gainMode = on;
    mixer.gainMode = on;
    gainBtn.setToggleState (on, dontSendNotification);
    if (on)
    {
        showMixer (true);
        setMixerFilter (true, false, false, false);   // every input channel
        mixer.sofBus = -1;
        mixer.sofMatrix = -1;
        if (busBar != nullptr) busBar->repaint();
    }
    resized();
    mixer.repaint();
    rack.repaint();
    repaint();
}

void MainComponent::setSofBus (int busSlot){
    showMixer (true);
    rack.mixerAnchorRow = -1;
    mixer.matrixSofBar = false;
    matricesBtn.setToggleState (false, dontSendNotification);
    mixer.sofMatrix = -1;
    mixer.sofBus = busSlot;
    mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    resized();
    mixer.repaint();
    rack.repaint();
    if (busBar != nullptr) busBar->repaint();
}

void MainComponent::setSofMatrix (int slot)
{
    if (slot < 0 || slot >= engine.numMatrices()) return;
    showMixer (true);
    rack.mixerAnchorRow = -1;
    mixer.matrixSofBar = true;
    matricesBtn.setToggleState (true, dontSendNotification);
    mixer.sofBus = -1;
    mixer.sofMatrix = slot;
    // the source strips are the masters: Main LR and every bus (filters stay clickable afterwards)
    setMixerFilter (false, false, true, false);
    mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    resized();
    mixer.repaint();
    rack.repaint();
    if (busBar != nullptr) busBar->repaint();
}

void MainComponent::newTrack()
{
    if (engine.addTrack() < 0) return;
    rack.updateSize();
    tracksChanged();
    rack.changed();
    rack.repaint();
}

void MainComponent::addGroup()
{
    engine.addGroup();
    mixer.showGroups = true;
    groupsFilterBtn.setToggleState (true, dontSendNotification);
    showMixer (true);
    mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    resized();
    mixer.repaint();
}

void MainComponent::addAux()
{
    if (engine.addAux() < 0) return;
    setMixerFilter (false, false, false, true);
    showMixer (true);
    mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    resized();
    mixer.repaint();
    rack.changed();
}

void MainComponent::addGroupsPrompt()
{
    SafePointer<MainComponent> safe (this);
    Overlay::choose ("Adicionar grupos"_t, { "1", "2", "4", "8", "16" }, "4", [safe] (String v)
    {
        if (safe == nullptr) return;
        const int n = jlimit (1, 64, v.getIntValue());
        for (int i = 0; i < n; ++i) safe->engine.addGroup();
        safe->mixer.showGroups = true;
        safe->groupsFilterBtn.setToggleState (true, dontSendNotification);
        safe->showMixer (true);
        safe->mixer.updateSize (safe->mixerViewport.getWidth(), safe->mixerViewport.getHeight() - safe->mixerViewport.getScrollBarThickness());
        safe->resized();
        safe->mixer.repaint();
    });
}

void MainComponent::showSendsMenu()
{
    PopupMenu m;
    m.addItem (1, "Main", true, mixer.sofBus < 0);
    for (int b = 0; b < engine.numBuses(); ++b)
        m.addItem (100 + b, "Bus " + String (b + 1), true, mixer.sofBus == b);
    m.addSeparator();
    m.addItem (2, "Novo bus...");
    SafePointer<MainComponent> safe (this);
    m.showMenuAsync (RackView::menuOptions(), [safe] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 1) { safe->setSofBus (-1); return; }
        if (r == 2)
        {
            const int b = safe->engine.addBus();
            if (b >= 0) safe->setSofBus (b);
            return;
        }
        if (r >= 100) safe->setSofBus (r - 100);
    });
}

void MainComponent::showMatrix()
{
    auto panel = std::make_unique<MatrixPanel> (engine);
    panel->onChanged = [this] { rack.repaint(); mixer.repaint(); };
    matrix = panel.get();
    Overlay::panel ("I/O", std::move (panel), getWidth() - 80, getHeight() - 60);
    matrix->refresh();
}

//==============================================================================
// Touch mode's audio settings: one big button per setting; a tap opens a grid of choices (no drop-down lists)
class TouchAudioSettings : public Component, public FitsContent, private ChangeListener
{
public:
    int heightForWidth (int) override { return 6 * (ModalMetrics::buttonHeight + 8); }   // six rows
    int preferredWidth() override
    {
        int widest = 0;
        for (auto* b : { &type, &output, &input, &rate, &buffer, &channels })
            widest = jmax (widest, b->getBestWidthForHeight (ModalMetrics::buttonHeight));
        return widest + 24;
    }
    explicit TouchAudioSettings (AudioDeviceManager& m) : dm (m)
    {
        for (auto* b : { &type, &output, &input, &rate, &buffer, &channels })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        type.onClick = [this]
        {
            StringArray names;
            for (auto* t : dm.getAvailableDeviceTypes()) names.add (t->getTypeName());
            choose ("Tipo de dispositivo"_t, names, dm.getCurrentAudioDeviceType(), [this] (String v) { dm.setCurrentAudioDeviceType (v, true); });
        };
        auto pickDevice = [this] (bool isInput)
        {
            auto* t = dm.getCurrentDeviceTypeObject();
            if (t == nullptr) return;
            t->scanForDevices();
            auto names = t->getDeviceNames (isInput);
            names.insert (0, "Nenhum"_t);
            const auto setup = dm.getAudioDeviceSetup();
            choose (isInput ? "Entrada"_t : "Saída"_t, names, isInput ? setup.inputDeviceName : setup.outputDeviceName, [this, isInput] (String v)
            {
                auto s = dm.getAudioDeviceSetup();
                (isInput ? s.inputDeviceName : s.outputDeviceName) = v == "Nenhum"_t ? String() : v;
                s.useDefaultInputChannels = s.useDefaultOutputChannels = true;
                dm.setAudioDeviceSetup (s, true);
            });
        };
        output.onClick = [pickDevice] { pickDevice (false); };
        input.onClick = [pickDevice] { pickDevice (true); };
        rate.onClick = [this]
        {
            auto* d = dm.getCurrentAudioDevice();
            if (d == nullptr) return;
            StringArray names;
            for (double r : d->getAvailableSampleRates()) names.add (String (roundToInt (r)) + " Hz");
            choose ("Taxa de amostragem"_t, names, String (roundToInt (d->getCurrentSampleRate())) + " Hz", [this] (String v)
            {
                auto s = dm.getAudioDeviceSetup();
                s.sampleRate = v.getDoubleValue();
                dm.setAudioDeviceSetup (s, true);
            });
        };
        buffer.onClick = [this]
        {
            auto* d = dm.getCurrentAudioDevice();
            if (d == nullptr) return;
            // the practical sizes this device offers (plus the current one), not every step of 32
            static const int useful[] = { 32, 48, 64, 96, 128, 160, 192, 240, 256, 384, 480, 512, 768, 960, 1024, 1536, 2048 };
            const auto sizes = d->getAvailableBufferSizes();
            const int current = d->getCurrentBufferSizeSamples();
            const double sr = jmax (1.0, d->getCurrentSampleRate());
            StringArray names;
            for (int b : sizes)
                if (b == current || std::find (std::begin (useful), std::end (useful), b) != std::end (useful))
                    names.add (String (b) + "  (" + String (b * 1000.0 / sr, 1) + " ms)");
            if (names.isEmpty())
                for (int b : sizes) names.add (String (b) + "  (" + String (b * 1000.0 / sr, 1) + " ms)");
            choose ("Tamanho do buffer"_t, names, String (current) + "  (" + String (current * 1000.0 / sr, 1) + " ms)", [this] (String v)
            {
                auto s = dm.getAudioDeviceSetup();
                s.bufferSize = v.getIntValue();
                dm.setAudioDeviceSetup (s, true);
            });
        };
        channels.onClick = [this]
        {
            // every channel of the device on
            auto s = dm.getAudioDeviceSetup();
            s.useDefaultInputChannels = s.useDefaultOutputChannels = false;
            s.inputChannels.setRange (0, 256, true);
            s.outputChannels.setRange (0, 256, true);
            dm.setAudioDeviceSetup (s, true);
        };
        dm.addChangeListener (this);
        refresh();
    }
    ~TouchAudioSettings() override { dm.removeChangeListener (this); }

    void resized() override
    {
        auto r = getLocalBounds();
        const int rowH = jmin (ModalMetrics::buttonHeight + 8, r.getHeight() / 6);
        for (auto* b : { &type, &output, &input, &rate, &buffer, &channels })
            b->setBounds (r.removeFromTop (rowH).reduced (0, 4));
    }

private:
    void changeListenerCallback (ChangeBroadcaster*) override { refresh(); }
    void refresh()
    {
        const auto setup = dm.getAudioDeviceSetup();
        auto* d = dm.getCurrentAudioDevice();
        type.setButtonText ("Tipo:  "_t + dm.getCurrentAudioDeviceType());
        output.setButtonText ("Saída:  "_t + (setup.outputDeviceName.isNotEmpty() ? setup.outputDeviceName : "Nenhum"_t));
        input.setButtonText ("Entrada:  "_t + (setup.inputDeviceName.isNotEmpty() ? setup.inputDeviceName : "Nenhum"_t));
        rate.setButtonText ("Taxa:  "_t + (d != nullptr ? String (roundToInt (d->getCurrentSampleRate())) + " Hz" : String ("-")));
        buffer.setButtonText ("Buffer:  "_t + (d != nullptr ? String (d->getCurrentBufferSizeSamples()) + " samples  ("
                              + String (d->getCurrentBufferSizeSamples() * 1000.0 / jmax (1.0, d->getCurrentSampleRate()), 1) + " ms)" : String ("-")));
        channels.setButtonText (d != nullptr ? "Canais:  "_t + String (d->getActiveInputChannels().countNumberOfSetBits()) + " entradas, "_t
                                                + String (d->getActiveOutputChannels().countNumberOfSetBits()) + " saídas   -   ligar todos"_t
                                             : String ("Canais: -"));
    }
    void choose (const String& title, const StringArray& options, const String& current, std::function<void (String)> done)
    {
        Overlay::choose (title, options, current, std::move (done));
    }

    AudioDeviceManager& dm;
    TextButton type, output, input, rate, buffer, channels;
};

void MainComponent::showAudioSettings()
{
    if (showRemoteAudioSettings()) return;   // controlling another device: its audio settings
    if (touchUi())
    {
        if (auto* o = Overlay::panel ("Configurações de áudio"_t, std::make_unique<TouchAudioSettings> (engine.deviceManager), 720, 460))
            o->addButton ("Concluir"_t, true, {});
        return;
    }
    // in a viewport, so it scrolls on a short (phone) screen
    struct Scroller : public Viewport, public FitsContent
    {
        explicit Scroller (std::unique_ptr<Component> c) : content (std::move (c))
        {
            setViewedComponent (content.get(), false);
            setScrollBarsShown (true, false);
            if (touchUi()) touch = std::make_unique<TouchScroller> (*this);
        }
        int heightForWidth (int w) override
        {
            content->setSize (jmax (100, w), 4000);
            int bottom = 0;
            for (auto* c : content->getChildren())
                bottom = jmax (bottom, c->getBottom());
            natural = jmax (320, bottom) + 24;   // a little breathing room so no row is cut
            return natural;
        }
        std::unique_ptr<TouchScroller> touch;
        int natural = 400;
        void resized() override { Viewport::resized(); content->setSize (getMaximumVisibleWidth(), jmax (natural, getHeight())); }
        std::unique_ptr<Component> content;
    };
    auto selector = std::make_unique<AudioDeviceSelectorComponent> (engine.deviceManager, 0, kMaxDeviceChannels, 0, kMaxDeviceChannels,
                                                                    false, false, false, false);
    if (auto* o = Overlay::panel ("Configurações de áudio"_t, std::make_unique<Scroller> (std::move (selector)), 640, 640))
        o->addButton ("Concluir"_t, true, {});
}

void MainComponent::openPluginManager (bool scanNow)
{
    auto list = std::make_unique<PluginListComponent> (engine.formats, engine.knownPlugins,
                                                       engine.dataDir.getChildFile ("scan-crashed.txt"), scanProps.get(), false);
    auto* raw = list.get();
    if (auto* o = Overlay::panel ("Plugins", std::move (list), 900, 640))
        o->addButton ("Concluir"_t, true, {});
    if (scanNow)
        for (auto* f : engine.formats.getFormats())
            raw->scanFor (*f);
}
void MainComponent::openStartupPlugin (const String& nameContains)
{
    if (engine.visibleChannels == 0)
    {
        engine.addTrack();
        rack.updateSize();
    }
    for (auto& d : engine.knownPlugins.getTypes())
        if (d.name.containsIgnoreCase (nameContains))
        {
            String err;
            if (engine.loadPlugin (engine.order[0], 0, d, err))
                rack.openEditor (engine.order[0], 0);
            rack.repaint();
            return;
        }
}

//==============================================================================
// Sessions: a .liverig file holding every track, its routing, plugins and their settings.
static File sessionsFolder (const Engine& e) { return e.dataDir.getChildFile ("Sessions"); }
static File templatesFolder (const Engine& e) { return e.dataDir.getChildFile ("Templates"); }

void MainComponent::setSessionFile (const File& f)
{
    sessionFile = f;
    engine.dataDir.getChildFile ("session.txt").replaceWithText (f.getFullPathName());
    if (f != File())
    {
        // most recent first, no duplicates, missing files dropped, at most 10
        StringArray recent;
        recent.addLines (engine.dataDir.getChildFile ("recent.txt").loadFileAsString());
        recent.removeString (f.getFullPathName());
        recent.insert (0, f.getFullPathName());
        for (int i = recent.size(); --i >= 0;)
            if (! File (recent[i]).existsAsFile()) recent.remove (i);
        recent.removeRange (10, recent.size());
        engine.dataDir.getChildFile ("recent.txt").replaceWithText (recent.joinIntoString ("\n"));
    }
    if (auto* w = findParentComponentOfClass<DocumentWindow>())
        w->setName ("LiveRig Host  -  " + (f == File() ? String ("Sessão sem título"_t) : f.getFileNameWithoutExtension()));
}

//==============================================================================
// The welcome dashboard shown at launch: create a session, reopen a recent one, or browse projects.
class StartupDashboard : public Component
{
public:
    explicit StartupDashboard (MainComponent& o) : owner (o)
    {
        addAndMakeVisible (welcome);
        welcome.setText ("Bem-vindo ao LiveRig Host", dontSendNotification);
        welcome.setFont (FontOptions (24.0f, Font::bold));
        welcome.setColour (Label::textColourId, Palette::text);
        addAndMakeVisible (sub);
        sub.setText ("Crie uma sessao nova, abra uma recente ou escolha um projeto.", dontSendNotification);
        sub.setFont (FontOptions (13.0f));
        sub.setColour (Label::textColourId, Palette::dim);

        for (auto* b : { &createTab, &recentTab, &projectsTab })
        {
            b->setTriggeredOnMouseDown (true);
            addAndMakeVisible (*b);
        }
        createTab.setButtonText ("CRIAR");
        recentTab.setButtonText ("RECENTES");
        projectsTab.setButtonText ("PROJETOS");

        addAndMakeVisible (typeLabel); typeLabel.setText ("Tipo:", dontSendNotification);
        addAndMakeVisible (typeValue); typeValue.setText ("Sessao", dontSendNotification);
        addAndMakeVisible (nameLabel); nameLabel.setText ("Nome:", dontSendNotification);
        name.setFont (FontOptions (15.0f));
        name.setIndents (10, 0);
        name.setColour (TextEditor::backgroundColourId, Palette::dark);
        name.setColour (TextEditor::textColourId, Palette::text);
        name.setColour (TextEditor::outlineColourId, Palette::off);
        name.setColour (TextEditor::focusedOutlineColourId, Palette::blue);
        name.setTextToShowWhenEmpty ("Sessao sem titulo", Palette::dim);
        addAndMakeVisible (name);
        addAndMakeVisible (fromTemplate);
        fromTemplate.setButtonText ("Criar a partir de modelo");
        fromTemplate.onClick = [this] { templates.setEnabled (fromTemplate.getToggleState()); };
        addAndMakeVisible (templates);
        templates.setEnabled (false);
        addAndMakeVisible (listTitle);
        listTitle.setFont (FontOptions (15.0f, Font::bold));
        listTitle.setColour (Label::textColourId, Palette::text);
        viewport.setViewedComponent (&listContent, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);

        addAndMakeVisible (openDisk); openDisk.setButtonText ("Abrir do disco...");
        addAndMakeVisible (cancel); cancel.setButtonText ("Cancelar");
        addAndMakeVisible (create); create.setButtonText ("Criar");
        create.setColour (TextButton::buttonColourId, Palette::blue.darker (0.15f));
        addAndMakeVisible (showOnStartup);
        showOnStartup.setButtonText ("Mostrar ao iniciar");
        showOnStartup.setToggleState (startupEnabled (owner.engine), dontSendNotification);

        createTab.onClick = [this] { showPage (0); };
        recentTab.onClick = [this] { showPage (1); };
        projectsTab.onClick = [this] { showPage (2); };
        openDisk.onClick = [this] { owner.openSessionDialog(); close(); };
        cancel.onClick = [this] { close(); };
        create.onClick = [this] { doCreate(); };
        showOnStartup.onClick = [this] { writeStartupFlag (owner.engine, showOnStartup.getToggleState()); };

        refreshTemplates();
        showPage (0);
    }

    static bool startupEnabled (Engine& e)
    {
        const auto f = e.dataDir.getChildFile ("startup.txt");
        return ! f.existsAsFile() || f.loadFileAsString().trim() != "0";
    }
    static void writeStartupFlag (Engine& e, bool on)
    {
        e.dataDir.getChildFile ("startup.txt").replaceWithText (on ? "1" : "0");
    }

    void paint (Graphics& g) override
    {
        // no second card: the overlay panel is the only surface behind the dashboard
        juce::ignoreUnused (g);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (20);
        welcome.setBounds (r.removeFromTop (32));
        sub.setBounds (r.removeFromTop (22));
        r.removeFromTop (14);
        auto left = r.removeFromLeft (132);
        createTab.setBounds (left.removeFromTop (46));
        left.removeFromTop (6);
        recentTab.setBounds (left.removeFromTop (46));
        left.removeFromTop (6);
        projectsTab.setBounds (left.removeFromTop (46));
        r.removeFromLeft (18);
        auto bottom = r.removeFromBottom (40);
        showOnStartup.setBounds (bottom.removeFromLeft (170));
        create.setBounds (bottom.removeFromRight (110));
        bottom.removeFromRight (8);
        cancel.setBounds (bottom.removeFromRight (110));
        bottom.removeFromRight (8);
        openDisk.setBounds (bottom.removeFromRight (150));
        r.removeFromBottom (10);

        if (page == 0)
        {
            auto form = r.removeFromTop (26);
            typeLabel.setBounds (form.removeFromLeft (54));
            typeValue.setBounds (form.removeFromLeft (120));
            r.removeFromTop (8);
            form = r.removeFromTop (28);
            nameLabel.setBounds (form.removeFromLeft (54));
            name.setBounds (form);
            r.removeFromTop (8);
            fromTemplate.setBounds (r.removeFromTop (26));
            r.removeFromTop (6);
            templates.setBounds (r.removeFromTop (28).removeFromLeft (260));
            r.removeFromTop (10);
        }
        else
            r.removeFromTop (14);
        listTitle.setBounds (r.removeFromTop (24));
        viewport.setBounds (r);
        rebuildList();
    }

private:
    void showPage (int p)
    {
        page = p;
        for (auto* b : { &createTab, &recentTab, &projectsTab })
            b->setColour (TextButton::buttonColourId, Palette::cardDim);
        (page == 0 ? createTab : page == 1 ? recentTab : projectsTab).setColour (TextButton::buttonColourId, Palette::blue.darker (0.25f));
        for (auto* c : std::initializer_list<Component*> { &typeLabel, &typeValue, &nameLabel, &name, &fromTemplate, &templates })
            c->setVisible (page == 0);
        listTitle.setText (page == 0 ? "Modelos" : page == 1 ? "Sessoes recentes" : "Projetos", dontSendNotification);
        resized();
        rebuildList();
    }

    void refreshTemplates()
    {
        templates.clear();
        templates.addItem ("Nenhum", 1);
        templateFiles = templatesFolder (owner.engine).findChildFiles (File::findFiles, false, "*.liverig");
        for (int i = 0; i < templateFiles.size(); ++i)
            templates.addItem (templateFiles[i].getFileNameWithoutExtension(), i + 2);
        templates.setSelectedId (1, dontSendNotification);
    }

    void rebuildList()
    {
        rows.clear();
        listContent.removeAllChildren();
        files.clear();
        if (page == 1)
        {
            StringArray recent;
            recent.addLines (owner.engine.dataDir.getChildFile ("recent.txt").loadFileAsString());
            for (auto& s : recent) if (File (s).existsAsFile()) files.add (File (s));
        }
        else if (page == 2)
            files = sessionsFolder (owner.engine).findChildFiles (File::findFiles, false, "*.liverig");
        else
            files = templateFiles;
        int y = 0;
        for (auto& f : files)
        {
            auto* b = rows.add (new TextButton (f.getFileNameWithoutExtension()));
            b->setTriggeredOnMouseDown (true);
            b->setColour (TextButton::buttonColourId, Palette::cardDim);
            b->onClick = [this, f] { close(); owner.openSessionFile (f); };
            listContent.addAndMakeVisible (b);
            b->setBounds (0, y, jmax (200, viewport.getWidth() - (viewport.getScrollBarThickness() + 4)), 34);
            y += 38;
        }
        if (files.isEmpty())
        {
            auto* b = rows.add (new TextButton ("Nada encontrado"));
            b->setEnabled (false);
            listContent.addAndMakeVisible (b);
            b->setBounds (0, 0, jmax (200, viewport.getWidth() - 20), 34);
            y = 38;
        }
        listContent.setSize (jmax (200, viewport.getWidth() - (viewport.getScrollBarThickness() + 4)), y);
    }

    void doCreate()
    {
        const auto wanted = name.getText().trim();
        const int templateId = templates.getSelectedId();
        if (fromTemplate.getToggleState() && templateId >= 2 && templateId - 2 < templateFiles.size())
        {
            owner.openSession (templateFiles[templateId - 2]);
            owner.setSessionFile ({});
        }
        else
            owner.newSession();
        if (wanted.isNotEmpty())
        {
            sessionsFolder (owner.engine).createDirectory();
            auto f = sessionsFolder (owner.engine).getChildFile (File::createLegalFileName (wanted) + ".liverig");
            owner.setSessionFile (f);
            owner.saveSession ({});
        }
        close();
    }

    void close()
    {
        if (auto* o = findParentComponentOfClass<Overlay>()) o->close();
    }

    MainComponent& owner;
    Label welcome, sub, typeLabel, typeValue, nameLabel, listTitle;
    TextButton createTab { "CRIAR" }, recentTab { "RECENTES" }, projectsTab { "PROJETOS" };
    TextButton openDisk { "Abrir do disco..." }, cancel { "Cancelar" }, create { "Criar" };
    ToggleButton fromTemplate { "Criar a partir de modelo" }, showOnStartup;
    CentredTextEditor name;
    ComboBox templates;
    Viewport viewport;
    Component listContent;
    OwnedArray<TextButton> rows;
    Array<File> files, templateFiles;
    int page = 0;
};

void MainComponent::showStartupDashboard()
{
    Overlay::panel ("Dashboard"_t, std::make_unique<StartupDashboard> (*this), 860, 600);
}

void MainComponent::showSessionMenu()
{
    StringArray recent;
    auto m = buildSessionMenu (recent);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (menuBtn), [this, recent] (int r)
    {
        handleSessionChoice (r, recent);
    });
}

bool MainComponent::keyPressed (const KeyPress& k)
{
    const auto cmd = ModifierKeys::commandModifier;
    if (k == KeyPress ('c', ModifierKeys::ctrlModifier | ModifierKeys::altModifier, 0)) { showChat(); return true; }
    if (k == KeyPress ('s', cmd, 0)) { saveSession ({}); return true; }
    if (k == KeyPress ('s', cmd | ModifierKeys::shiftModifier, 0)) { saveSessionAs ({}); return true; }
    if (k == KeyPress ('o', cmd, 0)) { confirmDiscard ([this] { openSessionDialog(); }); return true; }
    if (k == KeyPress ('n', cmd, 0)) { showAddItemsDialog(); return true; }
    if (k == KeyPress ('t', cmd, 0)) { newTrack(); return true; }
    if (k == KeyPress ('g', cmd, 0)) { addGroup(); return true; }
    if (k == KeyPress ('g', cmd | ModifierKeys::shiftModifier, 0)) { addGroupsPrompt(); return true; }
    if (k == KeyPress ('d', cmd | ModifierKeys::shiftModifier, 0)) { rack.duplicateSelectedTracks(); return true; }
    if (k == KeyPress ('a', cmd | ModifierKeys::shiftModifier, 0)) { rack.selectAll(); return true; }
    if (k == KeyPress ('q', cmd, 0)) { JUCEApplication::getInstance()->systemRequestedQuit(); return true; }
    if (k == KeyPress ('m', cmd, 0)) { showMixer (! mixerShown); return true; }
    if (k == KeyPress ('f', cmd | ModifierKeys::shiftModifier, 0)) { fineFaderMode() = ! fineFaderMode(); repaint(); return true; }
    if (k == KeyPress::escapeKey && rack.selectedCount() > 0) { rack.clearSelection(); return true; }
    if ((k == KeyPress::deleteKey || k == KeyPress::backspaceKey) && rack.selectedCount() > 0) { rack.deleteSelectedTracks(); return true; }
    return false;
}

void MainComponent::confirmDiscard (std::function<void()> then)
{
    // there is no reliable "modified" flag (plugins change themselves), so ask whenever tracks exist
    if (engine.visibleChannels == 0)
    {
        then();
        return;
    }
    Overlay::confirm ("Salvar a sessão atual?"_t,
                      (sessionFile == File() ? String ("Sessão sem título"_t) : sessionFile.getFileNameWithoutExtension())
                          + " - salvar antes de fechar?"_t,
                      { "Salvar"_t, "Não salvar"_t, "Cancelar"_t },
                      [this, then] (int r)
                      {
                          if (r == 0) saveSession (then);
                          if (r == 1) then();
                      });}

void MainComponent::newSession()
{
    rack.closeAllEditors();
    rack.clearSelection();
    rack.finishRename (true);
    mixer.commitRename();
    StringArray errors;
    engine.loadRig (XmlElement ("LIVERIG"), errors);   // no tracks
    mixer.activeView = -1;
    mixer.sofBus = -1;
    mixer.sofMatrix = -1;
    mixer.matrixSofBar = false;
    matricesBtn.setToggleState (false, dontSendNotification);
    viewsBtn.setToggleState (false, dontSendNotification);
    setSessionFile ({});
    tracksChanged();
}

void MainComponent::openSessionDialog()
{
    chooser = std::make_unique<FileChooser> ("Abrir sessão"_t, sessionsFolder (engine), "*.liverig");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                          [this] (const FileChooser& fc) { if (fc.getResult() != File()) openSession (fc.getResult()); });
}

void MainComponent::openSession (const File& f)
{
    auto xml = parseXML (f);
    if (xml == nullptr || ! xml->hasTagName ("LIVERIG"))
    {
        Overlay::message ("Não foi possível abrir a sessão"_t, f.getFullPathName());
        return;
    }
    rack.closeAllEditors();
    rack.clearSelection();
    rack.finishRename (true);
    mixer.commitRename();
    StringArray errors;
    MouseCursor::showWaitCursor();
    engine.loadRig (*xml, errors);
    MouseCursor::hideWaitCursor();
    mixer.activeView = -1;
    mixer.sofBus = -1;
    mixer.sofMatrix = -1;
    mixer.matrixSofBar = false;
    matricesBtn.setToggleState (false, dontSendNotification);
    viewsBtn.setToggleState (false, dontSendNotification);
    setSessionFile (f);
    tracksChanged();
    if (! errors.isEmpty())
        showLoadErrors (errors);
}

void MainComponent::showLoadErrors (const StringArray& errors)
{
    Overlay::message ("Alguns plugins não puderam ser carregados"_t, errors.joinIntoString ("\n"),
                      "Remover plugins não carregados"_t,
                      [safe = SafePointer<MainComponent> (this)]
                      {
                          if (safe != nullptr) safe->removeUnloadedPlugins();
                      });
}

void MainComponent::removeUnloadedPlugins()
{
    int removed = 0;
    for (int ch = 0; ch < engine.numChannels(); ++ch)
        for (int s = engine.channel (ch).slots.size(); --s >= 0;)
        {
            const auto& slot = engine.channel (ch).slots[s];
            if (slot.plugin == nullptr && slot.offline != nullptr)
            {
                engine.removePlugin (ch, s);   // last to first: removing packs the strip
                ++removed;
            }
        }
    if (removed > 0)
    {
        rack.changed();
        mixer.repaint();
        rack.repaint();
    }
}

void MainComponent::saveSession (std::function<void()> then)
{
    if (sessionFile == File())
    {
        saveSessionAs (then);
        return;
    }
    if (! engine.saveRig()->writeTo (sessionFile))
    {
        Overlay::message ("Falha ao salvar"_t, sessionFile.getFullPathName());
        return;
    }
    setSessionFile (sessionFile);
    if (then) then();
}

void MainComponent::saveSessionAs (std::function<void()> then)
{
    sessionsFolder (engine).createDirectory();
    const auto start = sessionFile != File() ? sessionFile : sessionsFolder (engine).getChildFile ("Sessão.liverig"_t);
    chooser = std::make_unique<FileChooser> ("Salvar sessão"_t, start, "*.liverig");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles
                              | FileBrowserComponent::warnAboutOverwriting,
                          [this, then] (const FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f == File())
            return;
        sessionFile = f.withFileExtension ("liverig");
        saveSession (then);
    });
}
void MainComponent::autoRoute()
{
    const int n = engine.visibleChannels;
    Overlay::confirm ("Rotear 1:1"_t, "Definir canais 1-"_t + String (n) + " como IN mono N -> OUT N?\nIsso substitui o roteamento atual.",
                      { "Rotear"_t, "Cancelar"_t }, [this, n] (int r)
    {
        if (r != 0) return;
        for (int row = 0; row < n; ++row)
        {
            const int ch = engine.order[row];
            engine.channel (ch).stereo = false;
            engine.channel (ch).dualOut = false;
            engine.setIO (ch, row, -1, row, -1);
        }
        rack.repaint();
        mixer.repaint();
        if (matrix != nullptr) matrix->refresh();
    });}

void MainComponent::tracksChanged()
{
    rack.updateSize();
    mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
    if (matrix != nullptr) matrix->refresh();
}
