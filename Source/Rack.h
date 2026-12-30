#pragma once
#include "Engine.h"
#include "Palette.h"
#include "Picker.h"
#include "Matrix.h"
#include "ChainBrowser.h"
#include <map>
#include <set>
#include <array>

// fine fader mode: a drag sensitivity multiplier (default 0.7), toggled from the Menu or Ctrl+Shift+F
inline bool& fineFaderMode() { static bool on = false; return on; }
inline float& fineFaderSensitivity() { static float value = 0.7f; return value; }
inline float fineFaderFactor()
{
    return fineFaderMode() ? juce::jlimit (0.05f, 1.0f, fineFaderSensitivity()) : 1.0f;
}

// LiveRig rack UI: one row per channel - a channel card (number, name, gain, I/O, ST, mute,
// meters) followed by its insert cards. Ten inserts fill the width (fewer on a phone); a track with more scrolls its
// own insert strip sideways (wheel left/right, Shift+wheel, or dragging an empty slot). The whole
// rack is one component that paints only the rows in view, and meters repaint just their own few
// pixels, so hundreds of tracks cost about the same as ten.
// Rows follow engine.order (display row -> channel), so dragging rows never touches audio.

class EditorPanel;
class Overlay;
class AutomationServer;
class Ui24RClient;

// A name editor that commits and moves on with Tab (the rack and the mixer both rename in place).
class InlineNameEditor : public CentredTextEditor, private juce::KeyListener
{
public:
    InlineNameEditor() { addKeyListener (this); }
    ~InlineNameEditor() override { removeKeyListener (this); }
    std::function<void()> onTab;
    bool keyPressed (const juce::KeyPress& key) override
    {
        if (handleKey (key)) return true;
        return juce::TextEditor::keyPressed (key);
    }
    bool keyPressed (const juce::KeyPress& key, juce::Component*) override { return handleKey (key); }
private:
    bool handleKey (const juce::KeyPress& key)
    {
        if (key.getKeyCode() == juce::KeyPress::tabKey && ! key.getModifiers().isShiftDown())
        {
            if (onTab) onTab();
            return onTab != nullptr;
        }
        return false;
    }
};

class RackView : public juce::Component, public juce::TooltipClient
{
public:
    RackView (Engine&, ThumbStore&);
    ~RackView() override;

    static constexpr int PAD = 8, CHAN_H = 56, CHAN_W = 236, GAP = 6;
    // insert cards and the track's card: SQ x SQ, the same on every platform (its buttons in rows)
    static constexpr int SQ = 120;
    int fxW() const { return SQ; }
    int cardH() const { return SQ; }
    int chanW() const { return SQ; }
    int chanH() const { return SQ; }
    int visibleSlots = 10;   // inserts across the width (fewer on touch screens); a track with more scrolls its strip
    int stripW() const { return visibleSlots * (fxW() + GAP) - GAP; }
    int contentWidth() const { return stripX() + stripW() + PAD; }
    int rowH() const { return cardH() + 8; }
    int rowContentH() const { return cardH(); }
    int stripX() const { return PAD + chanW() + PAD; }

    void updateSize();
    void setScale (float);   // proportional zoom so the visible inserts always fill the window width
    void tickMeters (juce::Rectangle<int> visibleArea);
    void openEditor (int ch, int slot, int minTop = -1);
    void openInsertTabs (int ch, int slot);   // the insert tabs modal (Config + inserts + sends)
    void closeEditor (int ch, int slot);
    void closeAllEditors();
    bool editorOpen() const;   // a plugin's own window is on screen
    void showPicker (int ch, int slot, std::function<void()> onPicked = {});
    void showChains (int ch);   // -1: load the chosen chain as a new track
    void addTracksPrompt();
    void showColours (int ch);   // the 16 colours as a modal
    void showGroupColours (int group);   // the same palette, for a control group's tab
    // where context menus open: at the mouse, or at menuAnchor (screen position) when it's set (--manual-shots)
    static inline juce::Point<int> menuAnchor { -1, -1 };
    static juce::PopupMenu::Options menuOptions()
    {
        if (menuAnchor.x < 0)
            return juce::PopupMenu::Options().withMousePosition();
        return juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> (menuAnchor.x, menuAnchor.y, 1, 1));
    }
    std::function<void()> onNeedPlugins, onChanged;
    std::function<void (const juce::PluginDescription&)> onNeedStill;   // controlling: a missing still, ask the PC
    // track selection / a track's mute or bypass changed: no relayout, just those tracks to redraw
    std::function<void (const std::vector<int>&)> onSelectionChanged, onChannelsChanged;
    std::function<bool (int ch, int slot)> openRemote;
    std::function<void (int ch, int slot)> onPluginRemoving, onOpeningHere;   // remote: the streamed window let go
    bool remoteSlots = false;   // controlling another device: its window, streamed from there
    void setRemoteSlots (bool on) { remoteSlots = on; stillAsked.clear(); }
    // library capture (AutoTasks): take stills even for plugins that have one, count them, and
    // hear about the user cancelling the editor overlay
    bool forceStills = false;
    int stillsCaptured = 0;
    std::function<void()> onEditorCancelled;
    juce::String editorHint;
    int rowOf (int ch) const;
    void changed();
    void channelsChanged (const std::vector<int>& chans);

    // Track selection, shared by the rack and the mixer. Click selects one track, Shift+click a
    // range from the last click, Ctrl+click adds or removes one. Mute, fader, bypass, inserts and
    // chains done on a selected track apply to every selected track.
    void selectClick (int ch, juce::ModifierKeys);
    void selectMixerChannel (int ch, juce::ModifierKeys);   // any strip, including buses/master/aux
    bool isSelected (int ch) const { return ch >= 0 && ch < (int) selection.size() && selection[(size_t) ch]; }
    void clearSelection();
    void selectAll();
    void duplicateSelectedTracks();
    std::vector<int> targetsFor (int ch) const;   // the selected tracks (rack order) when ch is one of them, else just ch
    int selectedCount() const;
    Ui24RClient* ui24R = nullptr;   // remote physical-input gain, when a console is connected
    bool hasUi24RInput (int ch) const;
    void showUi24RGain (int ch);
    void setMute (int ch, bool on);                 // on ch, or every selected track
    void setBypass (int ch, int slot, bool on);
    juce::String getTooltip() override;   // an insert's latency, after resting on it a second

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    friend class MixerView;
    friend class MainComponent;   // --manual-shots drives menus and dialogs directly
    friend class RemoteLink;      // the open editor (its spectrum comes from the controlled device)
    enum class Part { none, chanNum, chanName, chanGain, chanIn, chanOut, chanSt, chanMute, slotEmpty, slotLabel, slotBody, addRow };
    struct Hit { Part part = Part::none; int row = -1, ch = -1, slot = -1; };

    Hit hitTest (juce::Point<int>) const;
    juce::Rectangle<int> chanRect (int row) const { return { PAD, PAD + row * rowH() + (cardH() - chanH()) / 2, chanW(), chanH() }; }
    juce::Rectangle<int> stripRect (int row) const { return { stripX(), PAD + row * rowH(), stripW(), cardH() }; }
    juce::Rectangle<int> slotRect (int row, int s) const   // may lie outside the strip when it's scrolled
    {
        return { stripX() + s * (fxW() + GAP) - juce::roundToInt (stripScroll (engine.order[(size_t) row])), stripRect (row).getY(), fxW(), cardH() };
    }
    float stripScroll (int ch) const { return ch >= 0 && ch < (int) scrollX.size() ? scrollX[(size_t) ch] : 0.0f; }
    float maxStripScroll (int ch) const { return (float) juce::jmax (0, engine.channel (ch).slots.size() * (fxW() + GAP) - GAP - stripW()); }
    void scrollStrip (int ch, float delta);
    juce::Rectangle<int> meterRect (int row) const
    {
        const auto c = chanRect (row);
        if (c.getHeight() > 80)   // the square card: a tall meter down its right side, under the name
            return { c.getRight() - 20, c.getY() + 31, 14, c.getHeight() - 38 };   // ends level with the MUTE key
        return c.withTrimmedLeft (c.getWidth() - 36).reduced (0, 4).withTrimmedRight (4);
    }

    void paintChannel (juce::Graphics&, int row);
    void paintSlot (juce::Graphics&, int row, int s);
    void paintMeters (juce::Graphics&, int row);
    void showIOMenu (int ch, bool input);
    void showChannelMenu (int ch);
    void showSlotMenu (int ch, int s);
    void showInsertAddMenu (int ch, int slot);   // the empty + : a plugin, or a manual send to an aux
    void showSendMenu (int ch, std::function<void()> onChanged = {});   // the touch channel screen's Adicionar send button
    void toggleStereo (int ch);
    void startRename (int row);
    void finishRename (bool commit);
    void askName (const juce::String& title, const juce::String& initial, std::function<void (juce::String)>);
    juce::String ioLabel (const Channel&, bool input) const;
    juce::Point<int> toDesign (juce::Point<int>) const;
    void repaintDesign (juce::Rectangle<int>);
    void showOverlay (juce::Component&);
    void deleteTrack (int ch);
    void deleteSelectedTracks();

    Engine& engine;
    ThumbStore& thumbs;
    Favourites favourites;
    // the open plugin editor (one at a time, shown in an overlay)
    juce::Component::SafePointer<Overlay> editorOverlay;
    juce::Component::SafePointer<EditorPanel> editorPanel;
    juce::int64 editorKey = -1;
    static juce::int64 keyOf (int ch, int slot) { return (juce::int64) ch * 1000000 + slot; }
    std::unique_ptr<PluginPicker> picker;
    std::map<juce::String, juce::Image> slotStills;   // card stills scaled to their slot, keyed by plugin and size
    std::set<juce::String> stillAsked;   // controlling: the PC stills already asked for
    juce::Image slotStill (const juce::PluginDescription&, juce::Rectangle<int> slot);
    float pixelScale = 0.0f;   // physical pixels per design unit, from the last paint (the cards are baked at it)
    float bakeScale() const;
    // the whole insert card but its text: still (or a plain card), dimmed when bypassed, the ribbon, the colour bar, the frame
    juce::Image slotCard (const juce::PluginDescription&, juce::Rectangle<int>, bool on, int colour);
    juce::Image stripFade (int height, bool left);   // the edge fade and its chevron, cached
    std::map<juce::String, juce::Image> stripFades;
    std::unique_ptr<ChainBrowser> chains;
    InlineNameEditor nameEditor;
    int renamingCh = -1;
    float scale = 1.0f;
    std::vector<float> meterL, meterR, scrollX;   // per channel, grown as channels are added
    void fitChannelState();
    Hit pressed;
    bool draggingSlot = false, draggingRow = false, draggingStrip = false;
    bool draggingPan = false;   // dragging a channel card pans the rack (reorder starts on the coloured number)
    bool doubleClickHandled = false;
    int panStart = 0;
    bool dragCopy = false;   // the insert drag started with Alt: a copy on release, not a move
    float stripDragStart = 0;

    // touch mode: a tap acts, a swipe scrolls (up/down: the rack; sideways: that track's inserts) and keeps
    // gliding, a long press opens the menu or, if the finger then moves, picks the card or track up to reorder
    enum class Gesture { none, pending, vertical, sideways, reorder, marquee };
    Gesture gesture = Gesture::none;
    bool longPressed = false, stoppedGlide = false;
    int pressToken = 0;
    float swipeOrigin = 0.0f;
    juce::Rectangle<int> marquee;   // touch: the transparent blue multi-select box
    juce::Point<int> marqueeStart;
    struct SwipeSample { double ms; float pos; };
    std::vector<SwipeSample> swipeSamples;
    struct Glide : public juce::Timer
    {
        std::function<bool (double ms)> step;   // returns false when it's done
        double last = 0;
        void start (std::function<bool (double)> s) { step = std::move (s); last = juce::Time::getMillisecondCounterHiRes(); startTimerHz (60); }
        void timerCallback() override
        {
            const double now = juce::Time::getMillisecondCounterHiRes();
            const double dt = now - last;
            last = now;
            if (step == nullptr || ! step (dt)) stopTimer();
        }
    } glide;
    void mouseUpDesktop (const juce::MouseEvent&);
    void touchDown (const juce::MouseEvent&);
    void touchDrag (const juce::MouseEvent&);
    void touchUp (const juce::MouseEvent&);
    void tap (const Hit&, const juce::MouseEvent&);
    float swipeVelocity() const;   // px per ms over the last 80 ms
    juce::Viewport* scroller() const { return findParentComponentOfClass<juce::Viewport>(); }
    juce::Point<int> dragPos;
    std::vector<char> selection;
    int anchorRow = -1, mixerAnchorRow = -1;
};

// Mixer view: every track side by side in one horizontally scrolling row. Each strip has its
// inserts as pills (room for ten; more scroll inside the strip: wheel over them, or drag an empty
// one), then a fader (-inf to +12 dB) beside a post-fader meter, and M.
// Insert clicks and menus go through the rack, so both views behave the same.
class MixerView : public juce::Component
{
public:
    MixerView (Engine&, RackView&, ThumbStore&);
    friend class MainComponent;   // the local automation layer drives faders/inserts
    Ui24RClient* ui24R = nullptr;

    static constexpr int PAD = 8, STRIP_W = 108, GAP = 6, HEAD_H = 26, PILL_GAP = 4;   // ribbon 22 + 4
    static constexpr int controlRowsH = 56;   // 24 px control row + 4 px gap + 24 px pan row, with a 4 px top inset
    int visiblePills = 10;   // inserts the strip has room for (fewer, taller ones on a phone); more scroll
    bool showTracks = true, showGroups = true, showBuses = true, showAux = true;   // the top-bar filters (all = "Tudo")
    int activeView = -1;   // a custom view (-1: the filters above decide)
    struct RowInfo { int kind; int index; };   // 0 track, 1 group, 2 bus, 3 master
    std::vector<RowInfo> rows() const
    {
        std::vector<RowInfo> r;
        if (activeView >= 0 && activeView < engine.numViews())
        {
            for (int i = 0; i < engine.visibleChannels; ++i)
                if (engine.viewHas (activeView, 0, engine.order[(size_t) i])) r.push_back ({ 0, i });
            for (int i = 0; i < engine.numGroups(); ++i)
                if (engine.viewHas (activeView, 1, i)) r.push_back ({ 1, i });
            for (int b = 0; b < engine.numBuses(); ++b)
                if (sofBus != b && engine.viewHas (activeView, 2, b)) r.push_back ({ 2, b });
            r.push_back ({ 3, 0 });
            return r;
        }
        if (showTracks) for (int i = 0; i < engine.visibleChannels; ++i) r.push_back ({ 0, i });
        if (showGroups) for (int i = 0; i < engine.numGroups(); ++i) r.push_back ({ 1, i });
        if (showAux) for (int a = 0; a < engine.numAux(); ++a) r.push_back ({ 5, a });
        if (showBuses)
            for (int b = 0; b < engine.numBuses(); ++b)
                if (sofBus != b) r.push_back ({ 2, b });
        if (showBuses && sofMatrix < 0)   // a matrix SOF shows only the SOF'ed matrix, pinned at the right
            for (int m = 0; m < engine.numMatrices(); ++m)
                r.push_back ({ 6, m });
        if (showBuses && (sofBus >= 0 || sofMatrix >= 0) && engine.masterChannel() >= 0)
            r.push_back ({ 4, 0 });     // the Masters filter keeps the Main LR too
        if (! gainMode)
            r.push_back ({ 3, 0 });     // the master (or the selected bus/matrix in SOF) is always the last slot
        return r;
    }
    int rowCount() const
    {
        if (activeView >= 0 && activeView < engine.numViews())
        {
            int n = gainMode ? 0 : 1;   // the master
            for (int i = 0; i < engine.visibleChannels; ++i)
                if (engine.viewHas (activeView, 0, engine.order[(size_t) i])) ++n;
            for (int i = 0; i < engine.numGroups(); ++i)
                if (engine.viewHas (activeView, 1, i)) ++n;
            for (int b = 0; b < engine.numBuses(); ++b)
                if (sofBus != b && engine.viewHas (activeView, 2, b)) ++n;
            return n;
        }
        int n = gainMode ? 0 : 1;   // the master
        if (showTracks) n += engine.visibleChannels;
        if (showGroups) n += engine.numGroups();
        if (showAux) n += engine.numAux();
        if (showBuses) n += engine.numBuses() - (sofBus >= 0 && sofBus < engine.numBuses() ? 1 : 0);
        if (showBuses && sofMatrix < 0) n += engine.numMatrices();
        if (showBuses && (sofBus >= 0 || sofMatrix >= 0) && engine.masterChannel() >= 0) ++n;   // the Main LR, in a bus/matrix SOF
        return juce::jmax (1, n);
    }
    int channelAt (int row) const
    {
        const auto all = rows();
        if (row < 0 || row >= (int) all.size()) return -1;
        const auto& r = all[(size_t) row];
        if (r.kind == 0) return engine.order[(size_t) r.index];
        if (r.kind == 2) return engine.busChannel (r.index);
        if (r.kind == 3) return sofMatrix >= 0 ? engine.matrixChannel (sofMatrix)
                                              : sofBus >= 0 ? engine.busChannel (sofBus) : engine.masterChannel();
        if (r.kind == 4) return engine.masterChannel();
        if (r.kind == 5) return engine.auxChannel (r.index);
        if (r.kind == 6) return engine.matrixChannel (r.index);
        return -1;
    }
    int groupAt (int row) const
    {
        const auto all = rows();
        return row >= 0 && row < (int) all.size() && all[(size_t) row].kind == 1 ? all[(size_t) row].index : -1;
    }
    int rowForChannel (int ch) const;
    int contentWidth() const { return PAD + rowCount() * (STRIP_W + GAP) + PAD; }
    void updateSize (int viewportWidth, int viewportHeight);
    void tickMeters (juce::Rectangle<int> visibleArea);
    void repaintChannels (const std::vector<int>& chans);   // only the strips whose channel is listed
    int sofBus = -1;   // sends on fader: the bus slot whose send levels the track faders show (-1 = main)
    juce::Component::SafePointer<juce::Component> insertOverlay;   // the current insert-tabs modal, if any
    int sofMatrix = -1;   // matrix SOF: the Main LR and every bus fader show their send into this matrix
    bool matrixSofBar = false;   // the SOF row is showing the matrices instead of Main/buses
    int insertCardHeight() const { return pillH(); }   // the dialogs use the same card size as the mixer's inserts
    void showInsertList (int ch, int selectSlot = -1);   // touch mixer: the colour ribbon opens every insert in a modal
    bool dragStartsOnControl (juce::Point<int> p) const;   // touch: don't scroll the mixer when a strip control is grabbed
    bool gainMode = false;   // top-bar GAIN: track faders control the console's physical input gain
    void showMuteGroupBinder (int group);
    void openGroupBinder (int group);
    void showAuxSendModal (int ch, int aux);
    void commitRename() { finishRename (true); }       // e.g. when switching to the rack

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void moved() override;   // the viewport scrolled: the pinned master needs its old and new places repainted

    static float faderPosToDb (float pos);   // 0..1 -> dB, -100 for -inf
    static float dbToFaderPos (float db);

private:
    enum class Part { none, head, tab, pill, fader, mute, add, pan, tap, out, in, pafl };
    struct Hit { Part part = Part::none; int row = -1, ch = -1, slot = -1, group = -1, aux = -1; };
    Hit hitTest (juce::Point<int>) const;

    // an insert being dragged: the strip under the cursor and the place in it (another strip: the plugin moves there)
    struct DropTarget { int row = -1, ch = -1, slot = -1; };
    DropTarget dropTargetFor (juce::Point<int> pos) const;

    juce::Rectangle<int> stripRect (int row) const
    {
        if (! gainMode && row == rowCount() - 1)   // the master (or the SOF bus): pinned at the visible right edge
        {
            const auto* vp = findParentComponentOfClass<juce::Viewport>();
            const int visibleW = vp != nullptr ? vp->getMaximumVisibleWidth() : getWidth();
            const int scrollX = vp != nullptr ? vp->getViewPositionX() : 0;
            return { scrollX + visibleW - PAD - STRIP_W, PAD, STRIP_W, getHeight() - 2 * PAD };
        }
        return { PAD + row * (STRIP_W + GAP), PAD, STRIP_W, getHeight() - 2 * PAD };
    }
    bool touchStripLayout (int row) const { return touchUi() && groupAt (row) < 0; }
    bool canPafl (int row) const
    {
        const int ch = channelAt (row);
        return ch >= 0 && ! engine.isBus (ch) && ! engine.isAux (ch)
               && ! engine.isMatrix (ch) && ! engine.isMaster (ch);
    }
    juce::Rectangle<int> sourceRect (int row) const
    {
        auto s = stripRect (row);
        return { s.getX() + 6, s.getY() + 36, s.getWidth() - 12, 30 };   // below the track name
    }
    juce::Rectangle<int> paflRect (int row) const
    {
        if (touchStripLayout (row))
        {
            auto s = stripRect (row);
            return { s.getX() + 6, s.getY() + 104, s.getWidth() - 12, 30 };
        }
        auto m = muteRect (row);   // the right half of the bottom M row
        const int w = (m.getWidth() - 4) / 2;
        return { m.getRight() - w, m.getY(), w, m.getHeight() };
    }
    juce::Rectangle<int> muteKeyRect (int row) const
    {
        if (! touchUi() && canPafl (row))
        {
            auto m = muteRect (row);
            return { m.getX(), m.getY(), (m.getWidth() - 4) / 2, m.getHeight() };
        }
        return muteRect (row);
    }
    juce::Rectangle<int> bottomNameRect (int row) const
    {
        auto s = stripRect (row);
        return { s.getX() + 6, s.getBottom() - 30, s.getWidth() - 12, 30 };
    }
    juce::Rectangle<int> tabRect (int row) const
    {
        if (touchUi())   // every touch strip, groups included, uses the same name ribbon
        {
            auto s = stripRect (row);
            return { s.getX() + 6, s.getY() + 2, s.getWidth() - 12, 30 };
        }
        return stripRect (row).removeFromTop (22);
    }
    // the inserts take 60% of the strip below its name, the fader section the other 40%
    // touch: each insert is one label row, the same height as the PRE/POST button (no stills), so the fader gets the room
    int pillH() const
    {
        if (touchUi()) return 18;
        return juce::jmax (18, (int) ((float) (getHeight() - 2 * PAD - HEAD_H) * 0.6f - (visiblePills - 1) * PILL_GAP) / visiblePills);
    }
    int headH() const { return touchUi() ? 24 : HEAD_H; }   // touch: the colour ribbon carries the name
    juce::Rectangle<int> pillsArea (int row) const   // where the pills show; more scroll inside it
    {
        if (touchUi()) return {};   // touch has no insert row: the colour ribbon opens the modal
        auto r = stripRect (row).reduced (5, 0);
        return { r.getX(), r.getY() + HEAD_H, r.getWidth(), visiblePills * (pillH() + PILL_GAP) - PILL_GAP };
    }
    juce::Rectangle<int> pillRect (int row, int s) const
    {
        const auto a = pillsArea (row);
        return { a.getX(), a.getY() + s * (pillH() + PILL_GAP) - juce::roundToInt (pillScroll (channelAt (row))), a.getWidth(), pillH() };
    }
    float pillScroll (int ch) const { return ch >= 0 && ch < (int) scrollY.size() ? scrollY[(size_t) ch] : 0.0f; }
    std::vector<int> auxSendSlots (int ch) const
    {
        std::vector<int> out;
        if (ch < 0 || ch >= engine.numChannels()) return out;
        for (int a = 0; a < engine.numAux(); ++a)
            if (engine.hasAuxSend (ch, a)) out.push_back (a);
        return out;
    }
    int pillCount (int ch) const
    {
        if (ch < 0 || ch >= engine.numChannels()) return 0;
        return engine.channel (ch).slots.size() + (int) auxSendSlots (ch).size();
    }
    float maxPillScroll (int ch) const { return (float) juce::jmax (0, pillCount (ch) * (pillH() + PILL_GAP) - PILL_GAP - pillsArea (0).getHeight()); }
    void scrollPills (int ch, float delta);
    juce::Rectangle<int> lowerRect (int row) const   // fader, meter and M below the pills
    {
        auto r = stripRect (row).reduced (5, 0);
        const int insertsH = touchUi() ? 0 : visiblePills * (pillH() + PILL_GAP) - PILL_GAP;
        return r.withTrimmedTop (headH() + insertsH + 6).withTrimmedBottom (6);
    }
    juce::Rectangle<int> muteRect (int row) const
    {
        if (touchStripLayout (row))
        {
            auto s = stripRect (row);
            return { s.getX() + 6, s.getY() + 70, s.getWidth() - 12, 30 };
        }
        return lowerRect (row).removeFromBottom (24);
    }
    juce::Rectangle<int> dbRect (int row) const
    {
        if (touchStripLayout (row))
        {
            auto s = stripRect (row);
            return { s.getX() + 6, s.getY() + 172, s.getWidth() - 12, 30 };
        }
        return lowerRect (row).withTrimmedBottom (28).removeFromBottom (24);   // same height as the M key
    }
    bool hasPan (int row) const
    {
        const int ch = channelAt (row);
        return ch >= 0 && ! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMatrix (ch);
    }
    bool matrixSource (int ch) const
    {
        return sofMatrix >= 0 && ch >= 0 && (engine.isMaster (ch) || engine.isBus (ch));
    }
    juce::Rectangle<int> panRect (int row) const
    {
        if (touchStripLayout (row))
        {
            auto s = stripRect (row);
            return { s.getX() + 6, s.getY() + 138, s.getWidth() - 12, 30 };
        }
        auto r = lowerRect (row).withTrimmedTop (4).withHeight (24);
        if (hasIO (row) || hasTap (row)) r.translate (0, 28);   // 4 px breathing room under IN/OUT or PRE/POST
        return r;
    }
    juce::Rectangle<int> panCapRect (int row) const
    {
        const int ch = channelAt (row);
        if (ch < 0) return {};
        const auto pr = panRect (row);
        const float pan = engine.channel (ch).pan.load (std::memory_order_relaxed);
        const int cx = pr.getX() + juce::roundToInt ((pan + 1.0f) * 0.5f * (float) pr.getWidth());
        return { cx - 6, pr.getY() - 3, 12, pr.getHeight() + 6 };
    }
    bool hasTap (int row) const
    {
        const int ch = channelAt (row);
        if (matrixSource (ch)) return true;   // a Main/bus strip in a matrix SOF: its PRE/POST send tap
        return sofBus >= 0 && sofMatrix < 0 && ch >= 0 && ! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMatrix (ch);
    }
    juce::Rectangle<int> tapRect (int row) const
    {
        if (touchStripLayout (row)) return paflRect (row);
        return lowerRect (row).withTrimmedTop (4).withHeight (24);
    }
    bool hasOut (int row) const
    {
        if (touchStripLayout (row)) return false;   // the source label on top handles it
        const int ch = channelAt (row);
        if (matrixSource (ch)) return false;   // the PRE/POST key takes its place
        return ch >= 0 && (engine.isBus (ch) || engine.isAux (ch) || engine.isMatrix (ch));
    }
    juce::Rectangle<int> outRect (int row) const
    {
        return lowerRect (row).withTrimmedTop (4).withHeight (24);
    }
    bool hasIO (int row) const
    {
        if (touchStripLayout (row)) return false;   // the source label on top opens the I/O menu
        const int ch = channelAt (row);
        return sofBus < 0 && ! matrixSource (ch) && ch >= 0
               && ! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMatrix (ch);
    }
    juce::Rectangle<int> inRect (int row) const
    {
        auto r = lowerRect (row).withTrimmedTop (4).withHeight (24);
        return r.withWidth (juce::jmax (20, (r.getWidth() - 4) / 2));
    }
    juce::Rectangle<int> outTrackRect (int row) const
    {
        auto r = lowerRect (row).withTrimmedTop (4).withHeight (24);
        const int w = juce::jmax (20, (r.getWidth() - 4) / 2);
        return r.withTrimmedLeft (r.getWidth() - w);
    }
    juce::Rectangle<int> faderTrack (int row) const   // the range the cap's centre travels
    {
        if (touchStripLayout (row))
        {
            auto s = stripRect (row);
            const int y = s.getY() + 206, bottom = s.getBottom() - 34;
            return { s.getX() + 38, y, 6, juce::jmax (20, bottom - y) };
        }
        auto lower = lowerRect (row);
        // the same two control rows on every strip: tracks (IO/PRE + pan), buses/aux (OUT + spacer),
        // master and groups (two spacers) -- so every fader starts and ends at the same place
        lower.removeFromTop (controlRowsH);
        auto r = lower.withTrimmedBottom (28 + 22).reduced (0, 10);
        return { r.getX() + 38, r.getY(), 6, r.getHeight() };
    }
    // the cap travels with its edge inside the groove: at -inf its bottom sits at the groove's end (close to the
    // dB read-out) instead of hanging over it, and the scale follows the same mapping
    static constexpr float capHeight = 52.0f;
    static int capYFor (const juce::Rectangle<int>& track, float pos)
    {
        return track.getBottom() - juce::roundToInt (capHeight * 0.5f
                    + juce::jlimit (0.0f, 1.0f, pos) * juce::jmax (0.0f, (float) track.getHeight() - capHeight));
    }
    static float posForCapY (const juce::Rectangle<int>& track, int y)
    {
        return juce::jlimit (0.0f, 1.0f, ((float) track.getBottom() - capHeight * 0.5f - (float) y)
                                            / juce::jmax (1.0f, (float) track.getHeight() - capHeight));
    }
    juce::Rectangle<int> faderArea (int row) const { return faderTrack (row).expanded (16, 10); }
    juce::Rectangle<int> meterRect (int row) const
    {
        const auto t = faderTrack (row);
        return { t.getRight() + 18, t.getY(), stripRect (row).getRight() - 9 - (t.getRight() + 18), t.getHeight() };
    }

    void paintStrip (juce::Graphics&, int row);
    void paintGroupStrip (juce::Graphics&, int group, int row);
    juce::Rectangle<int> groupPlusRect (int row) const
    {
        const int g = groupAt (row);
        return groupCardRect (row, g >= 0 ? (int) engine.group (g).members.size() : 0);
    }
    juce::Rectangle<int> groupMemberArea (int row) const
    {
        return pillsArea (row);
    }
    float groupScrollFor (int group) const
    {
        return group >= 0 && group < (int) groupScroll.size() ? groupScroll[(size_t) group] : 0.0f;
    }
    float maxGroupScroll (int group) const
    {
        const int n = group >= 0 && group < engine.numGroups() ? (int) engine.group (group).members.size() + 1 : 0;   // + the +
        return (float) juce::jmax (0, n * (pillH() + PILL_GAP) - PILL_GAP - groupMemberArea (0).getHeight());
    }
    juce::Rectangle<int> groupCardRect (int row, int i) const
    {
        const auto a = groupMemberArea (row);
        return { a.getX(), a.getY() + i * (pillH() + PILL_GAP) - juce::roundToInt (groupScrollFor (groupAt (row))),
                 a.getWidth(), pillH() };
    }
    void setGroupFromY (int group, int y, int row);
    juce::Rectangle<int> groupFaderTrack (int row) const
    {
        auto t = faderTrack (row);
        t.setX (stripRect (row).getCentreX() - t.getWidth() / 2);   // the group's fader is centred
        return t;
    }
    void startRename (int row);     // in place, like the rack
    void finishRename (bool commit);
    void paintPill (juce::Graphics&, int row, int s);
    void paintAuxPill (juce::Graphics&, int row, int aux);
    void showAuxSendMenu (int ch, int aux);
    void paintMeter (juce::Graphics&, int row);
    void showBusMenu (int ch);
    void paintSelection (juce::Graphics&, int row);
    float faderValue (int ch) const
    {
        if (matrixSource (ch)) return engine.matrixSendLevel (ch, sofMatrix);
        if (sofBus >= 0 && ! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMatrix (ch)) return engine.sendLevel (ch, sofBus);
        return engine.channel (ch).gain.load();
    }
    void setFaderValue (int ch, float v)
    {
        if (matrixSource (ch)) engine.setMatrixSend (ch, sofMatrix, v);
        else if (sofBus >= 0 && ! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMatrix (ch)) engine.setSend (ch, sofBus, v);
        else engine.channel (ch).gain = v;
    }
    int gainInputFor (int ch) const;
    float faderPosForChannel (int ch) const;
    float faderDbForChannel (int ch) const;
    void setFaderPosForChannel (int ch, float pos);

    Engine& engine;
    RackView& rack;
    ThumbStore& thumbs;
    std::vector<float> meterL, meterR, scrollY;   // per channel, grown as channels are added
    std::vector<float> groupScroll;               // per group, the member cards' scroll
    juce::Rectangle<int> lastMasterRect;          // the pinned master's last place, to clear it when scrolling
    InlineNameEditor nameEditor;
    int renamingCh = -1, renamingGroup = -1, renamingRow = -1;
    void fitChannelState();
    Hit pressed;
    int pressToken = 0;   // touch: a long press opens a bus's menu unless the finger moves first
    bool draggingPills = false;
    bool draggingRow = false;
    bool draggingView = false;   // dragging a strip's body pans the mixer instead of reordering it
    bool doubleClickHandled = false;   // the second press already did the double-click action
    int viewDragStart = 0;
    bool draggingInsert = false;
    bool insertCopy = false;   // that drag started with Alt: a copy on release
    juce::Point<int> rowDragPos;
    juce::Point<int> insertDragPos;
    float pillDragStart = 0;
    std::vector<std::pair<int, float>> dragStart;   // (channel, fader position) of every track the drag moves
    int dragStartY = 0, groupDragDownY = 0;
    int panDragDownX = 0;
    float panDragStartValue = 0.0f;
    void setGain (const std::vector<int>& chans, float db);
};

class MixerView;

// the SOF row above the mixer: Main + every bus, plus a new-bus button
class BusBar;

// Runs a sequence of steps on the message thread; each step returns the ms to wait before the
// next one, or -1 when it's finished.
class StepRunner : private juce::Timer
{
public:
    void start (std::function<int()> s) { step = std::move (s); startTimer (1); }

private:
    void timerCallback() override
    {
        stopTimer();
        const int wait = step ? step() : -1;
        if (wait >= 0)
            startTimer (juce::jmax (1, wait));
    }
    std::function<int()> step;
};

class RemoteLink;
class Overlay;

class MainComponent : public juce::Component, private juce::Timer, private juce::ChangeListener
{
public:
    explicit MainComponent (Engine&);    ~MainComponent() override;
    void resized() override;
    void paint (juce::Graphics&) override;

    void openPluginManager (bool scanNow);
    bool hasOpenEditor() const { return rack.editorOpen(); }   // a plugin's own window would cover a menu drawn inside
    void openStartupPlugin (const juce::String& nameContains);
    void openSessionFile (const juce::File& f) { openSession (f); }
    void runStress (const juce::File& config);     // AutoTasks.cpp
    void stressButton();                           // the in-app load test: score and a safe plugin count (AutoTasks.cpp)
    std::function<void (const juce::String&)> stressReport;   // --test-stress: the result to a file, no dialogs
    void captureStills (bool quitWhenDone);
    void captureAllStills (const juce::File& logFile) { captureLibrary (false, logFile, true); }
    void captureLibrary (bool everything, const juce::File& logFile, bool quitWhenDone);
    void showPluginManager();
    void showAbout();
    void showRecorder();                  // multitrack recording of the inputs (RecordPanel.cpp)
    void showRemote();                    // remote control: be controlled, or control another device
    void showUi24R();                     // Soundcraft UI24R network console: connection and physical input gain
    void showChat();                      // embedded OpenCode Go assistant that can drive LiveRig
    void chatSend (const juce::String& text);   // automation/test entry for the open chat panel
    void chatPtt (bool down);             // automation/test entry for push-to-talk
    void showConsoleProfile (int index);  // catalogue entry for every family/model (RemoteLink.cpp)
    void requestRemoteStill (const juce::PluginDescription&);   // controlling: ask the PC for an insert's still
    void hostForTest (const juce::File& dump);   // --remote-host: controllable on 127.0.0.1
    void testLink (const juce::File& report);
    void recordEditorFrames (const juce::File& folder, const juce::String& first, const juce::String& second);
    void remoteShots (const juce::File& folder);                           // --test-link: control the --remote-host one
    std::function<void (bool halted)> onHalt;   // the window: stop or resume GPU drawing (the controlled device)
    juce::String recordingStatus() const; // "● 00:12:31" while a take runs, else empty
    void manualShots (const juce::File& folder);   // renders every screen of the manual to PNGs (ManualShots.cpp)   // About (About.cpp)   // folders, rescan, capture stills and latency (PluginManager.cpp)
    static inline bool skipAutosave = false;       // automated runs leave the user's rig and settings alone
    void removeUnloadedPlugins();                  // every OFFLINE slot, packed out of its strip
    // Local automation layer (--control): a loopback JSON socket for tests and LLM agents.
    bool startAutomation (int port);
    void stopAutomation();
    juce::var automationState();                   // message thread
    juce::var automationAction (const juce::var& request);   // message thread
    juce::String automationRead (const juce::String& what, const juce::String& target, int limit);   // compact chat reads
    juce::String automationCommand (const juce::String& script);   // compact command language for LLM chat
    int automationChannelFor (const juce::String& target) const;  // name/id resolution for chat commands
    void showStartupDashboard();   // welcome menu shown on launch

private:
    friend class RackView;
    friend class StartupDashboard;
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void showAudioSettings();
    void showMatrix();
    bool keyPressed (const juce::KeyPress&) override;
    void showSessionMenu();
    juce::PopupMenu buildSessionMenu (juce::StringArray& recent);   // the session items, as a submenu of the Menu
    void handleSessionChoice (int r, const juce::StringArray& recent);
    void confirmDiscard (std::function<void()> then);
    void newSession();
    void openSessionDialog();
    void openSession (const juce::File&);
    void saveSession (std::function<void()> then);
    void saveSessionAs (std::function<void()> then);
    void setSessionFile (const juce::File&);
    void autoRoute();
    void tracksChanged();
    void showLoadErrors (const juce::StringArray& errors);   // the failed-plugin list, with a cleanup action

    Engine& engine;
    ThumbStore thumbs;
    RackView rack;
    MixerView mixer;
    juce::Viewport viewport, mixerViewport;
    std::unique_ptr<TouchScroller> mixerScroller;   // touch: sideways glide for the mixer
    std::unique_ptr<juce::Component> busBar;        // Main + bus buttons above the mixer strips
    static constexpr int busBarHeight = 64;
    bool mixerShown = false;
    void showPhoneMenu();
    void showMuteGroupsMenu();
    void showAddItemsDialog();
    void showMixer (bool);
    void setGainMode (bool on);
    bool gainMode = false;   // top-bar GAIN: mixer faders control UI24R preamp gain
    void showSendsMenu();   // the bus list: Main, each bus, New bus
    void setSofBus (int busSlot);
    void setSofMatrix (int slot);
    void showMatrixSofDialog();
    void newTrack();
    void addGroup();
    void addGroupsPrompt();
    void addAux();
    void showViewsPanel();
    void applyView (int view);
    void openViewEditor (int view);
    void newViewAndEdit();
    void setMixerFilter (bool tracks, bool groups, bool buses, bool aux);
    void updateSafeArea();
    juce::BorderSize<int> safe;   // Android: the status bar (top) and navigation bar (bottom) strips
    juce::TextButton audioBtn { "Áudio"_t }, pluginsBtn { "Plugins" }, sessionBtn { "Sessão"_t },
        routeBtn { "Rotear 1:1"_t }, matrixBtn { "I/O" }, recordBtn { "Gravar"_t }, stressBtn { "Stress" }, remoteBtn { "Remoto" }, menuBtn { "Menu" }, rackBtn { "Rack" }, mixerBtn { "Mixer" }, viewBtn { "Rack" }, tracksFilterBtn { "Tracks" }, groupsFilterBtn { "Groups" }, busesFilterBtn { "Masters" }, auxFilterBtn { "Aux" }, allFilterBtn { "Tudo"_t }, viewsBtn { "Views" }, addTracksBtn { "Adicionar canais"_t }, chainsBtn { "Chains" };
    juce::TextButton muteGroupsBtn { "Mute groups"_t }, matricesBtn { "Matrizes"_t }, paflBtn { "PAFL" }, statusBtn { "i" };
    juce::TextButton gainBtn { "GAIN" };
    std::unique_ptr<juce::ShapeButton> consoleLed;   // blinking green console in the top bar while connected
    bool consoleBlinkOn = false;
    juce::String status, captureStatus;
    bool capturing = false, stressing = false;
    std::unique_ptr<juce::ShapeButton> gearBtn;   // Android/touch: the only top-bar control, opens every action
    std::unique_ptr<juce::Component> captureShield;   // over the rig while capturing: click or Esc stops
    int tick = 0;
    bool hadModal = false;   // a menu/dialog was open last tick: repaint the window once when it closes
    bool chatShortcutDown = false;   // Ctrl+Alt+C: opens the chat from anywhere in the app
    bool groupFlash = false;   // the blink phase of the mute-group M buttons, to repaint only when it changes
    bool fineBlinkOn = false;  // the FINE MODE badge's blink phase
    bool paflBlinkOn = false, paflWasAny = false;   // the top-bar PAFL clear key
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<juce::PropertiesFile> scanProps;
    juce::Component::SafePointer<MatrixPanel> matrix;   // set while the matrix overlay is open
    juce::File sessionFile;
    StepRunner runner;
    std::unique_ptr<Ui24RClient> ui24r;
    std::unique_ptr<AutomationServer> automation;
    juce::TooltipWindow tooltips { this, 1000 };   // shown after a second's rest
    // remote control (RemoteLink.cpp)
    friend class RemoteLink;
    friend class RemotePanel;
    void setControlledUi (bool on, const juce::String& by);   // the still screen while another device controls this one
    void setControllingUi (bool on);
    void remoteStress (const juce::String& chainText);        // the controller asked for the stress test
    bool showRemoteAudioSettings();
    bool openRemotePluginWindow (int ch, int slot);   // controlling: a plugin this device can't run, from the controlled PC
    double dspLoad() const;   // this device's DSP load, or the controlled device's
    juce::File stressChain;   // a chain for the next stress test (one sent by the controller)
    juce::String remoteNote;  // the controller's name while this device is controlled (the REMOTE badge)
    std::function<void()> stressStop;   // while a stress test runs: stop it
    juce::Component::SafePointer<Overlay> stressWaiting, remoteWindow;   // remoteWindow: a PC plugin's streamed window
    double remoteWindowAt = 0.0;
    bool remoteBlinkOn = false;   // the top-bar REMOTE badge's blink phase
    std::unique_ptr<RemoteLink> link;   // last: it goes first, while the rest is still there
};
