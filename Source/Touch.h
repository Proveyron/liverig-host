#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <utility>

// A single-line text field whose text is vertically centred in whatever height it is given.
// TextEditor positions text from a fixed top indent; this keeps the baseline centred after every resize.
class CentredTextEditor : public juce::TextEditor
{
public:
    void resized() override
    {
        if (updatingIndent) return;
        juce::TextEditor::resized();
        const auto h = getHeight();
        if (h <= 0) return;
        const int top = juce::jmax (0, (h - juce::roundToInt (getFont().getHeight())) / 2);
        if (top != getTopIndent())
        {
            updatingIndent = true;
            setIndents (getLeftIndent(), top);
            updatingIndent = false;
            juce::TextEditor::resized();
        }
    }

private:
    bool updatingIndent = false;
};

// true while a finger is scrolling/gliding: strip controls never react to a scroll gesture
inline bool& scrollGestureActive() { static bool on = false; return on; }
// set while a strip control is being dragged: the touch scroller must not move the view as well
inline bool& blockedTouchScroll() { static bool on = false; return on; }

// Touch mode: Android, and the --tablet preview on the PC. No on-screen keyboard ever opens (no search
// boxes, names and numbers are picked from lists), and the plugin picker shows cards.
inline bool& touchUi()
{
   #if JUCE_ANDROID
    static bool on = true;
   #else
    static bool on = false;
   #endif
    return on;
}

// Touch mode's scrolling for a viewport: the content follows the finger (measured on the screen, so it doesn't
// fight the moving content), and a flick keeps gliding and slows down; a touch stops it. Children still get
// their mouse events: one that was dragged reports mouseWasDraggedSinceMouseDown() and should not act as a tap.
class TouchScroller : private juce::MouseListener, private juce::Timer
{
public:
    explicit TouchScroller (juce::Viewport& v, bool horizontal = false,
                            std::function<bool (const juce::MouseEvent&)> startDrag = {})
        : vp (v), horizontal (horizontal), allowStart (std::move (startDrag))
    {
        vp.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
        vp.addMouseListener (this, true);
    }
    ~TouchScroller() override { vp.removeMouseListener (this); }

private:
    void mouseDown (const juce::MouseEvent& e) override
    {
        blocked = allowStart && ! allowStart (e);   // a fader/pan/key drag is not a scroll gesture
        scrollGestureActive() = false;
        stopTimer();
        dragging = false;
        samples.clear();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (blocked || blockedTouchScroll()) return;
        const int d = horizontal ? e.getScreenX() - e.getMouseDownScreenX() : e.getScreenY() - e.getMouseDownScreenY();
        if (! dragging)
        {
            if (std::abs (d) < 10) return;
            dragging = true;
            scrollGestureActive() = true;
            anchor = (horizontal ? vp.getViewPositionX() : vp.getViewPositionY()) + d;   // no jump when the scroll starts
        }
        if (horizontal) vp.setViewPosition (anchor - d, vp.getViewPositionY());
        else vp.setViewPosition (vp.getViewPositionX(), anchor - d);
        samples.push_back ({ juce::Time::getMillisecondCounterHiRes(), (double) (horizontal ? e.getScreenX() : e.getScreenY()) });
        if (samples.size() > 32) samples.erase (samples.begin(), samples.begin() + 16);
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        blockedTouchScroll() = false;
        if (! dragging || samples.size() < 2) { scrollGestureActive() = false; return; }
        const auto& last = samples.back();
        auto first = samples.begin();
        for (auto it = samples.begin(); it != samples.end(); ++it)
            if (last.ms - it->ms <= 80.0) { first = it; break; }
        const double dt = last.ms - first->ms;
        velocity = dt > 1.0 ? -(last.pos - first->pos) / dt : 0.0;   // px per ms
        if (std::abs (velocity) > 0.05)
        {
            lastTick = juce::Time::getMillisecondCounterHiRes();
            startTimerHz (120);
        }
        else
            scrollGestureActive() = false;
    }
    void timerCallback() override
    {
        const double now = juce::Time::getMillisecondCounterHiRes(), dt = now - lastTick;
        lastTick = now;
        const int before = horizontal ? vp.getViewPositionX() : vp.getViewPositionY();
        position = (before == lastPos ? position : (double) before) + velocity * dt;
        if (horizontal) vp.setViewPosition (juce::roundToInt (position), vp.getViewPositionY());
        else vp.setViewPosition (vp.getViewPositionX(), juce::roundToInt (position));
        lastPos = horizontal ? vp.getViewPositionX() : vp.getViewPositionY();
        velocity *= std::pow (0.9965, dt);   // friction
        if (std::abs (velocity) < 0.02 || (lastPos == before && std::abs (velocity * dt) >= 1.0))
        {
            stopTimer();
            scrollGestureActive() = false;
            blockedTouchScroll() = false;
        }
    }

    struct Sample { double ms, pos; };
    juce::Viewport& vp;
    bool horizontal = false;
    std::function<bool (const juce::MouseEvent&)> allowStart;
    bool blocked = false;
    std::vector<Sample> samples;
    bool dragging = false;
    int anchor = 0, lastPos = -1;
    double velocity = 0.0, position = 0.0, lastTick = 0.0;
};
