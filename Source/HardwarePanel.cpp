#include "HardwarePanel.h"
#include "BinaryData.h"
#include <complex>
#include <deque>
#include <map>
#include "../plugins/analog/AnalogKit.h"

using namespace juce;

namespace hw
{
namespace
{
constexpr float earW = 34.0f;

Colour shade (Colour c, float amount) { return amount >= 0 ? c.brighter (amount) : c.darker (-amount); }

// the panels' printing: Barlow Semi Condensed (the condensed, DIN-like lettering of studio hardware), built in so it
// is the same on the PC and the phone; Share Tech Mono for the digital readouts
Typeface::Ptr panelFace (int which)   // 0 medium, 1 bold, 2 mono
{
    static const Typeface::Ptr faces[] = {
        Typeface::createSystemTypefaceFor (BinaryData::BarlowSemiCondensedMedium_ttf, (size_t) BinaryData::BarlowSemiCondensedMedium_ttfSize),
        Typeface::createSystemTypefaceFor (BinaryData::BarlowSemiCondensedBold_ttf, (size_t) BinaryData::BarlowSemiCondensedBold_ttfSize),
        Typeface::createSystemTypefaceFor (BinaryData::ShareTechMonoRegular_ttf, (size_t) BinaryData::ShareTechMonoRegular_ttfSize),
    };
    return faces[jlimit (0, 2, which)];
}

// bold and the model names (serif before) in Barlow Bold, the rest in Medium; a condensed face reads a touch bigger
Font font (float size, bool bold = false, bool serif = false)
{
    return Font (FontOptions (panelFace (bold || serif ? 1 : 0)).withHeight (size * 1.12f));
}

//==============================================================================
class Editor : public AudioProcessorEditor, private Timer
{
public:
    Editor (AudioProcessor& p, const Spec& s, const lr::Meters* m) : AudioProcessorEditor (p), spec (s), meters (m)
    {
        params = p.getParameters();
        controls = spec.controls;
        applyPage();
        layout = s.layout;
        needles.assign (controls.size(), 0.0f);
        for (size_t i = 0; i < controls.size(); ++i)   // meters start where they read, not at the stop
            if (controls[i].kind == Control::vu)
                needles[i] = meterTarget (controls[i]);
        setResizable (true, false);
        setResizeLimits (jmin (200, spec.w / 4), jmin (150, spec.h / 4), 8000, 8000);   // any shape: the panel lays out for it, or the faceplate fills it
        setSize (s.w, s.h);   // the design's size (a responsive panel has already laid out for the limits)
        if (meters != nullptr && wantsSpectrum) analyse();   // the RTA shows what is playing at once
        startTimerHz (30);
    }

    // the plugin must forget its editor before it goes (the VST3 wrappers do the same); otherwise it hands the
    // deleted one back next time and the window opens wrong
    ~Editor() override { processor.editorBeingDeleted (this); }

    void paint (Graphics& g) override
    {
        // the faceplate is cached at the screen's real pixel density (a phone has ~3 pixels per point),
        // so the printing stays sharp; it's drawn back scaled 1:1 onto the physical pixels
        const float density = jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
        const int pw = jmax (1, roundToInt ((float) getWidth() * density)), ph = jmax (1, roundToInt ((float) getHeight() * density));
        if (background.getWidth() != pw || background.getHeight() != ph)
        {
            background = Image (spec.bare ? Image::ARGB : Image::RGB, pw, ph, true);
            const auto t = toScreen().scaled ((float) pw / (float) jmax (1, getWidth()));
            if (spec.bare)
            {
                Graphics bg (background);
                bg.addTransform (t);
                paintFace (bg);
            }
            else
            {
                { Graphics bg (background); bg.addTransform (t); paintFaceBase (bg); }
                multiplyMetal (background);   // between the paint and the printing: the VU dials, scales and screws stay clean
                { Graphics bg (background); bg.addTransform (t); paintFaceTop (bg); }
            }
        }
        g.drawImage (background, getLocalBounds().toFloat());
        g.addTransform (toScreen());
        paintFaderSpectrum (g);
        // only the controls that reach into the area being repainted (a moving needle repaints just its meter)
        const auto clip = g.getClipBounds().toFloat();
        for (size_t i = 0; i < controls.size(); ++i)
            if (boundsOf (controls[i]).intersects (clip))
                paintControl (g, controls[i], (int) i);
        auto showsBubble = [&] (int i) { const auto k = controls[(size_t) i].kind; return controls[(size_t) i].param >= 0 && (k == Control::knob || k == Control::fader); };
        if (dragging >= 0 && showsBubble (dragging))
            paintBubble (g, controls[(size_t) dragging], 1.0f);
        else if (lingering >= 0 && lingering < (int) controls.size() && showsBubble (lingering))
        {
            const double t = Time::getMillisecondCounterHiRes() - lingerFrom;   // 1.2 s, then a 0.4 s fade
            paintBubble (g, controls[(size_t) lingering], t < 1200.0 ? 1.0f : jmax (0.0f, 1.0f - (float) (t - 1200.0) / 400.0f));
        }
    }

    // after a knob or fader moves: its value stays up a moment, then fades
    void linger (int index) { lingering = index; lingerFrom = Time::getMillisecondCounterHiRes(); repaint(); }

    void resized() override
    {
        background = {};
        // a responsive panel: laid out again for the new shape (a phone turned, the window resized)
        if (layout && getWidth() > 0 && getHeight() > 0 && (getWidth() != laidOut.x || getHeight() != laidOut.y))
        {
            laidOut = { getWidth(), getHeight() };
            spec = layout (getWidth(), getHeight());
            controls = spec.controls;
            needles.assign (controls.size(), 0.0f);
            for (size_t i = 0; i < controls.size(); ++i)
                if (controls[i].kind == Control::vu) needles[i] = meterTarget (controls[i]);
            dragging = dragDot = -1;
            lingering = -1;
            bandLevel.clear();
            loudest = -1;
            lastScopeAt = ~0u;   // the bands are read again from the last audio, not left empty
            applyPage();
        }
        wantsSpectrum = wantsHistory = false;
        for (auto& c : controls)
        {
            wantsSpectrum = wantsSpectrum || c.kind == Control::rta || (c.kind == Control::curve && c.light) || (c.kind == Control::fader && c.hz > 0.0);
            wantsHistory = wantsHistory || c.kind == Control::grplot;
        }
        if (meters != nullptr && wantsSpectrum && bandLevel.empty()) analyse();   // laid out again: the bands at once
    }

    //==========================================================================
    void mouseDown (const MouseEvent& e) override
    {
        const auto pos = toSpec (e.position);
        dragging = hit (pos);
        if (dragging < 0) return;
        const auto& c = controls[(size_t) dragging];
        if (c.kind == Control::pages)
        {
            setPage (jlimit (0, c.marks.size() - 1, (int) ((pos.x - c.x) / c.w * (float) c.marks.size())));
            dragging = -1;
            return;
        }
        if (c.kind == Control::runAction)
        {
            if (spec.onAction) spec.onAction (processor, c.action);
            dragging = -1;
            repaint();
            return;
        }
        if (c.kind == Control::curve)
        {
            dragDot = dotAt (c, pos);
            if (dragDot < 0) { dragging = -1; return; }
            setPage (dragDot);   // the knobs follow the band you touch
            dragQ = e.mods.isShiftDown() && dragDot < (int) c.dotQs.size() && c.dotQs[(size_t) dragDot] >= 0;
            if (dragQ)
            {
                lastY = pos.y;
                params[c.dotQs[(size_t) dragDot]]->beginChangeGesture();
                return;
            }
            if (c.dots[(size_t) dragDot].first >= 0)
                params[c.dots[(size_t) dragDot].first]->beginChangeGesture();
            params[c.dots[(size_t) dragDot].second]->beginChangeGesture();
            return;
        }
        if (c.param < 0 || c.param >= params.size()) { dragging = -1; return; }
        auto* p = params[c.param];
        p->beginChangeGesture();
        dragStart = p->getValue();
        accum = 0.0f;
        lastY = pos.y;
        lastX = pos.x;
        if (c.kind == Control::toggle)
        {
            const int n = steps (c.param);
            const int next = (choice (c.param) + 1) % (n + 1);   // a click moves the lever to the next position
            set (c.param, (float) next / (float) jmax (1, n));
        }
        else if (c.kind == Control::buttons && ((c.marks.size() == 1 || c.light) && c.style == KnobStyle::console
                                                 || (c.marks.size() == 1 && c.style == KnobStyle::module)))
            set (c.param, choice (c.param) > 0 ? 0.0f : 1.0f);   // a console key alone: on, off
        else if (c.kind == Control::buttons)
        {
            const int n = steps (c.param) + 1;
            if (n <= 2)
                set (c.param, choice (c.param) > 0 ? 0.0f : 1.0f);   // one key that flips its label
            else
            {
                const int i = buttonAt (c, pos);
                if (i >= 0 && i < n) set (c.param, (float) i / (float) jmax (1, n - 1));
            }
        }
        repaint();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (dragging < 0) return;
        const auto& c = controls[(size_t) dragging];
        const auto pos = toSpec (e.position);
        if (c.kind == Control::curve && dragDot >= 0)
        {
            if (dragQ)   // Shift: only Q changes; the frequency and gain are left alone
            {
                const int q = c.dotQs[(size_t) dragDot];
                const float dy = lastY - pos.y;
                lastY = pos.y;
                set (q, params[q]->getValue() + dy / 240.0f);
                return;
            }
            // a band's dot: sideways is its frequency (fixed on some curves), up and down its gain
            if (c.dots[(size_t) dragDot].first >= 0)
                set (c.dots[(size_t) dragDot].first, (pos.x - c.x) / c.w);
            set (c.dots[(size_t) dragDot].second, 1.0f - (pos.y - c.y) / c.h);
            return;
        }
        if (c.kind == Control::fader)
        {
            const float fine = e.mods.isShiftDown() ? 0.2f : 1.0f;
            if (isLever (c))
            {
                const float dx = pos.x - lastX;
                lastX = pos.x;
                set (c.param, params[c.param]->getValue() + dx / (c.w - faderCap (c).getWidth()) * fine);
            }
            else
            {
                const float dy = lastY - pos.y;
                lastY = pos.y;
                set (c.param, params[c.param]->getValue() + dy / (c.h - faderCap (c).getHeight()) * fine);
            }
            return;
        }
        if (c.kind != Control::knob) return;
        const float dy = lastY - pos.y;
        lastY = pos.y;
        const float range = e.mods.isShiftDown() ? 1000.0f : 200.0f;
        const int n = steps (c.param);
        if (n > 0)
        {
            accum += dy;
            const float per = jmax (8.0f, 160.0f / (float) n);
            while (accum > per)  { accum -= per; set (c.param, jmin (1.0f, (float) (choice (c.param) + 1) / (float) n)); }
            while (accum < -per) { accum += per; set (c.param, jmax (0.0f, (float) (choice (c.param) - 1) / (float) n)); }
        }
        else
            set (c.param, params[c.param]->getValue() + dy / range);
    }

    void mouseUp (const MouseEvent&) override
    {
        if (dragging >= 0 && (controls[(size_t) dragging].kind == Control::knob || controls[(size_t) dragging].kind == Control::fader)
            && controls[(size_t) dragging].param >= 0)
            linger (dragging);
        if (dragging >= 0 && controls[(size_t) dragging].kind == Control::curve && dragDot >= 0)
        {
            const auto& c = controls[(size_t) dragging];
            if (dragQ)
                params[c.dotQs[(size_t) dragDot]]->endChangeGesture();
            else
            {
                if (c.dots[(size_t) dragDot].first >= 0)
                    params[c.dots[(size_t) dragDot].first]->endChangeGesture();
                params[c.dots[(size_t) dragDot].second]->endChangeGesture();
            }
        }
        else if (dragging >= 0)
            if (const int id = controls[(size_t) dragging].param; id >= 0 && id < params.size())
                params[id]->endChangeGesture();
        dragDot = -1;
        dragQ = false;
        dragging = -1;
        repaint();
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        const int i = hit (toSpec (e.position));
        if (i < 0) return;
        const auto& c = controls[(size_t) i];
        int id = c.param;
        if (c.kind == Control::curve)   // a dot: its gain back to 0 dB
            if (const int d = dotAt (c, toSpec (e.position)); d >= 0) id = c.dots[(size_t) d].second;
        if ((c.kind != Control::knob && c.kind != Control::fader && c.kind != Control::curve) || id < 0 || id >= params.size()) return;
        auto* p = params[id];
        p->beginChangeGesture();
        set (id, p->getDefaultValue());
        p->endChangeGesture();
        if (c.kind != Control::curve) linger (i);
    }

    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        const int i = hit (toSpec (e.position));
        if (i < 0) return;
        const auto& c = controls[(size_t) i];
        const float dir = (w.deltaY != 0 ? w.deltaY : w.deltaX) > 0 ? 1.0f : -1.0f;
        if (c.kind == Control::curve)
        {
            const int d = dotAt (c, toSpec (e.position));
            if (d >= 0 && d < (int) c.dotQs.size() && c.dotQs[(size_t) d] >= 0)
            {
                const int q = c.dotQs[(size_t) d];
                auto* p = params[q];
                p->beginChangeGesture();
                set (q, p->getValue() + dir * (e.mods.isShiftDown() ? 0.01f : 0.04f));
                p->endChangeGesture();
                repaint();
            }
            return;
        }
        if (c.kind != Control::knob || c.param < 0 || c.param >= params.size()) return;
        auto* p = params[c.param];
        p->beginChangeGesture();
        if (const int n = steps (c.param); n > 0)
            set (c.param, jlimit (0.0f, 1.0f, (float) (choice (c.param) + (int) dir) / (float) n));
        else
            set (c.param, p->getValue() + dir * (e.mods.isShiftDown() ? 0.002f : 0.02f));
        p->endChangeGesture();
        linger (i);
    }

private:
    // the panel's design (spec.w x spec.h) fitted into the editor and centred; the faceplate extends to the edges
    float scale() const { return jmin ((float) getWidth() / (float) spec.w, (float) getHeight() / (float) spec.h); }
    Point<float> offset() const { return { ((float) getWidth() - (float) spec.w * scale()) * 0.5f, ((float) getHeight() - (float) spec.h * scale()) * 0.5f }; }
    AffineTransform toScreen() const { return AffineTransform::scale (scale()).translated (offset()); }
    Point<float> toSpec (Point<float> p) const { return (p - offset()) / scale(); }
    // the whole editor, in design units (bigger than the design when the shapes differ)
    Rectangle<float> fullArea() const { const auto o = offset() / scale(); return { -o.x, -o.y, (float) getWidth() / scale(), (float) getHeight() / scale() }; }

    int steps (int id) const
    {
        auto* p = params[id];
        return p->isDiscrete() ? jmax (1, p->getNumSteps() - 1) : 0;
    }
    int choice (int id) const { const int n = steps (id); return n > 0 ? roundToInt (params[id]->getValue() * (float) n) : 0; }
    float value (int id) const { return id >= 0 && id < params.size() ? params[id]->getValue() : 0.0f; }
    // a setting changed here: only what shows it is repainted (its knob or fader, a display or meter that reads it, the
    // response curve, the value bubble) -- not the whole panel, which a knob turn used to redraw several times a step
    void set (int id, float v)
    {
        params[id]->setValueNotifyingHost (jlimit (0.0f, 1.0f, v));
        repaintParam (id);
        lastSum = paramSum();   // the timer won't take this for a change from outside
    }
    float paramSum() const { float sum = 0.0f; for (auto* p : params) sum += p->getValue(); return sum; }
    void repaintParam (int id)
    {
        for (const auto& c : controls)
        {
            bool shows = c.param == id || c.kind == Control::curve
                         || std::find (c.pageParams.begin(), c.pageParams.end(), id) != c.pageParams.end()
                         || std::find (c.pageAlt.begin(), c.pageAlt.end(), id) != c.pageAlt.end()
                         || std::find (c.pageSwitch.begin(), c.pageSwitch.end(), id) != c.pageSwitch.end();
            for (auto& [f, gn] : c.dots) shows = shows || f == id || gn == id;
            if (shows) repaintControl (c);
        }
        if (dragging >= 0 && dragging < (int) controls.size())   // the bubble under the control being moved
            repaint (boundsOf (controls[(size_t) dragging]).expanded (60.0f, 40.0f).transformedBy (toScreen()).getSmallestIntegerContainer());
    }
    String textOf (int id, float v) const { return params[id]->getText (v, 32); }

    int hit (Point<float> p) const
    {
        for (int i = (int) controls.size(); --i >= 0;)
        {
            const auto& c = controls[(size_t) i];
            if (c.hidden) continue;
            if (c.kind == Control::pages) { if (Rectangle<float> (c.x, c.y, c.w, c.h).contains (p)) return i; continue; }
            if (c.kind == Control::curve) { if (dotAt (c, p) >= 0) return i; continue; }
            if (c.kind == Control::runAction) { if (Rectangle<float> (c.x, c.y, c.w, c.h).contains (p)) return i; continue; }
            if (c.param < 0) continue;
            if (c.kind == Control::fader)
            {
                // a finger-sized grab: well past the fader's sides (above and below for a lying one), not just its groove
                const float across = jmax (12.0f, (isLever (c) ? c.h : c.w) * 0.5f);
                const auto grab = isLever (c) ? Rectangle<float> (c.x, c.y, c.w, c.h).expanded (8.0f, across)
                                              : Rectangle<float> (c.x, c.y, c.w, c.h).expanded (across, 8.0f);
                if (grab.contains (p)) return i;
                continue;
            }
            if (c.kind == Control::knob) { if (p.getDistanceFrom ({ c.x, c.y }) <= c.w * 0.5f + 6.0f) return i; }
            else if ((c.kind == Control::toggle || c.kind == Control::buttons) && Rectangle<float> (c.x, c.y, c.w, c.h).expanded (4).contains (p)) return i;
        }
        return -1;
    }

    static Colour dotColour (int i)
    {
        static const uint32 c[] = { 0xffff5b4f, 0xffff9f2e, 0xfff2d22b, 0xff4fd06a, 0xff2fc7d6, 0xff4f8dff, 0xffb06cff };
        return Colour (c[(size_t) i % 7]);
    }
    Point<float> dotPos (const Control& c, int i) const
    {
        const auto& d = c.dots[(size_t) i];
        const float fx = d.first >= 0 ? value (d.first)
                                      : (i < (int) c.fixedDotX.size() ? c.fixedDotX[(size_t) i] : 0.5f);
        return { c.x + c.w * fx, c.y + c.h * (1.0f - value (d.second)) };
    }
    int dotAt (const Control& c, Point<float> p) const
    {
        for (int i = (int) c.dots.size(); --i >= 0;)
            if (dotPos (c, i).getDistanceFrom (p) <= 14.0f) return i;
        return -1;
    }

    // knob sweep: 280 degrees for continuous controls, narrower for few positions
    float sweep (int id) const
    {
        const int n = id >= 0 && id < params.size() ? steps (id) : 0;
        return degreesToRadians (n > 0 ? jmin (270.0f, (float) n * 36.0f) : 270.0f);
    }
    float angleFor (int id, float v) const { return -sweep (id) * 0.5f + sweep (id) * v; }

    // a control's reach on the panel, in design units: generous (bezels, scales, captions, ticks), so a partial
    // repaint never clips one of them
    static Rectangle<float> boundsOf (const Control& c)
    {
        if (c.kind == Control::knob || c.kind == Control::lamp)
            return Rectangle<float> (c.w + 72.0f, c.w + 72.0f).withCentre ({ c.x, c.y });
        return Rectangle<float> (c.x, c.y, jmax (c.w, 1.0f), jmax (c.h, 1.0f)).expanded (28.0f, 30.0f);
    }
    // that reach in the component's pixels
    void repaintControl (const Control& c) { repaint (boundsOf (c).transformedBy (toScreen()).getSmallestIntegerContainer().expanded (2)); }

    //==========================================================================
    // 30 times a second: what moved is repainted -- a needle, the analyser, the reduction plot, the fading value
    // bubble -- and only all of it when a setting changed
    void timerCallback() override
    {
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const auto& c = controls[i];
            if (c.kind != Control::vu && c.kind != Control::led && c.kind != Control::reels) continue;
            float target = c.kind == Control::reels ? needles[i] + 0.06f : meterTarget (c);
            if (c.kind == Control::vu) target = needles[i] + (target - needles[i]) * 0.3f;   // ~300 ms ballistics
            else if (c.kind == Control::led) target = target > needles[i] ? target : needles[i] + (target - needles[i]) * 0.25f;
            if (std::abs (target - needles[i]) > 0.0005f) { needles[i] = target; repaintControl (c); }
        }
        if (meters != nullptr && wantsSpectrum)
        {
            analyse();
            for (auto& c : controls)
                if (c.kind == Control::rta || (c.kind == Control::curve && c.light) || (c.kind == Control::fader && c.hz > 0.0))
                    repaintControl (c);
        }
        if (meters != nullptr && wantsHistory)
        {
            grHistory.push_back (std::abs (meters->gr.load()));
            inHistory.push_back (meters->in.load());
            while ((int) grHistory.size() > historySize) { grHistory.pop_front(); inHistory.pop_front(); }
            for (auto& c : controls) if (c.kind == Control::grplot) repaintControl (c);
        }
        if (lingering >= 0 && lingering < (int) controls.size())
        {
            // the bubble hangs under its control: that area, a little wider for the text
            repaint (boundsOf (controls[(size_t) lingering]).expanded (60.0f, 40.0f).transformedBy (toScreen()).getSmallestIntegerContainer());
            if (Time::getMillisecondCounterHiRes() - lingerFrom > 1650.0) lingering = -1;
        }
        if (switchState() != switchesSeen) applyPage();   // e.g. EQ7's band 1 turned into a high-pass
        // parameters moved from outside (automation, presets, the host's mix of sessions): all of it
        if (const float sum = paramSum(); sum != lastSum) { lastSum = sum; repaint(); }
    }

    // which reading a meter shows: its param picks a mode per choice ("gr", "out", "in", "off")
    String meterMode (const Control& c) const
    {
        if (c.param >= 0 && c.param < params.size() && c.marks.size() > 0)
            return c.marks[jlimit (0, c.marks.size() - 1, choice (c.param))];
        return c.meter == 0 ? "gr" : c.meter == 1 ? "out" : "in";
    }

    // VU position 0..1 (-20..+3 VU, 0 VU = -18 dBFS); LED: 0..1 of its scale
    float meterTarget (const Control& c) const
    {
        const auto mode = meterMode (c);
        if (meters == nullptr) return c.kind == Control::vu && mode == "gr" ? vuPos (0.0f) : 0.0f;
        float db;
        if (mode == "gr") db = -meters->gr.load();
        else if (mode == "off") db = -40.0f;
        else db = (mode == "in" ? meters->in.load() : meters->out.load()) + 18.0f;
        if (c.kind == Control::led)
            return mode == "gr" ? jlimit (0.0f, 1.0f, meters->gr.load() / 20.0f) : jlimit (0.0f, 1.0f, (db + 30.0f) / 36.0f);
        return vuPos (db);
    }
    static float vuPos (float db) { return jlimit (0.0f, 1.08f, std::pow (10.0f, db / 20.0f) / std::pow (10.0f, 3.0f / 20.0f)); }

    //==========================================================================
    void paintFace (Graphics& g)
    {
        if (spec.bare)   // the catalog: no faceplate or printing, only the meters' faces
        {
            for (const auto& c : controls)
                if (c.kind == Control::vu) paintVuFace (g, c);
            return;
        }
        paintFaceBase (g);
        paintFaceTop (g);
    }

    // the scratched metal (resources/textures), multiplied at 30 % into the painted face: cover-fitted, turned 90 degrees
    // on a panel taller than wide. Pixel by pixel, as JUCE has no multiply blend: c = c * (1 - 0.3 * (1 - metal))
    static const Image& metalTexture (bool turned)
    {
        static const Image flat = ImageCache::getFromMemory (BinaryData::metal_scratched_jpg, BinaryData::metal_scratched_jpgSize);
        static const Image upright = [] (const Image& src)
        {
            if (! src.isValid()) return Image();
            Image r (Image::RGB, src.getHeight(), src.getWidth(), false, SoftwareImageType());
            Graphics g (r);
            g.drawImageTransformed (src, AffineTransform::rotation (MathConstants<float>::halfPi).translated ((float) src.getHeight(), 0.0f));
            return r;
        } (flat);
        return turned ? upright : flat;
    }
    void multiplyMetal (Image& img) const
    {
        const auto& tex = metalTexture (spec.h > spec.w);
        if (! tex.isValid()) return;
        const int w = img.getWidth(), h = img.getHeight();
        const double k = jmax ((double) w / tex.getWidth(), (double) h / tex.getHeight());
        const int tw = jmax (w, roundToInt (tex.getWidth() * k)), th = jmax (h, roundToInt (tex.getHeight() * k));
        // the texture in the background's own pixel format, so byte n of one is byte n of the other (an alpha byte, if
        // any, is 255 in the texture and so stays as it is)
        const auto fitted = tex.rescaled (tw, th, Graphics::highResamplingQuality).convertedToFormat (img.getFormat());
        const int ox = (tw - w) / 2, oy = (th - h) / 2;
        Image::BitmapData src (fitted, Image::BitmapData::readOnly);
        Image::BitmapData dst (img, Image::BitmapData::readWrite);
        if (src.pixelStride != dst.pixelStride) return;
        static constexpr int amount = 77;   // 30 % of 256
        static const auto table = []   // [paint * 256 + metal]: the product, worked out once
        {
            std::vector<uint8> t (256 * 256);
            for (int v = 0; v < 256; ++v)
                for (int m = 0; m < 256; ++m)
                    t[(size_t) (v * 256 + m)] = (uint8) ((v * (256 * 256 - amount * 256 * (255 - m) / 255)) >> 16);
            return t;
        }();
        const int bytes = dst.pixelStride;
        for (int y = 0; y < h; ++y)
        {
            const uint8* sp = src.getPixelPointer (ox, y + oy);
            uint8* dp = dst.getPixelPointer (0, y);
            for (int i = 0; i < w * bytes; ++i)
                dp[i] = table[(size_t) (dp[i] * 256 + sp[i])];
        }
    }

    // the paint and its finish (the metal goes on this)
    void paintFaceBase (Graphics& g)
    {
        const auto all = fullArea();
        g.setColour (Colours::black);
        g.fillRect (all);
        auto face = spec.ears ? all : all.reduced (2);
        if (! spec.face3.isTransparent())   // across: face, face2 in the middle, face3
        {
            ColourGradient across (spec.face, all.getX(), all.getY(), spec.face3, all.getRight(), all.getY() + all.getHeight() * 0.18f, false);
            across.addColour (0.47, spec.face2);
            g.setGradientFill (across);
        }
        else if (spec.face2.isTransparent() || spec.finish == Finish::lines || spec.finish == Finish::grain)
            g.setGradientFill (ColourGradient (shade (spec.face, 0.12f), 0, all.getY(), shade (spec.face, -0.18f), 0, all.getBottom(), false));
        else
            g.setGradientFill (ColourGradient (spec.face, all.getX(), all.getY(), spec.face2, all.getRight(), all.getBottom(), false));
        g.fillRoundedRectangle (face, spec.ears || spec.moduleFrame ? 0.0f : 6.0f);
        if (spec.finish == Finish::lines && ! spec.face2.isTransparent())   // fine horizontal stripes
            for (float y = all.getY(); y < all.getBottom(); y += 3.0f)
            {
                g.setColour (spec.face2.withAlpha (0.55f));
                g.fillRect (all.getX(), y + 1.0f, all.getWidth(), 1.0f);
            }
        else if (spec.finish == Finish::grain && ! spec.face2.isTransparent())   // near-vertical grain
            for (float x = all.getX(); x < all.getRight(); x += 5.0f)
            {
                g.setColour (spec.face2.withAlpha (0.5f));
                g.drawLine (x + 2.0f, all.getY(), x + 2.0f + all.getHeight() * 0.035f, all.getBottom(), 1.5f);
            }
        if (! spec.lip.isTransparent())   // the lip along the top: a bevelled strip
        {
            Path lip;
            const float top = all.getY();
            lip.addQuadrilateral (all.getX() + 75, top + 1, all.getRight() - 75, top + 1, all.getRight() - 30, top + 21, all.getX() + 30, top + 21);
            g.setColour (spec.lip);
            g.fillPath (lip);
            g.setColour (spec.lip.brighter (0.4f));
            g.drawLine (all.getX() + 78, top + 4, all.getRight() - 78, top + 4, 1.0f);
        }

        Random rng (1234);
        if (spec.finish == Finish::brushed)
            for (float y = face.getY(); y < face.getBottom(); y += 1.0f)
            {
                g.setColour ((rng.nextBool() ? Colours::white : Colours::black).withAlpha (rng.nextFloat() * 0.06f));
                g.drawHorizontalLine ((int) y, face.getX(), face.getRight());
            }
        else if (spec.finish == Finish::wrinkle)
            for (int i = 0; i < (int) (all.getWidth() * all.getHeight() / 18.0f); ++i)
            {
                g.setColour ((rng.nextBool() ? Colours::white : Colours::black).withAlpha (0.05f + rng.nextFloat() * 0.06f));
                g.fillEllipse (all.getX() + rng.nextFloat() * all.getWidth(), all.getY() + rng.nextFloat() * all.getHeight(), 1.6f, 1.6f);
            }
    }

    // everything on the face: bevel, ears, frame, screws, sections, titles, scales, the VU dials
    void paintFaceTop (Graphics& g)
    {
        const auto all = fullArea();
        auto face = spec.ears ? all : all.reduced (2);

        // a bevel all round
        g.setColour (Colours::white.withAlpha (0.18f));
        g.drawLine (face.getX(), face.getY() + 0.5f, face.getRight(), face.getY() + 0.5f, 1.0f);
        g.setColour (Colours::black.withAlpha (0.45f));
        g.drawLine (face.getX(), face.getBottom() - 0.5f, face.getRight(), face.getBottom() - 0.5f, 1.5f);

        if (spec.ears)
            for (const bool left : { true, false })
            {
                // at the editor's own edges, top to bottom
                const float x = left ? all.getX() : all.getRight() - earW;
                auto ear = Rectangle<float> (x, all.getY(), earW, all.getHeight());
                g.setColour (Colours::black.withAlpha (0.12f));
                g.fillRect (ear);
                g.setColour (Colours::black.withAlpha (0.35f));
                g.drawVerticalLine ((int) (left ? x + earW : x), all.getY(), all.getBottom());
                for (float y : { all.getY() + 18.0f, all.getBottom() - 18.0f })
                    if (all.getHeight() > 120 || y < all.getY() + 30)
                        paintScrew (g, { ear.getCentreX(), y });
            }

        if (spec.handles)   // white handles, top and bottom of each side
            for (const float x : { all.getX() + 12.0f, all.getRight() - 12.0f })
                for (const float y : { all.getY() + 32.0f, all.getBottom() - 27.0f })
                {
                    g.setColour (Colours::white);
                    g.fillRoundedRectangle (Rectangle<float> (19, 10).withCentre ({ x, y }), 5.0f);
                }
        if (spec.moduleFrame)   // the module's dark frame and its x screws
        {
            const float top = 7.0f, side = 3.0f, bottom = 9.0f;
            g.setColour (Colour (0xff11120f));
            g.fillRect (all.withHeight (top));
            g.fillRect (all.withTop (all.getBottom() - bottom));
            g.fillRect (all.withWidth (side));
            g.fillRect (all.withLeft (all.getRight() - side));
            g.setColour (Colours::white.withAlpha (0.3f));
            g.drawRect (all.withTrimmedTop (top).withTrimmedBottom (bottom).reduced (side, 0.0f), 1.0f);
            for (auto p : spec.screws) moduleScrew (g, p, 15.0f);
        }
        for (auto p : spec.moduleFrame ? std::vector<Point<float>>() : spec.screws)
        {
            const auto t = AffineTransform::translation (p);
            g.setGradientFill (grad (t, { -7, 0 }, { 7, 0 }, chromeStops()));
            g.fillEllipse (Rectangle<float> (14, 14).withCentre (p));
            g.setColour (Colour (0xff1c2520));
            g.drawEllipse (Rectangle<float> (14, 14).withCentre (p), 1.2f);
            g.setColour (Colour (0xff49534b));
            g.drawLine (p.x - 3.5f, p.y - 2.5f, p.x + 3.5f, p.y + 2.5f, 1.4f);
        }
        for (const auto& c : controls)
            if (c.kind == Control::section)
                paintSection (g, c);
            else if (c.kind == Control::text)
            {
                g.setColour (c.colour.isTransparent() ? spec.ink : c.colour);
                g.setFont (font (c.textSize, c.style == KnobStyle::big, c.style == KnobStyle::bakelite));
                g.drawText (c.caption, Rectangle<float> (c.x, c.y, jmax (c.w, 10.0f), jmax (c.h, c.textSize + 4)), Justification::centred, false);
            }

        // model name and subtitle
        const auto t = spec.title.isOrigin() ? Point<float> ((spec.ears ? earW : 0) + (spec.handles ? 42.0f : 18.0f), spec.lip.isTransparent() ? 12.0f : 28.0f) : spec.title;
        g.setColour (spec.titleInk.isTransparent() ? spec.ink : spec.titleInk);
        g.setFont (font (spec.titleSize, true, true));
        const float textW = spec.moduleFrame ? (float) spec.w - t.x - 34.0f : 520.0f;   // a module: inside its face, clear of the screws
        g.drawFittedText (spec.model, Rectangle<float> (t.x, t.y, textW, spec.titleSize + 6).toNearestInt(), Justification::centredLeft, 1, 0.75f);
        g.setFont (font (10.0f, false));
        g.setColour (spec.ink.withAlpha (0.75f));
        g.drawFittedText (spec.subtitle.toUpperCase(), Rectangle<float> (t.x + 1, t.y + spec.titleSize + 4, spec.moduleFrame ? textW : 600.0f, 14).toNearestInt(), Justification::centredLeft, 1, 0.75f);
        g.setFont (font (9.0f, true));
        if (spec.moduleFrame)   // a module: centred between its bottom screws
            g.drawText ("LIVERIG", Rectangle<float> (0.0f, (float) spec.h - 31, (float) spec.w, 12), Justification::centred, false);
        else
            g.drawText ("LIVERIG", Rectangle<float> ((float) spec.w - (spec.ears ? earW : 0) - 90, (float) spec.h - 18, 80, 12), Justification::centredRight, false);

        // printed scales and captions of knobs and switches (they never move)
        for (const auto& c : controls)
            if (c.hidden) continue;
            else if (c.kind == Control::knob) paintKnobScale (g, c);
            else if (c.kind == Control::toggle) paintToggleLabels (g, c);
            else if (c.kind == Control::vu) paintVuFace (g, c);
    }

    void paintScrew (Graphics& g, Point<float> p)
    {
        g.setGradientFill (ColourGradient (Colour (0xffe0e0e0), p.x - 4, p.y - 4, Colour (0xff6a6a6a), p.x + 4, p.y + 4, false));
        g.fillEllipse (p.x - 5.5f, p.y - 5.5f, 11, 11);
        g.setColour (Colour (0xff3a3a3a));
        g.drawLine (p.x - 4, p.y + 1, p.x + 4, p.y - 1, 1.6f);
    }

    void paintSection (Graphics& g, const Control& c)
    {
        auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        if (c.style == KnobStyle::console)   // the console strip's printing: a divider line, or a box with its legend in the top line
        {
            const auto line = Colour (0xff8795a9);
            if (c.h <= 2.0f)
            {
                g.setColour (line.withAlpha (0.7f));
                g.drawHorizontalLine ((int) c.y, c.x, c.x + c.w);
                return;
            }
            g.setColour (line);
            g.setFont (font (11.0f, true));
            const float tw = c.caption.isEmpty() ? 0.0f : GlyphArrangement::getStringWidth (g.getCurrentFont(), c.caption.toUpperCase()) + 6.0f;
            const float gap0 = r.getCentreX() - tw * 0.5f, gap1 = r.getCentreX() + tw * 0.5f;
            g.drawLine (r.getX(), r.getY(), gap0, r.getY(), 1.0f);
            g.drawLine (gap1, r.getY(), r.getRight(), r.getY(), 1.0f);
            g.drawLine (r.getX(), r.getY(), r.getX(), r.getBottom(), 1.0f);
            g.drawLine (r.getRight(), r.getY(), r.getRight(), r.getBottom(), 1.0f);
            g.drawLine (r.getX(), r.getBottom(), r.getRight(), r.getBottom(), 1.0f);
            if (tw > 0.0f)
            {
                g.setColour (Colour (0xffa2aec4));
                g.drawText (c.caption.toUpperCase(), Rectangle<float> (gap0, r.getY() - 7, tw, 14), Justification::centred, false);
            }
            return;
        }
        const auto col = c.colour.isTransparent() ? Colours::black.withAlpha (0.12f) : c.colour;
        g.setColour (col);
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (Colours::black.withAlpha (0.3f));
        g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
        if (c.caption.isNotEmpty())
        {
            g.setColour (spec.ink);
            g.setFont (font (10.5f, true));
            g.drawText (c.caption.toUpperCase(), r.removeFromTop (16).reduced (6, 0), Justification::centred, false);
        }
    }

    Colour inkOf (const Control&) const { return spec.ink; }

    void paintKnobScale (Graphics& g, const Control& c)
    {
        if (c.style == KnobStyle::module) { paintModuleScale (g, c); return; }
        if (paintStyledScale (g, c)) return;
        const float r = c.w * 0.5f;
        const Point<float> o (c.x, c.y);
        const int n = c.param >= 0 && c.param < params.size() ? steps (c.param) : 0;
        g.setColour (inkOf (c));
        // ticks
        const int ticks = n > 0 ? n + 1 : 11;
        for (int i = 0; i < ticks; ++i)
        {
            const float a = angleFor (c.param, (float) i / (float) (ticks - 1));
            const float r1 = r + 4.0f, r2 = r + ((i % 5 == 0 || n > 0) ? 9.0f : 7.0f);
            g.drawLine (o.x + r1 * std::sin (a), o.y - r1 * std::cos (a), o.x + r2 * std::sin (a), o.y - r2 * std::cos (a), 1.2f);
        }
        // labels: given marks spread over the sweep, or each choice's text
        StringArray labels = c.marks;
        if (labels.isEmpty() && n > 0 && n <= 12)
            for (int i = 0; i <= n; ++i) labels.add (textOf (c.param, (float) i / (float) n).upToFirstOccurrenceOf (" ", false, false));
        const float fs = jlimit (8.0f, 11.0f, c.w * 0.16f);
        g.setFont (font (fs, false));
        for (int i = 0; i < labels.size(); ++i)
        {
            // "label|0.37" puts a label at a position (log controls); otherwise they spread evenly
            const auto text = labels[i].upToFirstOccurrenceOf ("|", false, false);
            const float at01 = labels[i].contains ("|") ? labels[i].fromFirstOccurrenceOf ("|", false, false).getFloatValue()
                                                        : (labels.size() > 1 ? (float) i / (float) (labels.size() - 1) : 0.5f);
            const float a = angleFor (c.param, at01);
            const float rl = r + 12.0f + fs * 0.6f;
            const Point<float> at (o.x + rl * std::sin (a), o.y - rl * std::cos (a));
            g.drawText (text, Rectangle<float> (60, fs + 2).withCentre (at), Justification::centred, false);
        }
        if (c.caption.startsWith ("_"))   // below, in the gap at the bottom of the scale
        {
            g.setFont (font (9.0f, true));
            g.drawText (c.caption.substring (1).toUpperCase(), Rectangle<float> (o.x - 40, o.y + r + 3, 80, 12), Justification::centred, false);
        }
        else if (c.caption.isNotEmpty())
        {
            g.setFont (font (jlimit (9.0f, 12.0f, c.w * 0.2f), true));
            const float top = o.y - r - 14.0f - (labels.isEmpty() ? 0.0f : fs + 8.0f);
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (o.x - 80, top - 8, 160, 14), Justification::centred, false);
        }
    }



    //==========================================================================
    // the spectrum (RTA): the output's last 4096 samples, Hann window, FFT, the power in each of rtaPoints log-spaced
    // slices from 20 Hz to 20 kHz (constant-percentage bands, as an analyser's), falling 45 dB/s
    static constexpr int rtaPoints = 160;
    static void fft (std::vector<std::complex<float>>& x)
    {
        const size_t n = x.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap (x[i], x[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const float a = -MathConstants<float>::twoPi / (float) len;
            const std::complex<float> step (std::cos (a), std::sin (a));
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<float> w (1.0f, 0.0f);
                for (size_t k = 0; k < len / 2; ++k, w *= step)
                {
                    const auto u = x[i + k], v = x[i + k + len / 2] * w;
                    x[i + k] = u + v;
                    x[i + k + len / 2] = u - v;
                }
            }
        }
    }
    void analyse()
    {
        constexpr int N = lr::Meters::scopeSize;
        if (spectrum.empty()) spectrum.assign (rtaPoints, -140.0f);
        const uint32_t at = meters->scopeAt.load (std::memory_order_acquire);
        if (at == lastScopeAt)   // no audio coming: let it fall
        {
            for (auto& v : spectrum) v -= 1.5f;
            for (auto& v : bandLevel) v -= 1.5f;
            pickLoudest();
            return;
        }
        lastScopeAt = at;
        fftBuffer.resize ((size_t) N);
        for (int i = 0; i < N; ++i)
        {
            const float w = 0.5f - 0.5f * std::cos (MathConstants<float>::twoPi * (float) i / (float) (N - 1));
            fftBuffer[(size_t) i] = { meters->scope[(size_t) ((at + (uint32_t) i) % (uint32_t) N)].load (std::memory_order_relaxed) * w, 0.0f };
        }
        fft (fftBuffer);
        const double rate = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 48000.0;
        for (int p = 0; p < rtaPoints; ++p)
        {
            const double f0 = 20.0 * std::pow (1000.0, (double) p / rtaPoints), f1 = 20.0 * std::pow (1000.0, (double) (p + 1) / rtaPoints);
            const int b0 = jlimit (1, N / 2 - 1, (int) (f0 * N / rate)), b1 = jlimit (b0, N / 2 - 1, (int) (f1 * N / rate));
            // the power in the slice: the bins' average, scaled to the slice's width (a constant share of an octave), so pink
            // noise, and so most music, reads flat
            double power = 0.0;
            for (int k = b0; k <= b1; ++k) power += (double) std::norm (fftBuffer[(size_t) k]);
            power = power / (double) (b1 - b0 + 1) * ((f1 - f0) / (rate / N)) * 16.0 / ((double) N * (double) N);
            const float db = (float) (10.0 * std::log10 (jmax (1.0e-14, power))) + 12.0f;
            auto& v = spectrum[(size_t) p];
            v = jmax (db, v - 1.5f);
        }
        // each band fader's own level: the power in its third of an octave, on the same scale as the RTA
        bandLevel.resize (controls.size(), -140.0f);
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const auto& c = controls[i];
            if (c.kind != Control::fader || c.hz <= 0.0) continue;
            const double f0 = c.hz / std::pow (2.0, 1.0 / 6.0), f1 = c.hz * std::pow (2.0, 1.0 / 6.0);
            const int b0 = jlimit (1, N / 2 - 1, (int) std::round (f0 * N / rate)), b1 = jlimit (b0, N / 2 - 1, (int) std::round (f1 * N / rate));
            double power = 0.0;
            for (int k = b0; k <= b1; ++k) power += (double) std::norm (fftBuffer[(size_t) k]);
            power = power / (double) (b1 - b0 + 1) * ((f1 - f0) / (rate / N)) * 16.0 / ((double) N * (double) N);
            const float db = (float) (10.0 * std::log10 (jmax (1.0e-14, power))) + 12.0f;
            bandLevel[i] = jmax (db, bandLevel[i] - 1.5f);
        }
        pickLoudest();
    }

    // the loudest band (over -60 dB): its fader glows red. A new band takes over only 1.5 dB above the one lit, so the
    // glow doesn't flicker between neighbours
    void pickLoudest()
    {
        int best = -1;
        for (size_t i = 0; i < bandLevel.size(); ++i)
            if (bandLevel[i] > -60.0f && (best < 0 || bandLevel[i] > bandLevel[(size_t) best])) best = (int) i;
        if (best < 0) { loudest = -1; return; }
        if (loudest >= 0 && loudest < (int) bandLevel.size() && bandLevel[(size_t) loudest] > -60.0f
            && bandLevel[(size_t) best] < bandLevel[(size_t) loudest] + 1.5f)
            return;
        loudest = best;
    }

    // the spectrum behind the band faders: per row, a line through the faders at each band's level (-84 dB at the
    // bottom of the fader's travel, -6 dB at the top), filled below
    void paintFaderSpectrum (Graphics& g)
    {
        if (bandLevel.empty()) return;
        std::map<int, std::vector<size_t>> rows;
        for (size_t i = 0; i < controls.size() && i < bandLevel.size(); ++i)
            if (controls[i].kind == Control::fader && controls[i].hz > 0.0 && ! controls[i].hidden)
                rows[roundToInt (controls[i].y)].push_back (i);
        for (auto& [y, idx] : rows)
        {
            if (idx.size() < 2) continue;
            std::sort (idx.begin(), idx.end(), [&] (size_t a, size_t b) { return controls[a].x < controls[b].x; });
            const auto& first = controls[idx.front()];
            const float capH = faderCap (first).getHeight();
            const float top = first.y + capH * 0.5f, bottom = first.y + first.h - capH * 0.5f;
            const float half = (controls[idx[1]].x - first.x) * 0.5f;
            Path line, fill;
            for (size_t k = 0; k < idx.size(); ++k)
            {
                const auto& c = controls[idx[k]];
                const float x = c.x + c.w * 0.5f;
                const float ly = jlimit (top, bottom, jmap (bandLevel[idx[k]], -84.0f, -6.0f, bottom, top));
                if (k == 0) { line.startNewSubPath (x - half, ly); fill.startNewSubPath (x - half, bottom); fill.lineTo (x - half, ly); }
                line.lineTo (x, ly);
                fill.lineTo (x, ly);
                if (k + 1 == idx.size()) { line.lineTo (x + half, ly); fill.lineTo (x + half, ly); fill.lineTo (x + half, bottom); }
            }
            fill.closeSubPath();
            g.setGradientFill (ColourGradient (ui::accent.withAlpha (0.26f), 0, top, ui::accent.withAlpha (0.03f), 0, bottom, false));
            g.fillPath (fill);
            g.setColour (Colour (0xff7dd3fc).withAlpha (0.6f));
            g.strokePath (line, PathStrokeType (1.5f, PathStrokeType::curved, PathStrokeType::rounded));
        }
    }
    // the spectrum across a box: -84 dB at the bottom, -6 dB at the top
    void paintSpectrum (Graphics& g, Rectangle<float> r)
    {
        if (spectrum.empty()) return;
        Path line, fill;
        for (int p = 0; p < rtaPoints; ++p)
        {
            const float x = r.getX() + r.getWidth() * ((float) p + 0.5f) / (float) rtaPoints;
            const float y = jlimit (r.getY(), r.getBottom(), jmap (spectrum[(size_t) p], -84.0f, -6.0f, r.getBottom(), r.getY()));
            if (p == 0) { line.startNewSubPath (x, y); fill.startNewSubPath (x, r.getBottom()); }
            else line.lineTo (x, y);
            fill.lineTo (x, y);
        }
        fill.lineTo (r.getRight(), r.getBottom());
        fill.closeSubPath();
        g.setGradientFill (ColourGradient (ui::accent.withAlpha (0.30f), 0, r.getY(), ui::accent.withAlpha (0.04f), 0, r.getBottom(), false));
        g.fillPath (fill);
        g.setColour (Colour (0xff7dd3fc).withAlpha (0.55f));
        g.strokePath (line, PathStrokeType (1.2f));
    }
    // the RTA box (GEQ31): its grid, then the spectrum
    void paintRta (Graphics& g, const Control& c)
    {
        const auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        g.setColour (Colour (0xff0e1013));
        g.fillRoundedRectangle (r.expanded (4.0f), 5.0f);
        auto xOf = [&] (double hz) { return r.getX() + r.getWidth() * (float) (std::log (hz / 20.0) / std::log (1000.0)); };
        g.setFont (font (9.0f));
        for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
        {
            g.setColour (Colours::white.withAlpha (0.07f));
            g.drawVerticalLine ((int) xOf (hz), r.getY(), r.getBottom());
            g.setColour (Colours::white.withAlpha (0.35f));
            g.drawText (hz >= 1000.0 ? String (hz / 1000.0) + "k" : String ((int) hz), Rectangle<float> (xOf (hz) - 20.0f, r.getBottom() - 13.0f, 40.0f, 12.0f), Justification::centred, false);
        }
        for (float db : { -60.0f, -40.0f, -20.0f })
        {
            const float y = jmap (db, -84.0f, -6.0f, r.getBottom(), r.getY());
            g.setColour (Colours::white.withAlpha (0.07f));
            g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
            g.setColour (Colours::white.withAlpha (0.35f));
            g.drawText (String ((int) db), Rectangle<float> (r.getX() + 3.0f, y - 6.0f, 30.0f, 12.0f), Justification::centredLeft, false);
        }
        paintSpectrum (g, r);
        // the notches a plugin placed (DeFeedback): a red line down to its depth (-40 dB at the bottom), its frequency
        if (meters != nullptr)
        {
            const int count = jmin (meters->notchCount.load (std::memory_order_acquire), lr::Meters::maxNotches);
            g.setFont (font (9.0f, true));
            for (int k = 0; k < count; ++k)
            {
                const double hz = meters->notchHz[(size_t) k].load (std::memory_order_relaxed);
                const float dbDown = jlimit (0.0f, 40.0f, -meters->notchDb[(size_t) k].load (std::memory_order_relaxed));
                if (hz < 20.0 || hz > 20000.0) continue;
                const float x = xOf (hz), bottom = r.getY() + r.getHeight() * dbDown / 40.0f;
                g.setColour (Colour (0xffef4444).withAlpha (0.28f));
                g.fillRect (Rectangle<float> (x - 2.0f, r.getY(), 4.0f, bottom - r.getY()));
                g.setColour (Colour (0xfff87171));
                g.drawLine (x, r.getY(), x, bottom, 1.5f);
                Path tip;
                tip.addTriangle (x - 4.0f, bottom - 5.0f, x + 4.0f, bottom - 5.0f, x, bottom + 1.0f);
                g.fillPath (tip);
                const String label = hz >= 1000.0 ? String (hz / 1000.0, 2) + "k" : String (roundToInt (hz));
                g.drawText (label, Rectangle<float> (x - 24.0f, bottom + 2.0f, 48.0f, 11.0f), Justification::centred, false);
            }
        }
        g.setColour (Colours::white.withAlpha (0.45f));
        g.setFont (font (9.0f, true));
        g.drawText ("RTA", r.reduced (6.0f, 3.0f), Justification::topRight, false);
    }

    // gain reduction over the last six seconds: newest at the right, 0 dB at the top to 24 dB down, the input level
    // faint behind it
    void paintGrPlot (Graphics& g, const Control& c)
    {
        const auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        g.setColour (Colour (0xff0e1013));
        g.fillRoundedRectangle (r.expanded (3.0f), 5.0f);
        // a setting's value in dB, read from its text ("-18.0 dB", "-inf dB")
        auto dbOf = [&] (int id, float inf) -> float
        {
            if (id < 0 || id >= params.size()) return 0.0f;
            const auto t = textOf (id, params[id]->getValue());
            return t.containsIgnoreCase ("inf") ? inf : t.retainCharacters ("0123456789.,-+").replace (",", ".").getFloatValue();
        };
        // the reduction's scale: 24 dB, or down to the gate's range (in steps of 12, up to 84)
        const float rangeDb = c.plotRange ? std::abs (dbOf (c.plotExtra, -80.0f)) : 0.0f;
        const float full = ! c.plotRange || rangeDb <= 24.0f ? 24.0f : rangeDb <= 48.0f ? 48.0f : 96.0f;
        const float floorDb = c.plotFloor;
        g.setFont (font (9.0f));
        for (int i = 1; i <= 3; ++i)
        {
            const float db = full * (float) i / 4.0f;
            const float y = r.getY() + r.getHeight() * db / full;
            g.setColour (Colours::white.withAlpha (0.07f));
            g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
            g.setColour (Colours::white.withAlpha (0.3f));
            g.drawText ("-" + String ((int) db), Rectangle<float> (r.getRight() - 28.0f, y - 6.0f, 24.0f, 12.0f), Justification::centredRight, false);
        }
        auto inputY = [&] (float db) { return jmap (jlimit (floorDb, 0.0f, db), floorDb, 0.0f, r.getBottom(), r.getY()); };
        auto dashed = [&] (float y, Colour col)
        {
            g.setColour (col);
            for (float x = r.getX(); x < r.getRight(); x += 9.0f)
                g.drawLine (x, y, jmin (r.getRight(), x + 5.0f), y, 1.4f);
        };
        // the knee: a band round the threshold, on the input's scale (Comp)
        if (c.plotThreshold >= 0 && c.plotExtra >= 0 && ! c.plotRange)
        {
            const float thr = dbOf (c.plotThreshold, floorDb), knee = std::abs (dbOf (c.plotExtra, 0.0f));
            if (knee > 0.05f)
            {
                const float y0 = inputY (thr + knee * 0.5f), y1 = inputY (thr - knee * 0.5f);
                g.setColour (Colour (0xff60a5fa).withAlpha (0.14f));
                g.fillRect (Rectangle<float> (r.getX(), y0, r.getWidth(), jmax (1.0f, y1 - y0)));
            }
        }
        const int n = (int) grHistory.size();
        if (n > 1)
        {
            const float step = r.getWidth() / (float) (historySize - 1);
            const float x0 = r.getRight() - step * (float) (n - 1);
            Path in, gr, grLine;
            for (int i = 0; i < n; ++i)
            {
                const float x = x0 + step * (float) i;
                const float yin = inputY (inHistory[(size_t) i]);
                const float ygr = r.getY() + r.getHeight() * jlimit (0.0f, full, grHistory[(size_t) i]) / full;
                if (i == 0) { in.startNewSubPath (x, r.getBottom()); gr.startNewSubPath (x, r.getY()); grLine.startNewSubPath (x, ygr); }
                else grLine.lineTo (x, ygr);
                in.lineTo (x, yin);
                gr.lineTo (x, ygr);
            }
            in.lineTo (r.getRight(), r.getBottom());
            in.closeSubPath();
            gr.lineTo (r.getRight(), r.getY());
            gr.closeSubPath();
            g.setColour (Colours::white.withAlpha (0.08f));
            g.fillPath (in);
            g.setGradientFill (ColourGradient (Colour (0xfff59e0b).withAlpha (0.55f), 0, r.getY(), Colour (0xffdc2626).withAlpha (0.55f), 0, r.getBottom(), false));
            g.fillPath (gr);
            g.setColour (Colour (0xfffbbf24));
            g.strokePath (grLine, PathStrokeType (1.5f));
        }
        // the threshold on the input's scale, the range on the reduction's
        g.setFont (font (9.0f, true));
        if (c.plotThreshold >= 0)
        {
            const float thr = dbOf (c.plotThreshold, floorDb), y = inputY (thr);
            dashed (y, Colour (0xff60a5fa).withAlpha (0.9f));
            g.setColour (Colour (0xff93c5fd));
            g.drawText ("THRESHOLD " + String (thr, 1) + " dB", Rectangle<float> (r.getX() + 6.0f, jlimit (r.getY(), r.getBottom() - 12.0f, y - 13.0f), 160.0f, 12.0f), Justification::centredLeft, false);
        }
        if (c.plotRange && c.plotExtra >= 0)
        {
            const float y = r.getY() + r.getHeight() * jlimit (0.0f, full, rangeDb) / full;
            dashed (jmin (y, r.getBottom() - 1.0f), Colour (0xfff97316).withAlpha (0.9f));
            g.setColour (Colour (0xfffdba74));
            const String t = rangeDb >= 79.95f ? String ("RANGE -inf") : "RANGE -" + String (rangeDb, 1) + " dB";
            g.drawText (t, Rectangle<float> (r.getRight() - 200.0f, jlimit (r.getY(), r.getBottom() - 12.0f, y - 14.0f), 166.0f, 12.0f), Justification::centredRight, false);
        }
        g.setColour (Colours::white.withAlpha (0.6f));
        g.setFont (font (9.5f, true));
        const String what = c.caption.isNotEmpty() ? c.caption.toUpperCase() : String ("GAIN REDUCTION");
        g.drawText (what, r.reduced (6.0f, 3.0f), Justification::bottomLeft, false);
        if (n > 0)
            g.drawText (String (-grHistory.back(), 1) + " dB", r.reduced (34.0f, 3.0f), Justification::bottomRight, false);
    }

    //==========================================================================
    // the 500-series module set
    void paintModuleKnob (Graphics& g, const Control& c)
    {
        const int n = c.param >= 0 ? steps (c.param) : 0;
        const float v = n > 0 ? (float) choice (c.param) / (float) n : value (c.param);
        const float a = angleFor (c.param, v);
        const Point<float> o (c.x, c.y);
        const float R = c.w * 0.5f;   // the cap
        auto circle = [&] (float rad) { return Rectangle<float> (rad * 2.0f, rad * 2.0f).withCentre (o); };
        softShadow (g, o.translated (R * 0.05f, R * 0.1f), R, R * 0.1f, R * 0.12f, 0.6f);
        if (! c.colour.isTransparent())   // a coloured cap
        {
            g.setColour (c.colour);
            g.fillEllipse (circle (R));
            radialFill (g, circle (R), 0.35f, 0.28f, { { 0.0f, Colours::white.withAlpha (0.35f) }, { 0.5f, Colours::white.withAlpha (0.0f) }, { 1.0f, Colours::black.withAlpha (0.25f) } });
        }
        else   // dark or silver: a conic sheen, in segments
        {
            static const uint32 dark[] = { 0xff171818, 0xff414241, 0xff101110, 0xff343534, 0xff111111, 0xff353634, 0xff171818 };
            static const uint32 silver[] = { 0xffb9bcb7, 0xfff0f0e5, 0xff888c88, 0xffd8dbd5, 0xffa7aaa4, 0xffe1e2d9, 0xffb9bcb7 };
            const auto* stops = c.light ? silver : dark;
            constexpr int segs = 72;
            for (int i = 0; i < segs; ++i)
            {
                const float t = (float) i / segs * 6.0f;
                const int k = (int) t;
                g.setColour (Colour (stops[k]).interpolatedWith (Colour (stops[jmin (6, k + 1)]), t - (float) k));
                Path p;
                p.addPieSegment (circle (R), MathConstants<float>::twoPi * (float) i / segs, MathConstants<float>::twoPi * (float) (i + 1) / segs + 0.02f, 0.0f);
                g.fillPath (p);
            }
        }
        g.setColour (Colours::black.withAlpha (0.6f));
        g.drawEllipse (circle (R).reduced (1.0f), 2.0f);
        Path rim;   // the light catching the upper left
        rim.addCentredArc (o.x, o.y, R - 2.5f, R - 2.5f, 0.0f, -2.4f, -0.3f, true);
        g.setColour (Colours::white.withAlpha (0.45f));
        g.strokePath (rim, PathStrokeType (1.2f));
        // the pointer: a cream line from near the edge towards the centre
        const float r1 = R * 0.86f, r2 = R * 0.16f, pw = jmax (1.5f, R * 0.08f);
        const Point<float> p1 (o.x + r1 * std::sin (a), o.y - r1 * std::cos (a)), p2 (o.x + r2 * std::sin (a), o.y - r2 * std::cos (a));
        g.setColour (Colours::black.withAlpha (0.6f));
        g.drawLine (Line<float> (p1, p2), pw + 1.0f);
        g.setColour (Colour (0xffeee9d5));
        g.drawLine (Line<float> (p1, p2), pw);
    }

    void paintModuleScale (Graphics& g, const Control& c)
    {
        const Point<float> o (c.x, c.y);
        const float R = c.w * 0.5f, ring = R / 0.8f;
        // the tick ring: 2-degree stripes every 15 degrees, under the cap
        for (float deg = 0.0f; deg < 360.0f; deg += 15.0f)
        {
            Path p;
            const float a0 = degreesToRadians (deg - 135.0f);
            p.addPieSegment (Rectangle<float> (ring * 2.0f, ring * 2.0f).withCentre (o), a0, a0 + degreesToRadians (2.0f), R / ring);
            g.setColour (Colour (0xffbdbdb0));
            g.fillPath (p);
        }
        const int n = c.param >= 0 && c.param < params.size() ? steps (c.param) : 0;
        StringArray labels = c.marks;
        if (labels.isEmpty() && n > 0 && n <= 8)
            for (int i = 0; i <= n; ++i) labels.add (textOf (c.param, (float) i / (float) n).upToFirstOccurrenceOf (" ", false, false));
        const float fs = jlimit (7.0f, 10.0f, ring * 0.2f);
        g.setColour (spec.ink);
        g.setFont (font (fs, false));
        for (int i = 0; i < labels.size(); ++i)
        {
            const auto text = labels[i].upToFirstOccurrenceOf ("|", false, false);
            const float at01 = labels[i].contains ("|") ? labels[i].fromFirstOccurrenceOf ("|", false, false).getFloatValue()
                                                        : (labels.size() > 1 ? (float) i / (float) (labels.size() - 1) : 0.5f);
            const float a = angleFor (c.param, at01), rl = ring + fs * 0.9f;
            g.drawText (text, Rectangle<float> (40, fs + 2).withCentre ({ o.x + rl * std::sin (a), o.y - rl * std::cos (a) }), Justification::centred, false);
        }
        if (c.caption.isNotEmpty())
        {
            g.setFont (font (jlimit (8.0f, 11.0f, ring * 0.24f), true));
            g.drawFittedText (c.caption.toUpperCase(), Rectangle<float> (o.x - ring - 24.0f, o.y + ring + fs + 2.0f, ring * 2.0f + 48.0f, 26.0f).toNearestInt(),
                              Justification::centredTop, 2, 0.8f);
        }
    }

    // a module key: cream when on, dark when off
    static void moduleKey (Graphics& g, Rectangle<float> b, bool on, const String& label)
    {
        g.setColour (Colours::black.withAlpha (0.33f));
        g.fillRoundedRectangle (b.translated (1.0f, 2.0f), 2.0f);
        if (on) g.setColour (Colour (0xfffffcd1));
        else g.setGradientFill (ColourGradient (Colour (0xff484845), 0, b.getY(), Colour (0xff171817), 0, b.getBottom(), false));
        g.fillRoundedRectangle (b, 2.0f);
        g.setColour (Colours::white.withAlpha (0.5f));
        g.drawHorizontalLine ((int) b.getY() + 1, b.getX() + 2, b.getRight() - 2);
        g.setColour (Colours::black.withAlpha (0.8f));
        g.drawRoundedRectangle (b, 2.0f, 1.0f);
        g.setColour (on ? Colour (0xff282820) : Colour (0xffe6e5dd));
        g.setFont (font (jlimit (7.5f, 11.0f, b.getHeight() * 0.42f), true));
        g.drawFittedText (label, b.reduced (3.0f, 1.0f).toNearestInt(), Justification::centred, 2, 0.7f);
    }
    void paintModuleKeys (Graphics& g, const Control& c)
    {
        const int n = steps (c.param) + 1, ch = choice (c.param);
        if (c.marks.size() == 1)   // one key alone: on / off
            moduleKey (g, { c.x, c.y, c.w, c.h }, ch > 0, c.marks[0]);
        else
        {
            const bool vertical = c.h > c.w * 1.5f;
            for (int i = 0; i < n; ++i)
            {
                const auto b = vertical ? Rectangle<float> (c.x, c.y + c.h * (float) i / (float) n, c.w, c.h / (float) n).reduced (0.0f, 1.5f)
                                        : Rectangle<float> (c.x + c.w * (float) i / (float) n, c.y, c.w / (float) n, c.h).reduced (1.5f, 0.0f);
                const String label = i < c.marks.size() ? c.marks[i] : textOf (c.param, n > 1 ? (float) i / (float) (n - 1) : 0.0f);
                moduleKey (g, b, i == ch, label);
            }
        }
        if (c.caption.isNotEmpty())
        {
            g.setColour (spec.ink);
            g.setFont (font (9.0f, true));
            g.drawFittedText (c.caption.toUpperCase(), Rectangle<float> (c.x - 20, c.y - 14, c.w + 40, 12).toNearestInt(), Justification::centred, 1, 0.8f);
        }
    }

    // the module's screws: a dark dome with an x
    static void moduleScrew (Graphics& g, Point<float> p, float d)
    {
        const auto r = Rectangle<float> (d, d).withCentre (p);
        radialFill (g, r, 0.35f, 0.3f, { { 0.0f, Colour (0xff888888) }, { 0.7f, Colour (0xff222222) }, { 1.0f, Colour (0xff222222) } });
        g.setColour (Colours::black.withAlpha (0.7f));
        g.drawEllipse (r, 1.0f);
        g.setColour (Colours::black);
        const float k = d * 0.22f;
        g.drawLine (p.x - k, p.y - k, p.x + k, p.y + k, 1.2f);
        g.drawLine (p.x - k, p.y + k, p.x + k, p.y - k, 1.2f);
    }

    //==========================================================================
    // the hardware control sets: the console strip (knobs in five cap colours, keys with LEDs, the LED ladder, the
    // bar meter, the fader), the opto leveler, the FET limiter, the 670 and the mastering vari-mu. Each is drawn in
    // its design's own units (u = design unit in panel units), turned with its value
    using Stops = std::vector<std::pair<float, uint32>>;
    static ColourGradient grad (const AffineTransform& t, Point<float> p1, Point<float> p2, const Stops& stops)
    {
        ColourGradient gr (Colour (stops.front().second), p1.transformedBy (t), Colour (stops.back().second), p2.transformedBy (t), false);
        for (auto& s : stops)
            if (s.first > 0.0f && s.first < 1.0f) gr.addColour (s.first, Colour (s.second));
        return gr;
    }
    static Path disc (float cx, float cy, float rx, float ry) { Path p; p.addEllipse (cx - rx, cy - ry, rx * 2.0f, ry * 2.0f); return p; }
    static Path poly (std::initializer_list<float> xy)
    {
        Path p;
        const float* v = xy.begin();
        p.startNewSubPath (v[0], v[1]);
        for (size_t i = 2; i + 1 < xy.size(); i += 2) p.lineTo (v[i], v[i + 1]);
        p.closeSubPath();
        return p;
    }
    // a path stroked in design units
    static void strokeIn (Graphics& g, Path p, const AffineTransform& t, float width, float u, Colour colour)
    {
        p.applyTransform (t);
        g.setColour (colour);
        g.strokePath (p, PathStrokeType (width * u, PathStrokeType::curved, PathStrokeType::rounded));
    }
    // a soft shadow: the shape a few times, slightly grown, faint
    static void shadowOf (Graphics& g, const Path& p, const AffineTransform& t, float alpha, float grow)
    {
        for (int i = 0; i < 4; ++i)
        {
            g.setColour (Colours::black.withAlpha (alpha * 0.25f));
            g.fillPath (p, AffineTransform::scale (1.0f + grow * (float) (3 - i) / 3.0f).followedBy (t));
        }
    }
    static std::pair<uint32, uint32> consolePalette (Colour c)
    {
        switch (c.getARGB())
        {
            case 0xffc34c26: return { 0xffc34c26, 0xff7d2412 };   // red
            case 0xff29934a: return { 0xff29934a, 0xff11602e };   // green
            case 0xff2b9baa: return { 0xff2b9baa, 0xff17616b };   // teal
            case 0xff424448: return { 0xff424448, 0xff17191c };   // black
            default:         return { 0xfff0f0ed, 0xffb5b8bb };   // silver
        }
    }
    static const Stops& chromeStops()
    {
        static const Stops s { { 0.0f, 0xff484e4c }, { 0.2f, 0xfff6faf7 }, { 0.4f, 0xff999e9a }, { 0.6f, 0xfff0f1ea }, { 1.0f, 0xff343c38 } };
        return s;
    }
    static bool styledKnob (KnobStyle s)
    {
        return s == KnobStyle::console || s == KnobStyle::opto || s == KnobStyle::chrome || s == KnobStyle::fet || s == KnobStyle::fetSmall
            || s == KnobStyle::limiter || s == KnobStyle::handle || s == KnobStyle::bar;
    }
    // each family's knob radius in its design's units
    static float designRadius (KnobStyle s)
    {
        switch (s)
        {
            case KnobStyle::console:  return 20.0f;
            case KnobStyle::opto:     return 30.0f;
            case KnobStyle::chrome:   return 13.0f;
            case KnobStyle::fet:      return 38.0f;
            case KnobStyle::fetSmall: return 14.0f;
            case KnobStyle::limiter:  return 56.0f;
            case KnobStyle::handle:   return 23.0f;
            case KnobStyle::bar:      return 30.0f;
            default:                  return 20.0f;
        }
    }

    bool paintStyledKnob (Graphics& g, const Control& c)
    {
        if (! styledKnob (c.style)) return false;
        const int n = c.param >= 0 ? steps (c.param) : 0;
        const float v = n > 0 ? (float) choice (c.param) / (float) n : value (c.param);
        const float a = angleFor (c.param, v);
        const Point<float> o (c.x, c.y);
        const float u = c.w * 0.5f / designRadius (c.style);
        const auto still = AffineTransform::scale (u).translated (o);
        const auto t = AffineTransform::scale (u).rotated (a).translated (o);
        switch (c.style)
        {
            case KnobStyle::console:   // the console strip: a dark skirt, a coloured cap, a straight pointer
            {
                const auto pal = consolePalette (c.colour);
                g.setColour (Colour (0xff11151b));
                g.fillPath (disc (0, 1, 20, 20), still);
                shadowOf (g, disc (1, 2, 17.5f, 17.5f), still, 0.9f, 0.08f);
                g.setGradientFill (grad (still, { -17.5f, -17.5f }, { 10.5f, 17.5f }, { { 0.0f, pal.first }, { 1.0f, pal.second } }));
                g.fillPath (disc (0, 0, 17.5f, 17.5f), still);
                strokeIn (g, disc (0, 0, 17.5f, 17.5f), still, 1.2f, u, Colour (0xff9da7af));
                Path ptr;
                ptr.startNewSubPath (0, 0);
                ptr.lineTo (0, -16);
                strokeIn (g, ptr, t, 3.0f, u, Colour (pal.first == 0xfff0f0ed ? 0xff252a32 : 0xffeef1e8));
                break;
            }
            case KnobStyle::opto:      // the opto leveler: a big black knob with a white index stripe
            {
                shadowOf (g, disc (4, 9, 31, 34), still, 0.35f, 0.08f);
                g.setGradientFill (grad (t, { -30, 0 }, { 30, 0 }, { { 0.0f, 0xff121313 }, { 0.3f, 0xff656765 }, { 0.5f, 0xff141615 }, { 1.0f, 0xff080909 } }));
                g.fillPath (disc (0, 0, 30, 30), t);
                strokeIn (g, disc (0, 0, 30, 30), t, 1.0f, u, Colour (0xff222222));
                g.setGradientFill (grad (t, { -29, 0 }, { 23, 0 }, { { 0.0f, 0xff131413 }, { 0.3f, 0xff3b3d3a }, { 0.6f, 0xff171918 }, { 1.0f, 0xff020303 } }));
                g.fillPath (disc (-3, -1, 26, 28), t);
                Path lit;
                lit.startNewSubPath (-14, -24); lit.quadraticTo (-23, -4, -15, 24); lit.lineTo (-9, 29); lit.lineTo (-7, -29); lit.closeSubPath();
                g.setColour (Colour (0xff545454).withAlpha (0.65f));
                g.fillPath (lit, t);
                Path dark;
                dark.startNewSubPath (7, -29); dark.lineTo (9, 29); dark.lineTo (18, 24); dark.quadraticTo (23, 0, 17, -24); dark.closeSubPath();
                g.setColour (Colour (0xff050606));
                g.fillPath (dark, t);
                g.setColour (Colour (0xffdddcd4));
                g.fillPath (poly ({ -2, -29, -4, 0, 1, 7, 4, -29 }), t);
                Path line;
                line.startNewSubPath (-1, -27); line.lineTo (-1, -2);
                strokeIn (g, line, t, 1.7f, u, Colours::white);
                Path rim;
                rim.startNewSubPath (-23, -15); rim.quadraticTo (-30, 1, -21, 17);
                strokeIn (g, rim, t, 1.5f, u, Colour (0xffaaaaaa).withAlpha (0.7f));
                break;
            }
            case KnobStyle::chrome:    // the opto's small chrome knob
            {
                shadowOf (g, disc (2, 5, 15, 12), still, 0.3f, 0.1f);
                g.setGradientFill (grad (t, { -13, 0 }, { 13, 0 }, { { 0.0f, 0xfff6f5e9 }, { 0.23f, 0xff7b7c75 }, { 0.45f, 0xffffffff }, { 0.7f, 0xff595a56 }, { 1.0f, 0xffd0d0c7 } }));
                g.fillPath (disc (0, 0, 13, 13), t);
                strokeIn (g, disc (0, 0, 13, 13), t, 1.0f, u, Colour (0xff909089));
                g.setGradientFill (grad (still, { -9, -9 }, { 6.3f, 9 }, { { 0.0f, 0xffdddddb }, { 0.45f, 0xffc8c9c6 }, { 0.7f, 0xffd3d4d1 }, { 1.0f, 0xffbdbfbc } }));
                g.fillPath (disc (0, 0, 9, 9), still);
                strokeIn (g, disc (0, 0, 9, 9), still, 1.0f, u, Colour (0xff666666));
                const auto bar = poly ({ -2, -11, 2, -11, 2, 9, -2, 9 });
                g.setGradientFill (grad (t, { -2, 0 }, { 2, 0 }, { { 0.0f, 0xfff6f5e9 }, { 0.45f, 0xffffffff }, { 1.0f, 0xff595a56 } }));
                g.fillPath (bar, t);
                strokeIn (g, bar, t, 0.7f, u, Colour (0xff777777));
                break;
            }
            case KnobStyle::fet:       // the FET limiter's big dial: black skirt, silver centre with a star
            case KnobStyle::fetSmall:  // its small silver dial
            {
                const bool small = c.style == KnobStyle::fetSmall;
                shadowOf (g, small ? disc (3, 4, 15, 16) : disc (5, 6, 39, 38), still, 0.65f, 0.05f);
                if (! small)
                {
                    g.setGradientFill (grad (t, { -38, 0 }, { 38, 0 }, { { 0.0f, 0xff161717 }, { 0.3f, 0xff585a59 }, { 0.55f, 0xff232424 }, { 1.0f, 0xff050606 } }));
                    g.fillPath (disc (0, 0, 38, 38), t);
                    strokeIn (g, disc (0, 0, 38, 38), t, 0.7f, u, Colour (0xff92918e));
                    Path rim;
                    rim.startNewSubPath (-29, -22); rim.quadraticTo (-39, 0, -28, 22);
                    strokeIn (g, rim, t, 1.7f, u, Colour (0xffa8a8a6));
                    Path index;
                    index.startNewSubPath (-2, -37); index.lineTo (-2, -25);
                    strokeIn (g, index, t, 2.0f, u, Colours::white);
                }
                const float sr = small ? 14.0f : 20.0f;
                g.setGradientFill (grad (t, { -sr, 0 }, { sr, 0 }, { { 0.0f, 0xff858787 }, { 0.28f, 0xffe1e2df }, { 0.5f, 0xfffafbf8 }, { 0.74f, 0xffb4b6b4 }, { 1.0f, 0xff666967 } }));
                g.fillPath (disc (0, 0, sr, sr), t);
                strokeIn (g, disc (0, 0, sr, sr), t, 0.7f, u, Colour (0xffbdbebc));
                if (small)
                {
                    g.setColour (Colour (0xff373737));
                    g.fillPath (poly ({ 0, -13, -2, -6, 1, -4 }), t);
                }
                else
                {
                    g.setColour (Colour (0xffe4e5e1).withAlpha (0.6f));
                    g.fillPath (poly ({ 0, -20, -5, -4, -18, 8, 0, 2, 13, 16, 5, -1, 17, -11, 1, -4 }), t);
                    strokeIn (g, disc (0, 0, 18, 18), t, 0.5f, u, Colour (0xfff4f4ef));
                }
                break;
            }
            case KnobStyle::limiter:   // the 670's big black knob: grooved rim, white chevron and dot
            {
                shadowOf (g, disc (3, 8, 56, 54), still, 0.65f, 0.04f);
                g.setGradientFill (grad (t, { -56, 0 }, { 56, 0 }, { { 0.0f, 0xff0b0e0c }, { 0.25f, 0xff333733 }, { 0.45f, 0xff080a09 }, { 0.8f, 0xff070908 }, { 1.0f, 0xff282d29 } }));
                g.fillPath (disc (0, 0, 56, 56), t);
                strokeIn (g, disc (0, 0, 56, 56), t, 2.0f, u, Colour (0xff181a19));
                Path grooves;
                grooves.startNewSubPath (-47, -29); grooves.quadraticTo (-10, -64, 35, -43);
                grooves.startNewSubPath (-48, 29); grooves.quadraticTo (-14, 61, 30, 44);
                strokeIn (g, grooves, t, 6.0f, u, Colour (0xff666866));
                g.setColour (Colour (0xff080909));
                g.fillPath (disc (0, 0, 46, 46), t);
                strokeIn (g, disc (0, 0, 46, 46), t, 2.0f, u, Colour (0xff282a28));
                strokeIn (g, disc (0, 0, 38, 38), t, 2.0f, u, Colour (0xff171a17));
                g.setColour (Colour (0xff090b0a));
                g.fillPath (disc (0, 0, 28, 28), t);
                strokeIn (g, disc (0, 0, 28, 28), t, 1.5f, u, Colour (0xff202320));
                Path chevron;
                chevron.startNewSubPath (-7, -53); chevron.lineTo (0, -63); chevron.lineTo (7, -53);
                strokeIn (g, chevron, t, 2.0f, u, Colour (0xffeeeeee));
                g.setColour (Colour (0xffe5e7e1));
                g.fillPath (disc (0, -39, 4, 4), t);
                break;
            }
            case KnobStyle::handle:    // the 670's handle knob: a black bar with a chrome arrow
            {
                shadowOf (g, disc (3, 8, 25, 27), still, 0.65f, 0.05f);
                g.setGradientFill (grad (t, { -23, 0 }, { 23, 0 }, { { 0.0f, 0xff0b0e0c }, { 0.25f, 0xff333733 }, { 0.45f, 0xff080a09 }, { 0.8f, 0xff070908 }, { 1.0f, 0xff282d29 } }));
                g.fillPath (disc (0, 0, 23, 23), t);
                strokeIn (g, disc (0, 0, 23, 23), t, 2.0f, u, Colour (0xff181a19));
                const auto handle = poly ({ -10, -28, -12, 44, 8, 43, 14, -15 });
                g.setGradientFill (grad (t, { -12, -28 }, { 14, 44 }, { { 0.0f, 0xff272b27 }, { 0.35f, 0xff080b09 }, { 1.0f, 0xff070908 } }));
                g.fillPath (handle, t);
                g.setColour (Colour (0xff090b0a));
                g.fillPath (disc (0, 0, 14, 14), t);
                strokeIn (g, disc (0, 0, 14, 14), t, 1.5f, u, Colour (0xff202320));
                const auto arrow = poly ({ -8, -17, -5, -39, 6, -20 });
                g.setGradientFill (grad (t, { -8, 0 }, { 6, 0 }, chromeStops()));
                g.fillPath (arrow, t);
                strokeIn (g, arrow, t, 2.0f, u, Colour (0xff6b706e));
                g.setColour (Colour (0xffe1e5e2));
                g.fillPath (poly ({ -4, -21, -4, -32, 1, -22 }), t);
                break;
            }
            case KnobStyle::bar:       // the mastering vari-mu's flat-sided bar knob
            {
                const float r = 30.0f;
                g.setColour (Colour (0xff111313));
                g.fillPath (disc (0, 4, r - 6, r), t);
                Path left;
                left.startNewSubPath (-13, -r + 4); left.quadraticTo (-25, 0, -15, r - 2); left.lineTo (-6, r); left.lineTo (-6, -r + 1); left.closeSubPath();
                g.setColour (Colour (0xff414440));
                g.fillPath (left, t);
                g.setGradientFill (grad (t, { -7, 0 }, { 10, 0 }, { { 0.0f, 0xff343735 }, { 0.4f, 0xff4f514d }, { 0.65f, 0xff272b28 }, { 1.0f, 0xff111512 } }));
                g.fillPath (poly ({ -6, -r + 1, 7, -r + 1, 10, r - 1, -7, r }), t);
                Path right;
                right.startNewSubPath (8, -r + 2); right.quadraticTo (25, 0, 15, r - 2); right.lineTo (8, r); right.closeSubPath();
                g.setColour (Colour (0xff0a0c0b));
                g.fillPath (right, t);
                Path ptr;
                ptr.startNewSubPath (0, -r + 2); ptr.lineTo (0, -5);
                strokeIn (g, ptr, t, 2.0f, u, Colour (0xffe4e4dc));
                break;
            }
            default: return false;
        }
        return true;
    }

    // their printed scales and captions
    bool paintStyledScale (Graphics& g, const Control& c)
    {
        if (! styledKnob (c.style)) return false;
        const Point<float> o (c.x, c.y);
        const float u = c.w * 0.5f / designRadius (c.style);
        const int n = c.param >= 0 && c.param < params.size() ? steps (c.param) : 0;
        StringArray labels = c.marks;
        if (labels.isEmpty() && n > 0 && n <= 12)
            for (int i = 0; i <= n; ++i) labels.add (textOf (c.param, (float) i / (float) n).upToFirstOccurrenceOf (" ", false, false));
        auto posOf = [&] (int i)
        {
            return labels[i].contains ("|") ? labels[i].fromFirstOccurrenceOf ("|", false, false).getFloatValue()
                                             : (labels.size() > 1 ? (float) i / (float) (labels.size() - 1) : 0.5f);
        };
        auto textAt = [&] (int i) { return labels[i].upToFirstOccurrenceOf ("|", false, false); };
        // labels round the knob at radius rl (design units), upright or turned along the circle
        auto ring = [&] (float rl, float size, Colour col, bool turned, Colour high = {})
        {
            g.setFont (font (size * jmin (u, 1.3f), true));   // a big knob doesn't get huge print
            for (int i = 0; i < labels.size(); ++i)
            {
                const float a = angleFor (c.param, posOf (i));
                const Point<float> at (o.x + rl * u * std::sin (a), o.y - rl * u * std::cos (a));
                const auto text = textAt (i);
                g.setColour (! high.isTransparent() && text.startsWith ("+") ? high : col);
                if (turned)
                {
                    Graphics::ScopedSaveState s (g);
                    g.addTransform (AffineTransform::rotation (a, at.x, at.y));
                    g.drawText (text, Rectangle<float> (60.0f * u, size * u + 4).withCentre (at), Justification::centred, false);
                }
                else
                    g.drawText (text, Rectangle<float> (60.0f * u, size * u + 4).withCentre (at), Justification::centred, false);
            }
        };
        auto caption = [&] (float dy, float size, Colour col)   // dy < 0: above the knob
        {
            if (c.caption.isEmpty()) return;
            g.setColour (col);
            g.setFont (font (jmax (8.0f, size * jmin (u, 1.25f)), true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (o.x - 90, o.y + dy * u - 7, 180, 14), Justification::centred, false);
        };
        const auto ink = spec.ink;
        switch (c.style)
        {
            case KnobStyle::console:
            {
                for (int i = 0; i < 11; ++i)   // the dotted scale
                {
                    const float a = angleFor (-1, (float) i / 10.0f), d = (i % 2 ? 1.2f : 1.8f) * u;
                    g.setColour (Colour (0xff94a5b9));
                    g.fillEllipse (Rectangle<float> (d * 2, d * 2).withCentre ({ o.x + 23 * u * std::sin (a), o.y - 23 * u * std::cos (a) }));
                }
                ring (33.0f, 8.0f, Colour (0xffa2adc1), false);
                caption (34.0f, 10.0f, Colour (0xff9ca9c1));
                break;
            }
            case KnobStyle::opto:   ring (43.0f, 11.0f, ink, true);  caption (72.0f, 9.0f, ink); break;
            case KnobStyle::chrome: ring (22.0f, 8.0f, ink, false);  caption (26.0f, 8.0f, ink); break;
            case KnobStyle::fet:    ring (49.0f, 9.0f, ink, false);  caption (65.0f, 8.0f, ink); break;
            case KnobStyle::fetSmall: ring (24.0f, 8.0f, ink, false); caption (34.0f, 8.0f, ink); break;
            case KnobStyle::limiter: ring (69.0f, 10.0f, ink, true); caption (-86.0f, 11.0f, ink); break;
            case KnobStyle::handle:  ring (40.0f, 10.0f, ink, false); caption (-56.0f, 11.0f, ink); break;
            case KnobStyle::bar:
            {
                if (n > 0)   // stepped: a ring with a tick per position
                {
                    strokeIn (g, disc (0, 0, 32, 32), AffineTransform::scale (u).translated (o), 1.0f, u, Colour (0xffb4b6ae));
                    for (int i = 0; i <= jmax (11, n); ++i)
                    {
                        const float a = angleFor (c.param, (float) i / (float) jmax (11, n));
                        g.setColour (Colour (0xffa6a99f));
                        g.drawLine (o.x + 23 * u * std::sin (a), o.y - 23 * u * std::cos (a), o.x + 32 * u * std::sin (a), o.y - 32 * u * std::cos (a), u);
                    }
                }
                ring (40.0f, 8.0f, ink, false);
                caption (-38.0f, 9.0f, ink);
                break;
            }
            default: break;
        }
        return true;
    }

    //==========================================================================
    // the chrome lever toggle (opto, 670, vari-mu): a hex nut and a lever that points up, down or across
    static bool chromeToggle (const Control& c) { return c.style == KnobStyle::opto || c.style == KnobStyle::limiter || c.style == KnobStyle::bar; }
    void paintChromeToggle (Graphics& g, const Control& c)
    {
        const int n = jmax (1, steps (c.param)), ch = choice (c.param);
        const float u = c.h / 36.0f;
        const Point<float> o (c.x + c.w * 0.5f, c.y + c.h * 0.5f);
        const auto t = AffineTransform::scale (u).translated (o);
        shadowOf (g, disc (2, 5, 14, 12), t, 0.3f, 0.1f);
        const auto nut = poly ({ -12, -5, -5, -12, 6, -11, 13, -3, 10, 9, -3, 13, -12, 6 });
        g.setGradientFill (grad (t, { -12, 0 }, { 13, 0 }, { { 0.0f, 0xfff6f5e9 }, { 0.23f, 0xff7b7c75 }, { 0.45f, 0xffffffff }, { 0.7f, 0xff595a56 }, { 1.0f, 0xffd0d0c7 } }));
        g.fillPath (nut, t);
        strokeIn (g, nut, t, 1.0f, u, Colour (0xff777777));
        g.setColour (Colour (0xff333333));
        g.fillPath (disc (0, 0, 8.7f, 8.7f), t);
        // the lever: down at the first position, up at the last, across in between
        const float a = MathConstants<float>::pi * (1.0f - (float) ch / (float) n);
        const auto lt = AffineTransform::scale (u).rotated (a).translated (o);
        Path lever;
        lever.startNewSubPath (-3, 2); lever.lineTo (-4, -14); lever.quadraticTo (0, -19, 4, -14); lever.lineTo (3, 2); lever.closeSubPath();
        g.setGradientFill (grad (lt, { -4, 0 }, { 4, 0 }, { { 0.0f, 0xfff6f5e9 }, { 0.3f, 0xff7b7c75 }, { 0.55f, 0xffffffff }, { 1.0f, 0xff595a56 } }));
        g.fillPath (lever, lt);
        strokeIn (g, lever, lt, 0.8f, u, Colour (0xff555555));
        g.setGradientFill (grad (t, { -6.5f, 0 }, { 6.5f, 0 }, { { 0.0f, 0xfff6f5e9 }, { 0.45f, 0xffffffff }, { 1.0f, 0xff595a56 } }));
        g.fillPath (disc (0, 0, 6.5f, 6.5f), t);
    }
    void paintChromeToggleLabels (Graphics& g, const Control& c)
    {
        const int n = c.param >= 0 && c.param < params.size() ? steps (c.param) : 1;
        StringArray labels = c.marks;
        if (labels.isEmpty())
            for (int i = 0; i <= n; ++i) labels.add (textOf (c.param, (float) i / (float) jmax (1, n)));
        const Point<float> o (c.x + c.w * 0.5f, c.y + c.h * 0.5f);
        g.setColour (spec.ink);
        g.setFont (font (8.5f, true));
        for (int i = 0; i < labels.size(); ++i)   // first below, last above, any others to the right
        {
            Rectangle<float> r;
            if (i == 0) r = { o.x - 50, c.y + c.h + 1, 100, 12 };
            else if (i == labels.size() - 1) r = { o.x - 50, c.y - 13, 100, 12 };
            else r = { o.x + c.h * 0.45f, o.y - 6, 80, 12 };
            g.drawText (labels[i].toUpperCase(), r, i > 0 && i < labels.size() - 1 ? Justification::centredLeft : Justification::centred, false);
        }
        if (c.caption.isNotEmpty())
        {
            g.setFont (font (9.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (o.x - 60, c.y - 27, 120, 12), Justification::centred, false);
        }
    }

    //==========================================================================
    // console keys: grey, white when on (or red), each with an LED; one key alone latches on and off
    static void consoleLed (Graphics& g, Point<float> at, float d, Colour on, bool lit)
    {
        const auto r = Rectangle<float> (d, d).withCentre (at);
        if (lit)
        {
            g.setColour (on.withAlpha (0.35f));
            g.fillEllipse (r.expanded (d * 0.4f));
            g.setColour (on);
        }
        else
            g.setColour (on.darker (1.6f).withMultipliedSaturation (0.6f));
        g.fillEllipse (r);
        g.setColour (Colours::black.withAlpha (0.5f));
        g.drawEllipse (r, 0.8f);
    }
    static Colour ledColour (const String& name)
    {
        return name == "red" ? Colour (0xffff3949) : name == "green" ? Colour (0xff65df43) : Colour (0xfffff423);
    }
    static void consoleKey (Graphics& g, Rectangle<float> b, bool on, bool red, const String& label)
    {
        g.setColour (Colours::black);
        g.fillRect (b.translated (1.0f, 2.0f));
        g.setGradientFill (red ? ColourGradient (Colour (0xffa53a39), 0, b.getY(), Colour (0xff70201f), 0, b.getBottom(), false)
                               : on ? ColourGradient (Colours::white, 0, b.getY(), Colour (0xffd3d6d7), 0, b.getBottom(), false)
                                    : ColourGradient (Colour (0xffb9bdc7), 0, b.getY(), Colour (0xff898f9c), 0, b.getBottom(), false));
        g.fillRect (b);
        g.setColour (Colours::white.withAlpha (0.38f));
        g.drawHorizontalLine ((int) b.getY() + 1, b.getX() + 1, b.getRight() - 1);
        g.setColour (Colours::black.withAlpha (0.8f));
        g.drawRect (b, 1.0f);
        g.setColour (red ? Colour (0xffeee2dc) : on ? Colour (0xff101318) : Colour (0xff171b25));
        g.setFont (font (jlimit (7.5f, 11.0f, b.getHeight() * 0.48f), true));
        g.drawFittedText (label, b.reduced (2.0f, 1.0f).toNearestInt(), Justification::centred, 2, 0.7f);
    }
    void paintConsoleKeys (Graphics& g, const Control& c)
    {
        const int n = steps (c.param) + 1, ch = choice (c.param);
        const bool red = c.colour.getARGB() == 0xffa53a39;
        const auto led = ledColour (red ? "red" : "yellow");
        const float d = jlimit (6.0f, 11.0f, c.h * 0.4f);
        if (c.light)   // the fast-attack bar: its label, then a small bar lit when on
        {
            g.setColour (Colour (0xff9aa7be));
            g.setFont (font (8.5f, true));
            g.drawText (c.marks.isEmpty() ? String ("F.ATK") : c.marks[0], Rectangle<float> (c.x, c.y, c.w * 0.5f, c.h), Justification::centredRight, false);
            const auto bar = Rectangle<float> (c.x + c.w * 0.55f, c.y + c.h * 0.3f, c.w * 0.4f, c.h * 0.4f);
            g.setColour (ch > 0 ? Colour (0xffe9e7d3) : Colour (0xff4f555e));
            g.fillRect (bar);
            g.setColour (Colours::black);
            g.drawRect (bar, 1.0f);
            return;
        }
        if (c.marks.size() == 1)   // a single latching key, its LED on the left
        {
            consoleLed (g, { c.x + d * 0.6f, c.y + c.h * 0.5f }, d, led, ch > 0);
            consoleKey (g, Rectangle<float> (c.x + d * 1.7f, c.y, c.w - d * 1.7f, c.h), ch > 0, red, c.marks[0]);
        }
        else   // a row of keys, one per choice, LEDs under them
        {
            const float keyH = c.h - d - 4.0f;
            for (int i = 0; i < n; ++i)
            {
                const auto b = Rectangle<float> (c.x + c.w * (float) i / (float) n, c.y, c.w / (float) n, keyH).reduced (1.5f, 0.0f);
                const String label = i < c.marks.size() ? c.marks[i] : textOf (c.param, n > 1 ? (float) i / (float) (n - 1) : 0.0f);
                consoleKey (g, b, i == ch, red, label);
                consoleLed (g, { b.getCentreX(), c.y + keyH + 3.0f + d * 0.5f }, d, led, i == ch);
            }
        }
        if (c.caption.isNotEmpty())
        {
            g.setColour (Colour (0xff9ca9c1));
            g.setFont (font (10.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 30, c.y - 15, c.w + 60, 12), Justification::centred, false);
        }
    }

    // the FET limiter's push buttons: a column of square keys, the one pressed lit; labels beside (light = on the left)
    void paintPushStack (Graphics& g, const Control& c)
    {
        const int n = steps (c.param) + 1, ch = choice (c.param);
        const float kh = c.h / (float) n;
        g.setFont (font (jlimit (8.0f, 11.0f, kh * 0.34f), false));
        for (int i = 0; i < n; ++i)
        {
            const auto b = Rectangle<float> (c.x, c.y + kh * (float) i, c.w, kh);
            g.setColour (Colour (0xff060606));
            g.fillRect (b);
            g.setColour (Colour (0xff4b4745));
            g.drawRect (b, 0.7f);
            const auto in = b.reduced (b.getWidth() * 0.2f, b.getHeight() * 0.08f);
            g.setColour (i == ch ? Colour (0xff4d3930) : Colour (0xff151414));
            g.fillRect (in);
            g.setColour (i == ch ? Colour (0xffd1a581) : Colour (0xff65615b));
            g.drawHorizontalLine ((int) in.getY() + 1, in.getX(), in.getRight());
            const String label = i < c.marks.size() ? c.marks[i] : textOf (c.param, n > 1 ? (float) i / (float) (n - 1) : 0.0f);
            g.setColour (spec.ink);
            if (c.light) g.drawText (label, Rectangle<float> (c.x - 46, b.getY(), 40, b.getHeight()), Justification::centredRight, false);
            else g.drawText (label, Rectangle<float> (b.getRight() + 6, b.getY(), 40, b.getHeight()), Justification::centredLeft, false);
        }
        if (c.caption.isNotEmpty())
        {
            g.setColour (spec.ink);
            g.setFont (font (9.0f, false));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 40, c.y - 16, c.w + 80, 12), Justification::centred, false);
        }
    }

    //==========================================================================
    // console meters: the gain-reduction LED ladder (marks = its steps in dB) and the bar meter (no marks)
    void paintConsoleLed (Graphics& g, const Control& c, float level)
    {
        const auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        if (c.marks.size() > 0)
        {
            const float gr = level * 20.0f;   // the needle is gain reduction / 20 dB
            g.setColour (Colour (0xff8895a9));
            g.drawRect (r, 1.0f);
            const int rows = c.marks.size();
            const float rh = (c.h - 10.0f) / (float) rows, d = jlimit (6.0f, 10.0f, rh * 0.45f);
            g.setFont (font (9.0f, true));
            for (int i = 0; i < rows; ++i)
            {
                const float y = c.y + 5.0f + rh * ((float) i + 0.5f), db = c.marks[i].getFloatValue();
                consoleLed (g, { c.x + 4.0f + d * 0.5f, y }, d, ledColour ("green"), false);
                g.setColour (Colour (0xff8e9baf));
                g.drawText (c.marks[i], Rectangle<float> (c.x, y - 6, c.w, 12), Justification::centred, false);
                consoleLed (g, { c.x + c.w - 4.0f - d * 0.5f, y }, d, ledColour (db >= 14.0f ? "red" : "yellow"), gr >= db);
            }
            if (c.caption.isNotEmpty())
            {
                g.setColour (Colour (0xff9ca9c1));
                g.setFont (font (10.0f, true));
                g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 30, c.y - 15, c.w + 60, 12), Justification::centred, false);
            }
            return;
        }
        // the bar: a dark well, the scale beside it, lit from the bottom
        const auto well = r.withTrimmedLeft (c.w * 0.42f).reduced (0.0f, 2.0f);
        g.setColour (Colour (0xff080c0c));
        g.fillRect (well);
        g.setColour (Colour (0xff35372b));
        g.drawRect (well, 1.0f);
        const auto inner = well.reduced (2.0f);
        ColourGradient bar (Colour (0xffb16c10), 0, inner.getBottom(), Colour (0xffd74221), 0, inner.getY(), false);
        bar.addColour (0.4, Colour (0xff808d26));
        bar.addColour (0.78, Colour (0xffac7020));
        g.setGradientFill (bar);
        g.setOpacity (0.12f);
        g.fillRect (inner);
        g.setOpacity (1.0f);
        g.fillRect (inner.withTop (inner.getBottom() - inner.getHeight() * jlimit (0.0f, 1.0f, level)));
        g.setFont (font (8.0f, true));
        const int steps = 16;
        for (int i = 0; i <= steps; ++i)
        {
            const int db = 16 - i * 4;
            const float y = inner.getY() + inner.getHeight() * (float) i / (float) steps;
            g.setColour (db > 0 ? Colour (0xffa54c36) : Colour (0xff839b55));
            g.drawText (String (std::abs (db)), Rectangle<float> (c.x, y - 5, c.w * 0.4f, 10), Justification::centred, false);
        }
        if (c.caption.isNotEmpty())
        {
            g.setColour (Colour (0xff9ca9c1));
            g.setFont (font (10.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 30, c.y - 15, c.w + 60, 12), Justification::centred, false);
        }
    }

    // the console fader: a slot with scales either side, a grey cap with lines
    Rectangle<float> consoleFaderCap (const Control& c) const
    {
        const float kx = c.w / 80.0f, ky = c.h / 322.0f, v = value (c.param);
        return { c.x + 25.0f * kx, c.y + (296.0f - 266.0f * v - 22.0f) * ky, 25.0f * kx, 45.0f * ky };
    }
    void paintConsoleFader (Graphics& g, const Control& c)
    {
        const float kx = c.w / 80.0f, ky = c.h / 322.0f;
        g.setColour (Colour (0xff080b0d));
        g.fillRect (c.x + 36.0f * kx, c.y + 12.0f * ky, 5.0f * kx, 296.0f * ky);
        const int labels = c.marks.size();
        g.setFont (font (8.0f, true));
        for (int i = 0; i < 40; ++i)
        {
            g.setColour (Colour (0xff71819a));
            const float y = c.y + (28.0f + (float) i * 7.0f) * ky;
            g.drawLine (c.x + 23.0f * kx, y, c.x + 26.0f * kx, y, 0.6f);
            g.drawLine (c.x + 52.0f * kx, y, c.x + 55.0f * kx, y, 0.6f);
        }
        for (int i = 0; i < labels; ++i)   // the marks, top to bottom over the travel
        {
            const float y = c.y + (30.0f + 266.0f * (float) i / (float) jmax (1, labels - 1)) * ky;
            g.setColour (Colour (0xff8e9bb0));
            g.drawLine (c.x + 21.0f * kx, y, c.x + 26.0f * kx, y, 1.0f);
            g.drawLine (c.x + 52.0f * kx, y, c.x + 57.0f * kx, y, 1.0f);
            g.setColour (Colour (0xff91a2bc));
            g.drawText (c.marks[i], Rectangle<float> (c.x, y - 5, 21.0f * kx, 10), Justification::centred, false);
            g.drawText (c.marks[i], Rectangle<float> (c.x + 57.0f * kx, y - 5, 23.0f * kx, 10), Justification::centred, false);
        }
        const auto cap = consoleFaderCap (c);
        g.setColour (Colour (0xff080a0d));
        g.fillRect (cap.translated (0.0f, 2.0f * ky).withWidth (29.0f * kx).withHeight (48.0f * ky));
        ColourGradient cg (Colour (0xffe2e5e9), 0, cap.getY(), Colour (0xffe0e3e8), 0, cap.getBottom(), false);
        cg.addColour (0.5, Colour (0xffa2a7b0));
        g.setGradientFill (cg);
        g.fillRect (cap);
        g.setColour (Colour (0xff333b46));
        g.drawRect (cap, 1.0f);
        for (float l : { 5.0f, 10.0f, 15.0f, 29.0f, 34.0f, 39.0f })
        {
            g.setColour (Colour (0xff6a717e));
            g.drawLine (cap.getX() + 2.0f * kx, cap.getY() + l * ky, cap.getRight() - 2.0f * kx, cap.getY() + l * ky, 0.8f);
        }
        g.setColour (Colour (0xff424957));
        g.drawLine (cap.getX(), cap.getY() + 22.0f * ky, cap.getRight(), cap.getY() + 22.0f * ky, 2.0f);
        if (c.caption.isNotEmpty())
        {
            g.setColour (Colour (0xff9ca9c1));
            g.setFont (font (10.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 20, c.y - 14, c.w + 40, 12), Justification::centred, false);
        }
    }

    // the 670's lamp: a chrome ring round an amber glass that glows
    void paintAmberLamp (Graphics& g, const Control& c)
    {
        const float u = c.w * 0.5f / 22.0f;
        const auto t = AffineTransform::scale (u).translated (c.x, c.y);
        g.setGradientFill (grad (t, { -22, 0 }, { 22, 0 }, chromeStops()));
        g.fillPath (disc (0, 0, 22, 22), t);
        strokeIn (g, disc (0, 0, 22, 22), t, 2.0f, u, Colour (0xff474b3e));
        ColourGradient glass (Colour (0xffffffb5), Point<float> (c.x, c.y), Colour (0xffad5428), Point<float> (c.x + 17.0f * u, c.y), true);
        glass.addColour (0.35, Colour (0xffffe778));
        glass.addColour (0.65, Colour (0xffff9a45));
        g.setGradientFill (glass);
        g.fillPath (disc (0, 0, 17, 17), t);
        strokeIn (g, disc (0, 0, 17, 17), t, 2.0f, u, Colour (0xffe6c39a));
        g.setColour (Colour (0xfffff0a1).withAlpha (0.7f));
        for (int i = 0; i < 12; ++i)
            g.fillPath (disc (std::sin ((float) i * 2.4f) * 11.0f, std::cos ((float) i * 2.4f) * 11.0f, 2, 2), t);
        if (c.caption.isNotEmpty())
        {
            g.setColour (spec.ink);
            g.setFont (font (9.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 50, c.y + 26.0f * u, 100, 12), Justification::centred, false);
        }
    }

    // a meter's case and paper by family; returns the scale's inks
    struct VuInks { Colour ink, red, needle; bool vuText = true; };
    VuInks paintVuCase (Graphics& g, const Control& c, Rectangle<float> r)
    {
        auto paperFill = [&] (const Stops& stops, Colour edge, float width, float corner)
        {
            g.setGradientFill (grad ({}, r.getTopLeft(), r.getBottomLeft(), stops));
            g.fillRoundedRectangle (r, corner);
            g.setColour (edge);
            g.drawRoundedRectangle (r, corner, width);
        };
        switch (c.style)
        {
            case KnobStyle::opto:   // a bevelled frame, angled at the corners
            {
                const auto b = r.expanded (r.getWidth() * 0.1f, r.getHeight() * 0.23f);
                g.setGradientFill (grad ({}, b.getTopLeft(), b.getBottomRight(), { { 0.0f, 0xff939b98 }, { 0.48f, 0xff525e5a }, { 1.0f, 0xff90958f } }));
                g.fillRect (b);
                g.setColour (Colour (0xff9b9d95));
                g.drawRect (b, 1.0f);
                g.setColour (Colour (0xff66736e).withAlpha (0.7f));
                Path chamfer;
                chamfer.addQuadrilateral (b.getX(), b.getY(), b.getRight(), b.getY(), r.getRight(), r.getY(), r.getX(), r.getY());
                chamfer.addQuadrilateral (r.getX(), r.getBottom(), r.getRight(), r.getBottom(), b.getRight(), b.getBottom(), b.getX(), b.getBottom());
                g.fillPath (chamfer);
                paperFill ({ { 0.0f, 0xffa47c47 }, { 0.25f, 0xffefd3a0 }, { 0.8f, 0xffefd6a6 }, { 1.0f, 0xffb99463 } }, Colour (0xff353b32), 2.0f, 0.0f);
                return { Colour (0xff594732), Colour (0xffa83d2c), Colour (0xff393a30) };
            }
            case KnobStyle::fet:    // a black frame, a deeper paper
            {
                const auto b = r.withTrimmedTop (-6).withTrimmedLeft (-6).withTrimmedRight (-6).withTrimmedBottom (-r.getHeight() * 0.33f);
                g.setColour (Colour (0xff080907));
                g.fillRect (b);
                g.setColour (Colour (0xff514539));
                g.drawRect (b, 2.0f);
                paperFill ({ { 0.0f, 0xffb47e36 }, { 0.3f, 0xfff1ce85 }, { 0.85f, 0xfff4d99b }, { 1.0f, 0xffcba563 } }, Colour (0xff7e542e), 2.0f, 0.0f);
                return { Colour (0xff6d5737), Colour (0xffa24730), Colour (0xff36362b) };
            }
            case KnobStyle::limiter: // a rounded black case with its zero screw under the paper
            {
                const auto b = Rectangle<float> (r.getX() - r.getWidth() * 0.14f, r.getY() - r.getHeight() * 0.35f, r.getWidth() * 1.28f, r.getHeight() * 2.1f);
                g.setColour (Colours::black.withAlpha (0.5f));
                g.fillRoundedRectangle (b.translated (-4, 4), 17.0f);
                g.setGradientFill (grad ({}, b.getTopLeft(), b.getBottomRight(), { { 0.0f, 0xff202320 }, { 0.15f, 0xff090b0a }, { 1.0f, 0xff0b0d0c } }));
                g.fillRoundedRectangle (b, 14.0f);
                g.setColour (Colour (0xff343735));
                g.drawRoundedRectangle (b, 14.0f, 3.0f);
                paperFill ({ { 0.0f, 0xffc48c4a }, { 0.45f, 0xffe8c98a }, { 1.0f, 0xffe9dbb7 } }, Colour (0xff66685b), 3.0f, r.getHeight() * 0.25f);
                const Point<float> screw (r.getCentreX(), b.getBottom() - (b.getBottom() - r.getBottom()) * 0.45f);
                g.setColour (Colour (0xff090b0a));
                g.fillEllipse (Rectangle<float> (24, 24).withCentre (screw));
                g.setGradientFill (grad ({}, screw.translated (-7, 0), screw.translated (7, 0), chromeStops()));
                g.fillEllipse (Rectangle<float> (14, 14).withCentre (screw));
                g.setColour (Colour (0xff151714));
                g.drawLine (screw.x - 6, screw.y + 2, screw.x + 6, screw.y - 2, 3.0f);
                return { Colour (0xff68563f), Colour (0xffb95c45), Colour (0xff3e392e) };
            }
            case KnobStyle::module:   // a black bezel, a warm paper lit from below (round: light)
            {
                const float corner = c.light ? jmin (r.getWidth(), r.getHeight()) * 0.45f : 3.0f;
                // round: the bezel the same width all round, each ring's corner the dial's plus its distance from it, so
                // every curve shares the dial's centres (an even band round the pill)
                const float ex = c.light ? r.getHeight() * 0.08f + 5.0f : r.getWidth() * 0.06f + 5.0f, ey = r.getHeight() * 0.08f + 5.0f;
                const auto bezel = r.expanded (ex, ey);
                const float outer = c.light ? corner + ey : corner + 6.0f, inner = c.light ? corner + ey - 5.0f : corner + 2.0f;
                g.setColour (Colours::black.withAlpha (0.6f));
                g.fillRoundedRectangle (bezel.translated (0, 2), outer);
                g.setColour (Colour (0xff242421));
                g.fillRoundedRectangle (bezel, outer);
                g.setColour (Colour (0xff111111));
                g.fillRoundedRectangle (bezel.reduced (5.0f), inner);
                g.setColour (Colour (0xffdddddd).withAlpha (0.25f));
                g.drawRoundedRectangle (bezel.reduced (5.0f), inner, 1.0f);
                ColourGradient paper (Colour (0xffffeaa0), r.getCentreX(), r.getY() + r.getHeight() * 0.8f, Colour (0xffac8d60), r.getRight(), r.getY(), true);
                paper.addColour (0.55, Colour (0xffefd08b));
                g.setGradientFill (paper);
                g.fillRoundedRectangle (r, corner);
                g.setColour (Colour (0xff9a7841));
                g.drawRoundedRectangle (r, corner, 1.0f);
                return { Colour (0xff3c3020), Colour (0xff991b1b), Colour (0xff30261c) };
            }
            case KnobStyle::bar:    // a black frame round a pale paper, no red
            {
                const auto b = r.expanded (4).withTrimmedBottom (-r.getHeight() * 0.25f);
                g.setColour (Colour (0xff181b1d));
                g.fillRect (b);
                g.setColour (Colour (0xff464951));
                g.drawRect (b, 3.0f);
                paperFill ({ { 0.0f, 0xffcfd0d9 }, { 0.4f, 0xfff4f3f8 }, { 1.0f, 0xffd7d9e3 } }, Colour (0xff707476), 3.0f, 0.0f);
                return { Colour (0xff41464a), Colour (0xff8e9091), Colour (0xff666b6b), false };
            }
            default:
            {
                g.setColour (Colour (0xff111111));
                g.fillRoundedRectangle (r.expanded (6), 6.0f);
                g.setGradientFill (ColourGradient (Colour (0xff6d6d6d), r.getX(), r.getY() - 6, Colour (0xff1d1d1d), r.getX(), r.getBottom() + 6, false));
                g.drawRoundedRectangle (r.expanded (5), 6.0f, 2.0f);
                const auto paper = c.colour.isTransparent() ? Colour (0xfff3e3b5) : c.colour;
                g.setGradientFill (ColourGradient (shade (paper, 0.1f), r.getCentreX(), r.getY(), shade (paper, -0.12f), r.getCentreX(), r.getBottom(), false));
                g.fillRoundedRectangle (r, 3.0f);
                return { Colour (0xff1b1b1b), Colour (0xffc0261d), Colour (0xff141414) };
            }
        }
    }

    //==========================================================================
    // drawing helpers for the LiveRig control designs (CSS-like radial gradients, conic patterns, soft shadows)

    // radial gradient "circle at fx% fy%" of a square box, farthest-corner, with stops (0..1)
    static void radialFill (Graphics& g, Rectangle<float> box, float fx, float fy, std::initializer_list<std::pair<float, Colour>> stops, bool ellipse = true)
    {
        const Point<float> c (box.getX() + box.getWidth() * fx, box.getY() + box.getHeight() * fy);
        float far = 0.0f;
        for (auto corner : { box.getTopLeft(), box.getTopRight(), box.getBottomLeft(), box.getBottomRight() })
            far = jmax (far, c.getDistanceFrom (corner));
        auto first = *stops.begin(), last = *(stops.end() - 1);
        ColourGradient grad (first.second, c, last.second, c.translated (far, 0.0f), true);
        for (auto& st : stops)
            if (st.first > 0.0f && st.first < 1.0f) grad.addColour (st.first, st.second);
        if (first.first > 0.0f) grad.addColour (first.first, first.second);
        if (last.first < 1.0f) grad.addColour (last.first, last.second);
        g.setGradientFill (grad);
        if (ellipse) g.fillEllipse (box); else g.fillRect (box);
    }
    // radial gradient "closest-side" from the centre of a circle
    static void radialCentre (Graphics& g, Rectangle<float> box, Colour inner, Colour outer, float midAt = -1.0f, Colour mid = {})
    {
        ColourGradient grad (inner, box.getCentre(), outer, box.getCentre().translated (box.getWidth() * 0.5f, 0.0f), true);
        if (midAt > 0.0f) grad.addColour (midAt, mid);
        g.setGradientFill (grad);
        g.fillEllipse (box);
    }
    // a repeating conic pattern: count wedges of widthDeg every stepDeg, in the ring r1..r2, turned by `turn` radians
    static void wedges (Graphics& g, Point<float> o, float r1, float r2, float stepDeg, float widthDeg, Colour colour, float turn = 0.0f)
    {
        Path p;
        const auto box = Rectangle<float> (r2 * 2.0f, r2 * 2.0f).withCentre (o);
        for (float a = 0.0f; a < 360.0f - 0.01f; a += stepDeg)
        {
            const float a0 = turn + degreesToRadians (a), a1 = a0 + degreesToRadians (widthDeg);
            p.addPieSegment (box, a0, a1, r1 / r2);
        }
        g.setColour (colour);
        g.fillPath (p);
    }
    // a soft drop shadow under a circle
    static void softShadow (Graphics& g, Point<float> o, float r, float dy, float blur, float alpha)
    {
        for (int i = 0; i < 5; ++i)
        {
            const float t = (float) i / 4.0f;
            g.setColour (Colours::black.withAlpha (alpha * 0.22f));
            g.fillEllipse (Rectangle<float> ((r + blur * (1.0f - t)) * 2.0f, (r + blur * (1.0f - t)) * 2.0f).withCentre (o.translated (0.0f, dy)));
        }
    }
    static Colour mix (Colour a, float amountA, Colour b) { return b.interpolatedWith (a, amountA); }

    // the knobs: the 25 LiveRig designs in ten families. S is the design's box; the skirt fills the control's
    // diameter, the turning cap is 0.33 S in radius; the pointer turns through 270 degrees
    //==========================================================================
    // The app's global control style. Every built-in plugin's knobs, keys, switches and faders draw with
    // these, so the plugins match the main UI whatever their faceplate or old hardware look.
    void paintAppKnob (Graphics& g, const Control& c)
    {
        const Point<float> o (c.x, c.y);
        const float r = 27.0f;   // one size for every knob in every plugin
        const int n = c.param >= 0 ? steps (c.param) : 0;
        const float v = n > 0 ? (float) choice (c.param) / (float) n : value (c.param);
        const float a = degreesToRadians (-135.0f + 270.0f * v);

        g.setColour (Colours::black.withAlpha (0.30f));
        g.fillEllipse (Rectangle<float> (r * 1.86f, r * 1.86f).withCentre (o.translated (0.0f, 2.0f)));

        const auto trackR = r * 0.92f;
        Path track;
        track.addCentredArc (o.x, o.y, trackR, trackR, 0.0f, degreesToRadians (-135.0f), degreesToRadians (270.0f), true);
        g.setColour (ui::surface);
        g.strokePath (track, PathStrokeType (jmax (2.0f, r * 0.10f), PathStrokeType::curved, PathStrokeType::rounded));

        Path lit;
        lit.addCentredArc (o.x, o.y, trackR, trackR, 0.0f, degreesToRadians (-135.0f), a, true);
        g.setColour (ui::accent);
        g.strokePath (lit, PathStrokeType (jmax (2.0f, r * 0.10f), PathStrokeType::curved, PathStrokeType::rounded));

        const auto body = Rectangle<float> (r * 1.34f, r * 1.34f).withCentre (o);
        g.setColour (ui::well.withAlpha (0.5f));
        g.fillEllipse (body.translated (0.0f, 1.5f));
        g.setGradientFill (ColourGradient (ui::surface2, body.getX(), body.getY(), ui::surface.darker (0.5f), body.getX(), body.getBottom(), false));
        g.fillEllipse (body);
        g.setColour (ui::border);
        g.drawEllipse (body, jmax (1.0f, r * 0.045f));

    }

    void paintKeyBody (Graphics& g, Rectangle<float> b, bool on, const String& label)
    {
        g.setGradientFill (ColourGradient (ui::surface2, b.getX(), b.getY(), ui::surface.darker (0.45f), b.getX(), b.getBottom(), false));
        g.fillRoundedRectangle (b, ui::radius);
        g.setColour (on ? ui::accent : ui::border);
        g.drawRoundedRectangle (b.reduced (0.5f), ui::radius, on ? 1.6f : 1.0f);
        g.setColour (on ? Colours::white : ui::dim);
        g.setFont (font (jlimit (8.0f, 12.0f, b.getHeight() * 0.38f), true));
        g.drawFittedText (label, b.toNearestInt().reduced (4, 0), Justification::centred, 1, 0.7f);
    }

    void paintAppKeys (Graphics& g, const Control& c)
    {
        const int n = jmax (1, steps (c.param) + 1);
        const int selected = jlimit (0, n - 1, choice (c.param));
        const float keyH = jmin (c.h, 32.0f);   // one key height everywhere
        auto r = Rectangle<float> (c.x, c.y + (c.h - keyH) * 0.5f, c.w, keyH);
        const bool single = n <= 2;   // a two-state switch is one key that flips its label
        const int count = single ? 1 : n;
        const bool vertical = c.h > c.w * 1.2f;
        for (int i = 0; i < count; ++i)
        {
            auto b = (single || ! vertical) ? r.withWidth (r.getWidth() / (float) count).translated (r.getWidth() * (float) i / (float) count, 0.0f)
                                            : r.withHeight (r.getHeight() / (float) count).translated (0.0f, r.getHeight() * (float) i / (float) count);
            b = b.reduced (1.5f, 1.5f);
            const int index = single ? selected : i;
            const auto label = c.marks.size() > index ? c.marks[index]
                             : (c.marks.isEmpty() ? c.caption : c.marks[0]);
            paintKeyBody (g, b, index == selected, label);
        }
    }

    void paintAppToggle (Graphics& g, const Control& c)
    {
        const int n = steps (c.param), ch = choice (c.param);
        const bool on = n > 0 ? ch > 0 : value (c.param) > 0.5f;
        auto r = Rectangle<float> (34.0f, 18.0f).withCentre ({ c.x + c.w * 0.5f, c.y + c.h * 0.5f });   // one switch size everywhere
        g.setColour (on ? ui::accent : ui::well);
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
        g.setColour (on ? ui::accent.brighter (0.25f) : ui::surface2);
        g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);
        const float k = r.getHeight() * 0.78f;
        const auto knob = Rectangle<float> (k, k).withCentre ({ on ? r.getRight() - k * 0.62f : r.getX() + k * 0.62f, r.getCentreY() });
        g.setColour (Colours::white.withAlpha (0.92f));
        g.fillEllipse (knob);
    }

    void paintAppFader (Graphics& g, const Control& c)
    {
        const float value = c.param >= 0 ? params[c.param]->getValue() : 0.5f;
        const float capW = 16.0f, capH = 22.0f;   // one cap size everywhere
        if (isLever (c))
        {
            const float cy = c.y + c.h * 0.5f;
            const float travel = jmax (1.0f, c.w - capW);
            const auto cap = Rectangle<float> (c.x + value * travel, cy - 11.0f, capW, capH);
            const auto slot = Rectangle<float> (c.x + capW * 0.5f, cy - 2.5f, travel, 5.0f);
            g.setColour (ui::well);
            g.fillRoundedRectangle (slot.expanded (1.0f), 3.0f);
            g.setColour (ui::accent);
            g.fillRoundedRectangle (slot.withRight (cap.getCentreX()), 2.5f);
            g.setColour (ui::surface2);
            g.fillRoundedRectangle (cap, 3.0f);
            g.setColour (ui::border);
            g.drawRoundedRectangle (cap.reduced (0.5f), 3.0f, 1.0f);
            g.setColour (ui::accent);
            g.fillRect (cap.withSizeKeepingCentre (2.0f, cap.getHeight() * 0.55f));
        }
        else
        {
            const float cx = c.x + c.w * 0.5f;
            const float travel = jmax (1.0f, c.h - capH);
            const auto cap = Rectangle<float> (cx - capW * 0.5f, c.y + (1.0f - value) * travel, capW, capH);
            const auto slot = Rectangle<float> (cx - 2.5f, c.y + capH * 0.5f, 5.0f, travel);
            g.setColour (ui::well);
            g.fillRoundedRectangle (slot.expanded (1.0f), 3.0f);
            g.setColour (ui::accent.withAlpha (0.28f));
            g.fillRoundedRectangle (slot.withTop (cap.getCentreY()).expanded (2.0f, 0.0f), 3.0f);
            g.setColour (ui::accent);
            g.fillRoundedRectangle (slot.withTop (cap.getCentreY()), 2.5f);
            g.setColour (Colours::black.withAlpha (0.45f));
            g.fillRoundedRectangle (cap.translated (0.0f, 2.0f), 3.0f);
            g.setGradientFill (ColourGradient (ui::surface2, cap.getX(), cap.getY(), ui::surface.darker (0.4f), cap.getX(), cap.getBottom(), false));
            g.fillRoundedRectangle (cap, 3.0f);
            g.setColour (ui::border);
            g.drawRoundedRectangle (cap.reduced (0.5f), 3.0f, 1.0f);
            g.setColour (ui::accent);
            g.fillRect (cap.withSizeKeepingCentre (cap.getWidth() * 0.55f, 2.0f));
        }
    }

    void paintKnob (Graphics& g, const Control& c)
    {
        if (c.style == KnobStyle::module) { paintModuleKnob (g, c); return; }
        if (paintStyledKnob (g, c)) return;
        const float S = c.w / 0.8f, skR = S * 0.4f, rotR = S * 0.33f, D = rotR * 2.0f;
        const int n = c.param >= 0 ? steps (c.param) : 0;
        const float v = n > 0 ? (float) choice (c.param) / (float) n : value (c.param);
        const float a = degreesToRadians (-135.0f + 270.0f * v);
        const Point<float> o (c.x, c.y);
        auto circle = [&] (float rad) { return Rectangle<float> (rad * 2.0f, rad * 2.0f).withCentre (o); };
        const auto rot = circle (rotR), sk = circle (skR);
        const auto cap = c.colour.isTransparent() ? Colour (0xff9a9a9a) : c.colour;
        Colour pointer (0xfff8fafc);
        float pointerW = jmax (1.4f, S * 0.027f), pIn = D * 0.12f, pOut = D * 0.42f;
        bool dot = false;

        switch (c.style)
        {
            case KnobStyle::bakelite:   // Fairchild 670
                radialCentre (g, sk, Colour (0xff1f130b), Colour (0xff120a05));
                softShadow (g, o, rotR, S * 0.054f, S * 0.06f, 0.5f);
                radialFill (g, rot, 0.35f, 0.30f, { { 0.0f, Colour (0xffb7733f) }, { 0.55f, Colour (0xff7b4020) }, { 1.0f, Colour (0xff3b1a0a) } });
                wedges (g, o, rotR * 0.8f, rotR, 10.0f, 2.0f, Colours::black.withAlpha (0.3f), a);
                pointer = Colour (0xfff5e6c8);
                break;
            case KnobStyle::big:        // the LA-2A: chrome ring
            {
                Path ring;
                const int segs = 96;
                static const uint32 cols[] = { 0xffe5e7eb, 0xff6b7280, 0xfff9fafb, 0xff9ca3af, 0xffd1d5db, 0xff6b7280, 0xffe5e7eb };
                for (int i = 0; i < segs; ++i)
                {
                    const float t = (float) i / segs * 6.0f;
                    const int k = (int) t;
                    g.setColour (Colour (cols[k]).interpolatedWith (Colour (cols[jmin (6, k + 1)]), t - (float) k));
                    Path p;
                    p.addPieSegment (sk, MathConstants<float>::twoPi * (float) i / segs, MathConstants<float>::twoPi * (float) (i + 1) / segs + 0.01f, 0.8f);
                    g.fillPath (p);
                }
                softShadow (g, o, rotR, S * 0.054f, S * 0.06f, 0.5f);
                radialFill (g, rot, 0.35f, 0.30f, { { 0.0f, Colour (0xff52525b) }, { 0.7f, Colour (0xff18181b) }, { 1.0f, Colour (0xff18181b) } });
                break;
            }
            case KnobStyle::skirt:      // the 1176: black knob, silver skirt
                radialCentre (g, sk, Colour (0xffe4e4e7), Colour (0xff71717a), 0.85f, Colour (0xffa1a1aa));
                softShadow (g, o, rotR, S * 0.036f, S * 0.04f, 0.5f);
                radialFill (g, rot, 0.35f, 0.30f, { { 0.0f, Colour (0xff3f3f46) }, { 0.75f, Colour (0xff09090b) }, { 1.0f, Colour (0xff09090b) } });
                break;
            case KnobStyle::silver:     // machined silver
                softShadow (g, o, rotR, S * 0.036f, S * 0.04f, 0.4f);
                radialFill (g, rot, 0.35f, 0.30f, { { 0.0f, Colour (0xfffafafa) }, { 0.6f, Colour (0xffa1a1aa) }, { 1.0f, Colour (0xff52525b) } });
                for (float rr = S * (4.0f / 112.0f); rr < rotR; rr += S * (4.0f / 112.0f))
                {
                    g.setColour (Colours::black.withAlpha (0.14f));
                    g.drawEllipse (circle (rr), jmax (0.6f, S / 112.0f));
                }
                pointer = Colour (0xff18181b);
                break;
            case KnobStyle::chicken:    // the Pultec's pointer knob
                softShadow (g, o, rotR, S * 0.036f, S * 0.04f, 0.5f);
                radialFill (g, rot, 0.35f, 0.30f, { { 0.0f, Colour (0xff44403c) }, { 0.75f, Colour (0xff1c1917) }, { 1.0f, Colour (0xff1c1917) } });
                pointerW = jmax (1.8f, S * 4.0f / 112.0f);
                pOut = D * 0.46f;
                pIn = D * 0.12f;
                dot = true;
                break;
            case KnobStyle::cap:        // SSL console caps
                radialCentre (g, sk, Colour (0xff27272a), Colour (0xff111113));
                softShadow (g, o, rotR, S * 0.027f, S * 0.05f, 0.5f);
                g.setColour (cap);
                g.fillEllipse (rot);
                radialFill (g, rot, 0.30f, 0.25f, { { 0.0f, Colours::white.withAlpha (0.45f) }, { 0.38f, Colours::white.withAlpha (0.0f) }, { 1.0f, Colours::white.withAlpha (0.0f) } });
                g.setGradientFill (ColourGradient (Colours::transparentBlack, o.x, o.y + rotR * 0.3f, Colours::black.withAlpha (0.35f), o.x, o.y + rotR, false));
                g.fillEllipse (rot);
                break;
            case KnobStyle::marconi:    // Neve: knurled ring and a coloured cap
                wedges (g, o, skR * 0.82f, skR, 10.0f, 5.0f, Colour (0xff52525b));
                wedges (g, o, skR * 0.82f, skR, 10.0f, 5.0f, Colour (0xff18181b), degreesToRadians (5.0f));
                softShadow (g, o, rotR, S * 0.027f, S * 0.05f, 0.5f);
                g.setColour (cap);
                g.fillEllipse (rot);
                radialFill (g, rot, 0.35f, 0.30f, { { 0.0f, Colours::white.withAlpha (0.4f) }, { 0.45f, Colours::white.withAlpha (0.0f) }, { 1.0f, Colours::white.withAlpha (0.0f) } });
                g.setColour (Colours::black.withAlpha (0.3f));
                g.drawEllipse (rot.reduced (D * 0.16f), 1.0f);
                g.setColour (Colours::white.withAlpha (0.35f));
                g.drawEllipse (rot.reduced (D * 0.16f + 1.0f).translated (0.0f, 0.5f), 0.8f);
                break;
            case KnobStyle::studio:     // TC System 6000
                radialCentre (g, sk, Colour (0xff0a0a0a), Colour (0xff18181b));
                softShadow (g, o, rotR, S * 0.027f, S * 0.05f, 0.5f);
                g.setColour (cap);
                g.fillEllipse (rot);
                radialFill (g, rot, 0.50f, 0.35f, { { 0.0f, Colours::white.withAlpha (0.35f) }, { 0.55f, Colours::white.withAlpha (0.0f) }, { 1.0f, Colours::white.withAlpha (0.0f) } });
                g.setColour (Colours::black.withAlpha (0.2f));
                g.drawEllipse (rot.reduced (D * 0.08f), jmax (1.0f, S * 2.0f / 112.0f));
                break;
            case KnobStyle::liverig:    // LiveRig's own: a coloured ring and centre on a dark cap
            {
                Path ring;
                ring.addPieSegment (sk, 0.0f, MathConstants<float>::twoPi, 0.8f);
                g.setColour (cap);
                g.fillPath (ring);
                softShadow (g, o, rotR, S * 0.036f, S * 0.04f, 0.5f);
                g.setColour (Colour (0xff27272a));
                g.fillEllipse (rot);
                radialFill (g, rot, 0.35f, 0.30f, { { 0.0f, Colours::white.withAlpha (0.2f) }, { 0.4f, Colours::white.withAlpha (0.0f) }, { 1.0f, Colours::white.withAlpha (0.0f) } });
                const auto centre = rot.reduced (D * 0.30f);
                g.setColour (cap);
                g.fillEllipse (centre);
                g.setGradientFill (ColourGradient (Colours::black.withAlpha (0.4f), o.x, centre.getY(), Colours::transparentBlack, o.x, centre.getY() + centre.getHeight() * 0.35f, false));
                g.fillEllipse (centre);
                break;
            }
            case KnobStyle::black:      // black knurled
            default:
                softShadow (g, o, rotR, S * 0.036f, S * 0.04f, 0.5f);
                radialFill (g, rot, 0.35f, 0.30f, { { 0.0f, Colour (0xff3f3f46) }, { 0.7f, Colour (0xff18181b) }, { 1.0f, Colour (0xff18181b) } });
                wedges (g, o, rotR * 0.8f, rotR, 6.0f, 2.0f, Colours::white.withAlpha (0.14f), a);
                break;
        }
        if (c.light) pointer = Colour (0xff18181b);

        // the pointer (and the chicken head's dot)
        const Point<float> p1 (o.x + pIn * std::sin (a), o.y - pIn * std::cos (a)), p2 (o.x + pOut * std::sin (a), o.y - pOut * std::cos (a));
        g.setColour (Colours::black.withAlpha (0.4f));
        g.drawLine (Line<float> (p1, p2).withShortenedStart (-0.5f), pointerW + 1.0f);
        g.setColour (pointer);
        Path line;
        line.startNewSubPath (p1);
        line.lineTo (p2);
        g.strokePath (line, PathStrokeType (pointerW, PathStrokeType::curved, PathStrokeType::rounded));
        if (dot)
        {
            const float dr = S * 6.0f / 112.0f, at = pOut + S * 3.0f / 112.0f - dr;
            const Point<float> dc (o.x + at * std::sin (a), o.y - at * std::cos (a));
            g.fillEllipse (Rectangle<float> (dr * 2.0f, dr * 2.0f).withCentre (dc));
        }
    }

    void paintToggleLabels (Graphics& g, const Control& c)
    {
        if (chromeToggle (c)) { paintChromeToggleLabels (g, c); return; }
        const int n = c.param >= 0 && c.param < params.size() ? steps (c.param) : 1;
        StringArray labels = c.marks;
        if (labels.isEmpty())
            for (int i = 0; i <= n; ++i) labels.add (textOf (c.param, (float) i / (float) jmax (1, n)));
        g.setColour (spec.ink);
        g.setFont (font (9.5f, true));
        const auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        for (int i = 0; i < labels.size(); ++i)   // index 0 at the bottom
        {
            const float y = labels.size() > 1 ? r.getBottom() - 6 - (r.getHeight() - 12) * (float) i / (float) (labels.size() - 1) : r.getCentreY();
            g.drawText (labels[i].toUpperCase(), Rectangle<float> (batGeo (c).plate.getRight() + 5, y - 7, 90, 14), Justification::centredLeft, false);
        }
        if (c.caption.isNotEmpty())
        {
            g.setFont (font (10.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 50, c.y - 17, c.w + 100, 14), Justification::centred, false);
        }
    }

    // the bat-handle switch: plate, slot, a lever tilting from -22 to +22 degrees and the position dots
    struct BatGeo { Rectangle<float> plate; float k; };
    static BatGeo batGeo (const Control& c)
    {
        const float h = c.h, w = h * 0.7f;
        return { Rectangle<float> (w, h).withCentre ({ c.x + c.w * 0.5f, c.y + h * 0.5f }), h / 80.0f };
    }

    void paintToggle (Graphics& g, const Control& c)
    {
        if (chromeToggle (c)) { paintChromeToggle (g, c); return; }
        const int n = steps (c.param), ch = choice (c.param);
        const auto geo = batGeo (c);
        const auto plate = geo.plate;
        const float k = geo.k;
        g.setColour (Colours::black.withAlpha (0.45f));
        g.fillRoundedRectangle (plate.translated (0.0f, 4.0f * k), 8.0f * k);
        g.setGradientFill (ColourGradient (Colour (0xff3f3f46), plate.getX(), plate.getY(), Colour (0xff18181b), plate.getX(), plate.getBottom(), false));
        g.fillRoundedRectangle (plate, 8.0f * k);
        g.setColour (Colours::white.withAlpha (0.15f));
        g.drawLine (plate.getX() + 6.0f * k, plate.getY() + 0.75f, plate.getRight() - 6.0f * k, plate.getY() + 0.75f, 1.0f);
        const auto o = plate.getCentre();
        const auto slot = Rectangle<float> (14.0f * k, 44.0f * k).withCentre (o.translated (0.0f, -4.0f * k));
        g.setColour (Colour (0xff09090b));
        g.fillRoundedRectangle (slot, 7.0f * k);
        g.setGradientFill (ColourGradient (Colours::black.withAlpha (0.8f), slot.getX(), slot.getY(), Colours::transparentBlack, slot.getX(), slot.getY() + 5.0f * k, false));
        g.fillRoundedRectangle (slot, 7.0f * k);
        // the lever pivots at the plate's centre
        const float angle = degreesToRadians (-22.0f + (n > 0 ? (float) ch * 44.0f / (float) n : 0.0f));
        const float len = 44.0f * k, lw = 6.0f * k;
        Path lever;
        lever.addRoundedRectangle (-lw * 0.5f, -len, lw, len, 3.0f * k);
        const auto t = AffineTransform::rotation (angle).translated (slot.getCentre());
        g.setColour (Colours::black.withAlpha (0.6f));
        g.fillPath (lever, t.translated (0.0f, 2.0f * k));
        // shaded across the lever: light, dark in the middle, light
        const auto e1 = Point<float> (-lw * 0.5f, -len * 0.5f).transformedBy (t), e2 = Point<float> (lw * 0.5f, -len * 0.5f).transformedBy (t);
        ColourGradient leverGrad (Colour (0xfff4f4f5), e1, Colour (0xffe4e4e7), e2, false);
        leverGrad.addColour (0.5, Colour (0xff71717a));
        g.setGradientFill (leverGrad);
        g.fillPath (lever, t);
        const Point<float> tip = Point<float> (0.0f, -len + 1.0f * k).transformedBy (t);
        const auto ball = Rectangle<float> (14.0f * k, 14.0f * k).withCentre (tip);
        softShadow (g, tip, 7.0f * k, 2.0f * k, 2.0f * k, 0.5f);
        radialFill (g, ball, 0.35f, 0.30f, { { 0.0f, Colours::white }, { 1.0f, Colour (0xffa1a1aa) } });
        // the dots: where the lever is
        const int count = n + 1;
        const float dd = jmax (2.5f, 6.0f * k), gap = jmax (3.0f, 6.0f * k), total = (float) count * dd + (float) (count - 1) * gap;
        for (int i = 0; i < count; ++i)
        {
            g.setColour (i == ch ? ui::accent : Colour (0xff52525b));
            g.fillEllipse (o.x - total * 0.5f + (float) i * (dd + gap), plate.getBottom() - 9.0f * k - dd * 0.5f, dd, dd);   // inside the plate
        }
    }

    int buttonAt (const Control& c, Point<float> p) const
    {
        const int n = steps (c.param) + 1;
        const bool vertical = c.h > c.w;
        const float t = vertical ? (p.y - c.y) / c.h : (p.x - c.x) / c.w;
        return jlimit (0, n - 1, (int) (t * (float) n));
    }

    // a push key: dark when off, lit from inside when on (radial white to its colour, with a glow)
    static void paintKey (Graphics& g, Rectangle<float> b, Colour key, bool on, const String& label, float fontSize)
    {
        const float rad = jmin (6.0f, b.getHeight() * 0.18f);
        g.setColour (Colours::black.withAlpha (0.5f));
        g.fillRoundedRectangle (b.expanded (3.0f).translated (0.0f, 3.0f), rad + 2.0f);
        g.setColour (Colour (0xff27272a));
        g.fillRoundedRectangle (b.expanded (3.0f), rad + 2.0f);
        if (on)
        {
            for (int i = 4; i >= 1; --i)
            {
                g.setColour (key.withAlpha (0.07f));
                g.fillRoundedRectangle (b.expanded (3.0f + (float) i * 3.0f), rad + 2.0f + (float) i * 3.0f);
            }
            Graphics::ScopedSaveState s (g);
            Path clip;
            clip.addRoundedRectangle (b, rad);
            g.reduceClipRegion (clip);
            radialFill (g, b, 0.5f, 0.3f, { { 0.0f, Colours::white }, { 0.65f, key }, { 1.0f, key } }, false);
            g.setGradientFill (ColourGradient (Colours::transparentBlack, b.getX(), b.getBottom() - b.getHeight() * 0.35f, Colours::black.withAlpha (0.25f), b.getX(), b.getBottom(), false));
            g.fillRect (b);
        }
        else
        {
            g.setGradientFill (ColourGradient (mix (key, 0.30f, Colour (0xff18181b)), b.getX(), b.getY(), mix (key, 0.18f, Colour (0xff09090b)), b.getX(), b.getBottom(), false));
            g.fillRoundedRectangle (b, rad);
        }
        if (label.isNotEmpty())
        {
            g.setColour (on ? (key.getPerceivedBrightness() > 0.55f ? Colour (0xff18181b) : Colours::white) : Colour (0xffd4d4d8));
            g.setFont (font (fontSize, true));
            g.drawFittedText (label, b.toNearestInt(), Justification::centred, 1, 0.7f);
        }
    }

    // an action button: a flat key that runs its action rather than moving a parameter
    void paintAction (Graphics& g, const Control& c)
    {
        const float keyH = jmin (c.h, 32.0f);
        const auto r = Rectangle<float> (c.x, c.y + (c.h - keyH) * 0.5f, c.w, keyH);
        const auto label = c.caption.isNotEmpty() ? c.caption : (c.marks.isEmpty() ? c.action : c.marks[0]);
        paintKeyBody (g, r, true, label);
    }

    void paintButtons (Graphics& g, const Control& c)
    {        if (c.style == KnobStyle::console) { paintConsoleKeys (g, c); return; }
        if (c.style == KnobStyle::module) { paintModuleKeys (g, c); return; }
        if (c.style == KnobStyle::fet) { paintPushStack (g, c); return; }
        const int n = steps (c.param) + 1, ch = choice (c.param);
        const bool vertical = c.h > c.w;
        const auto lit = c.colour.isTransparent() ? Colour (0xfff5ecd7) : c.colour;
        for (int i = 0; i < n; ++i)
        {
            auto b = vertical ? Rectangle<float> (c.x, c.y + c.h * (float) i / (float) n, c.w, c.h / (float) n)
                              : Rectangle<float> (c.x + c.w * (float) i / (float) n, c.y, c.w / (float) n, c.h);
            b = b.reduced (4.0f);
            const String label = i < c.marks.size() ? c.marks[i] : textOf (c.param, n > 1 ? (float) i / (float) (n - 1) : 0.0f);
            paintKey (g, b, lit, i == ch, label, jlimit (8.5f, 11.0f, b.getHeight() * 0.42f));
        }
        if (c.caption.isNotEmpty())
        {
            g.setColour (spec.ink);
            g.setFont (font (10.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 40, c.y - 16, c.w + 80, 13), Justification::centred, false);
        }
    }

    // the corner of a meter's window (the round module meter, the 670's case)
    static float vuCorner (const Control& c)
    {
        return c.style == KnobStyle::module && c.light ? jmin (c.w, c.h) * 0.45f : c.style == KnobStyle::limiter ? c.h * 0.25f : 3.0f;
    }

    // VU geometry: the needle pivots below the face
    struct VuGeo { Point<float> pivot; float radius, a0, a1; };
    static VuGeo vuGeo (const Control& c)
    {
        const auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        return { { r.getCentreX(), r.getBottom() + r.getHeight() * 0.25f }, r.getHeight() * 1.0f, degreesToRadians (-42.0f), degreesToRadians (42.0f) };
    }

    void paintVuFace (Graphics& g, const Control& c)
    {
        auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        const auto inks = paintVuCase (g, c, r);

        const auto geo = vuGeo (c);
        auto at = [&] (float pos, float rad)
        {
            const float a = geo.a0 + (geo.a1 - geo.a0) * jlimit (0.0f, 1.08f, pos) / 1.0f;
            return Point<float> (geo.pivot.x + rad * std::sin (a), geo.pivot.y - rad * std::cos (a));
        };
        Graphics::ScopedSaveState s (g);
        Path window;
        window.addRoundedRectangle (r, vuCorner (c));
        g.reduceClipRegion (window);
        // a light dial: amber (resources/textures) at 20 % behind the scale, like lit glass
        if (inks.ink.getPerceivedBrightness() < 0.5f)
        {
            static const Image amber = ImageCache::getFromMemory (BinaryData::vu_amber_jpg, BinaryData::vu_amber_jpgSize);
            if (amber.isValid())
            {
                g.setOpacity (0.2f);
                g.drawImageWithin (amber, (int) r.getX(), (int) r.getY(), (int) std::ceil (r.getWidth()) + 1, (int) std::ceil (r.getHeight()) + 1,
                                   RectanglePlacement::fillDestination);
                g.setOpacity (1.0f);
            }
        }
        // the arc, red past 0 VU
        const float arcR = geo.radius * 0.8f;
        Path arc, red;
        const float p0 = vuPos (0.0f);
        for (int i = 0; i <= 40; ++i) { const auto p = at (p0 * (float) i / 40.0f, arcR); if (i == 0) arc.startNewSubPath (p); else arc.lineTo (p); }
        for (int i = 0; i <= 20; ++i) { const auto p = at (p0 + (1.0f - p0) * (float) i / 20.0f, arcR); if (i == 0) red.startNewSubPath (p); else red.lineTo (p); }
        g.setColour (inks.ink);
        g.strokePath (arc, PathStrokeType (1.4f));
        g.setColour (inks.red);
        g.strokePath (red, PathStrokeType (c.style == KnobStyle::bar ? 1.4f : 4.0f));
        g.setFont (font (jlimit (8.0f, 11.0f, r.getHeight() * 0.11f), false));
        const bool small = c.w < 200.0f;
        for (float db : { -20.0f, -10.0f, -7.0f, -5.0f, -3.0f, -2.0f, -1.0f, 0.0f, 1.0f, 2.0f, 3.0f })
        {
            if (small && (db == -7.0f || db == -2.0f || db == 1.0f)) continue;   // fewer numbers on a small meter
            const float pos = vuPos (db);
            g.setColour (db > 0 ? inks.red : inks.ink);
            g.drawLine (Line<float> (at (pos, arcR), at (pos, arcR + 6.0f)), 1.2f);
            const String t = db > 0 ? "+" + String ((int) db) : String ((int) db);
            g.drawText (t, Rectangle<float> (26, 12).withCentre (at (pos, arcR + 14.0f)), Justification::centred, false);
        }
        g.setColour (inks.ink);
        g.setFont (font (jlimit (11.0f, 18.0f, r.getHeight() * 0.18f), true, true));
        if (inks.vuText) g.drawText ("VU", Rectangle<float> (r.getX(), r.getBottom() - r.getHeight() * 0.42f, r.getWidth(), r.getHeight() * 0.22f), Justification::centred, false);
        if (c.caption.isNotEmpty())
        {
            g.setFont (font (8.5f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (r.getX(), r.getBottom() - r.getHeight() * 0.2f, r.getWidth(), 12), Justification::centred, false);
        }
    }

    void paintVuNeedle (Graphics& g, const Control& c, float pos)
    {
        auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        const auto geo = vuGeo (c);
        const float a = geo.a0 + (geo.a1 - geo.a0) * pos;
        Graphics::ScopedSaveState s (g);
        Path window;
        window.addRoundedRectangle (r, vuCorner (c));
        g.reduceClipRegion (window);
        const Point<float> tip (geo.pivot.x + geo.radius * 0.95f * std::sin (a), geo.pivot.y - geo.radius * 0.95f * std::cos (a));
        g.setColour (Colours::black.withAlpha (0.18f));
        g.drawLine (geo.pivot.x + 3, geo.pivot.y, tip.x + 3, tip.y + 2, 1.6f);
        g.setColour (c.style == KnobStyle::module ? Colour (0xff30261c) : c.style == KnobStyle::opto ? Colour (0xff393a30) : c.style == KnobStyle::fet ? Colour (0xff36362b)
                   : c.style == KnobStyle::limiter ? Colour (0xff3e392e) : c.style == KnobStyle::bar ? Colour (0xff666b6b) : Colour (0xff141414));
        g.drawLine (geo.pivot.x, geo.pivot.y, tip.x, tip.y, 1.5f);
        // glass sheen
        g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.25f), r.getX(), r.getY(), Colours::transparentWhite, r.getX(), r.getCentreY(), false));
        g.fillRect (r.withTrimmedBottom (r.getHeight() * 0.5f));
    }

    void paintLed (Graphics& g, const Control& c, float level)
    {
        if (c.style == KnobStyle::console) { paintConsoleLed (g, c, level); return; }
        auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        g.setColour (Colour (0xff0b0b0b));
        g.fillRoundedRectangle (r.expanded (3), 3.0f);
        const bool gr = meterMode (c) == "gr";
        const int segs = 16;
        for (int i = 0; i < segs; ++i)
        {
            auto s = Rectangle<float> (r.getX() + r.getWidth() * (float) i / segs, r.getY(), r.getWidth() / segs, r.getHeight()).reduced (1.2f);
            const float t = (float) i / (float) (segs - 1);
            Colour col = gr ? Colour (0xffffb020) : (t < 0.65f ? Colour (0xff2fd04a) : t < 0.85f ? Colour (0xfff2d22b) : Colour (0xffff3b30));
            const bool on = level > 0.001f && t <= level;
            g.setColour (on ? col : col.withAlpha (0.13f));
            g.fillRoundedRectangle (s, 1.5f);
        }
        g.setColour (spec.ink);
        g.setFont (font (9.0f, true));
        const String what = c.caption.isNotEmpty() ? c.caption : (gr ? "GAIN REDUCTION" : "LEVEL");
        g.drawText (what.toUpperCase(), Rectangle<float> (r.getX(), r.getY() - 15, r.getWidth(), 12), Justification::centredLeft, false);
    }

    void paintLamp (Graphics& g, const Control& c)
    {
        if (c.style == KnobStyle::limiter) { paintAmberLamp (g, c); return; }
        const bool on = c.param < 0 || (c.param < params.size() && choice (c.param) > 0);
        const auto col = c.colour.isTransparent() ? Colour (0xffe02a1a) : c.colour;
        const auto r = Rectangle<float> (c.w, c.w).withCentre ({ c.x, c.y });
        g.setGradientFill (ColourGradient (Colour (0xffd0d0d0), r.getX(), r.getY(), Colour (0xff505050), r.getRight(), r.getBottom(), false));
        g.fillEllipse (r.expanded (3));
        if (on)
        {
            g.setColour (col.withAlpha (0.35f));
            g.fillEllipse (r.expanded (7));
        }
        g.setGradientFill (ColourGradient (on ? col.brighter (0.8f) : col.darker (0.9f), r.getCentreX() - r.getWidth() * 0.2f, r.getY(),
                                           on ? col : col.darker (2.0f), r.getCentreX(), r.getBottom(), true));
        g.fillEllipse (r);
        if (c.caption.isNotEmpty())
        {
            g.setColour (spec.ink);
            g.setFont (font (9.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x - 50, r.getBottom() + 5, 100, 12), Justification::centred, false);
        }
    }

    void paintReels (Graphics& g, const Control& c, float turn)
    {
        const float d = jmin (c.h, c.w * 0.45f);
        for (int k = 0; k < 2; ++k)
        {
            const Point<float> o (c.x + (k == 0 ? d * 0.5f : c.w - d * 0.5f), c.y + c.h * 0.5f);
            const auto disc = Rectangle<float> (d, d).withCentre (o);
            g.setGradientFill (ColourGradient (Colour (0xffd9d9d9), disc.getX(), disc.getY(), Colour (0xff7b7b7b), disc.getRight(), disc.getBottom(), false));
            g.fillEllipse (disc);
            g.setColour (Colour (0xff3a2a1c));   // the tape pack
            g.fillEllipse (Rectangle<float> (d * (k == 0 ? 0.82f : 0.6f), d * (k == 0 ? 0.82f : 0.6f)).withCentre (o));
            g.setColour (Colour (0xffc9c9c9));
            g.fillEllipse (Rectangle<float> (d * 0.34f, d * 0.34f).withCentre (o));
            for (int s = 0; s < 3; ++s)   // the three windows of the hub
            {
                const float a = turn * (k == 0 ? 1.0f : 1.3f) + (float) s * MathConstants<float>::twoPi / 3.0f;
                Path p;
                p.addPieSegment (Rectangle<float> (d * 0.3f, d * 0.3f).withCentre (o), a, a + 0.7f, 0.35f);
                g.setColour (Colour (0xff2a2a2a));
                g.fillPath (p);
            }
            g.setColour (Colour (0xff1a1a1a));
            g.fillEllipse (Rectangle<float> (d * 0.06f, d * 0.06f).withCentre (o));
        }
        // the tape path between them
        g.setColour (Colour (0xff3a2a1c));
        g.drawLine (c.x + d * 0.5f, c.y + c.h * 0.5f + d * 0.41f, c.x + c.w - d * 0.5f, c.y + c.h * 0.5f + d * 0.3f, 2.0f);
    }

    // faders: the slider (vertical: a dark slot lit blue up to the cap, a dark cap with coloured lines) and the lever
    // (horizontal: a coloured cap on a dark slot)
    static bool isLever (const Control& c) { return c.w > c.h; }
    Rectangle<float> faderCap (const Control& c) const
    {
        if (c.style == KnobStyle::console) return consoleFaderCap (c);
        const float v = value (c.param);
        if (isLever (c) && c.style == KnobStyle::module)   // a module's horizontal fader: a short cap across the throw
        {
            const float cw = c.h * 1.3f;
            return { c.x + v * (c.w - cw), c.y, cw, c.h };
        }
        if (isLever (c))
        {
            const float k = c.h / 40.0f, cw = 24.0f * k, chh = 30.0f * k;
            return { c.x + v * (c.w - cw), c.y + (c.h - chh) * 0.5f, cw, chh };
        }
        const float cw = c.w, chh = c.style == KnobStyle::module ? c.w * 1.25f : c.w * 44.0f / 30.0f;   // a module's cap is short
        return { c.x, c.y + (1.0f - v) * (c.h - chh), cw, chh };
    }

    void paintFader (Graphics& g, const Control& c)
    {
        if (c.style == KnobStyle::console) { paintConsoleFader (g, c); return; }
        const auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        const auto cap = faderCap (c);
        const auto colour = c.colour.isTransparent() ? Colour (0xff3f3f46) : c.colour;
        if (c.style == KnobStyle::module && isLever (c))   // the same, lying down
        {
            const float left = r.getX() + cap.getWidth() * 0.5f, travel = r.getWidth() - cap.getWidth();
            g.setColour (spec.ink.withAlpha (0.6f));
            for (int i = 0; i <= 10; ++i)
            {
                const float x = left + travel * (float) i / 10.0f, len = i % 5 == 0 ? 6.0f : 3.0f;
                g.drawLine (x, r.getY() - 3.0f - len, x, r.getY() - 3.0f, 1.0f);
                g.drawLine (x, r.getBottom() + 3.0f, x, r.getBottom() + 3.0f + len, 1.0f);
            }
            const auto slot = Rectangle<float> (left, r.getCentreY() - 2.5f, travel, 5.0f);
            g.setColour (Colour (0xff070707));
            g.fillRoundedRectangle (slot.expanded (2.0f, 0.0f), 2.5f);
            g.setColour (Colours::white.withAlpha (0.12f));
            g.drawLine (slot.getX(), slot.getBottom() + 0.5f, slot.getRight(), slot.getBottom() + 0.5f, 1.0f);
            const auto body = c.colour.isTransparent() ? Colour (0xff2b2b2b) : c.colour;
            g.setColour (Colours::black.withAlpha (0.55f));
            g.fillRoundedRectangle (cap.translated (0.0f, 3.0f), 3.0f);
            g.setGradientFill (ColourGradient (body.brighter (0.45f), cap.getX(), cap.getY(), body.darker (0.55f), cap.getX(), cap.getBottom(), false));
            g.fillRoundedRectangle (cap, 3.0f);
            g.setColour (Colours::black.withAlpha (0.35f));
            for (float t : { 0.22f, 0.36f, 0.64f, 0.78f })
                g.drawLine (cap.getX() + cap.getWidth() * t, cap.getY() + 3.0f, cap.getX() + cap.getWidth() * t, cap.getBottom() - 3.0f, 1.0f);
            g.setColour (body.getPerceivedBrightness() > 0.6f ? Colours::black : Colours::white);
            g.fillRect (cap.getCentreX() - 1.0f, cap.getY() + 2.0f, 2.0f, cap.getHeight() - 4.0f);
        }
        else if (c.style == KnobStyle::module)   // a 500-series fader: a dark groove, a printed scale both sides, a ridged cap
        {
            const float travelTop = r.getY() + cap.getHeight() * 0.5f, travel = r.getHeight() - cap.getHeight();
            g.setColour (spec.ink.withAlpha (0.6f));
            for (int i = 0; i <= 10; ++i)
            {
                const float y = travelTop + travel * (float) i / 10.0f, len = i % 5 == 0 ? 6.0f : 3.0f;
                g.drawLine (r.getX() - 3.0f - len, y, r.getX() - 3.0f, y, 1.0f);
                g.drawLine (r.getRight() + 3.0f, y, r.getRight() + 3.0f + len, y, 1.0f);
            }
            const auto slot = Rectangle<float> (r.getCentreX() - 2.5f, travelTop, 5.0f, travel);
            g.setColour (Colour (0xff070707));
            g.fillRoundedRectangle (slot.expanded (0.0f, 2.0f), 2.5f);
            g.setColour (Colours::white.withAlpha (0.12f));
            g.drawLine (slot.getRight() + 0.5f, slot.getY(), slot.getRight() + 0.5f, slot.getBottom(), 1.0f);
            const auto body = c.colour.isTransparent() ? Colour (0xff2b2b2b) : c.colour;
            g.setColour (Colours::black.withAlpha (0.55f));
            g.fillRoundedRectangle (cap.translated (0.0f, 3.0f), 3.0f);
            g.setGradientFill (ColourGradient (body.brighter (0.45f), cap.getX(), cap.getY(), body.darker (0.55f), cap.getX(), cap.getBottom(), false));
            g.fillRoundedRectangle (cap, 3.0f);
            g.setColour (Colours::black.withAlpha (0.35f));
            for (float t : { 0.22f, 0.36f, 0.64f, 0.78f })
                g.drawLine (cap.getX() + 3.0f, cap.getY() + cap.getHeight() * t, cap.getRight() - 3.0f, cap.getY() + cap.getHeight() * t, 1.0f);
            g.setColour (body.getPerceivedBrightness() > 0.6f ? Colours::black : Colours::white);
            g.fillRect (cap.getX() + 2.0f, cap.getCentreY() - 1.0f, cap.getWidth() - 4.0f, 2.0f);
        }
        else if (isLever (c))
        {
            const float k = c.h / 40.0f;
            const auto slot = Rectangle<float> (r.getX() + 8.0f * k, r.getCentreY() - 3.0f * k, r.getWidth() - 16.0f * k, 6.0f * k);
            g.setColour (Colour (0xff3f3f46));
            g.fillRoundedRectangle (slot.expanded (1.0f), 3.0f * k + 1.0f);
            g.setColour (Colour (0xff09090b));
            g.fillRoundedRectangle (slot, 3.0f * k);
            g.setColour (Colours::black.withAlpha (0.6f));
            g.fillRoundedRectangle (cap.translated (0.0f, 3.0f * k), 4.0f * k);
            g.setColour (colour);
            g.fillRoundedRectangle (cap, 4.0f * k);
            g.setColour (Colours::white.withAlpha (0.15f));
            g.drawLine (cap.getX() + 3.0f * k, cap.getY() + 0.75f, cap.getRight() - 3.0f * k, cap.getY() + 0.75f, 1.0f);
        }
        else
        {
            const float k = c.w / 30.0f;
            const auto slot = Rectangle<float> (r.getCentreX() - 3.0f * k, r.getY() + cap.getHeight() * 0.5f, 6.0f * k, r.getHeight() - cap.getHeight());
            g.setColour (Colour (0xff3f3f46));
            g.fillRoundedRectangle (slot.expanded (1.0f), 3.0f * k + 1.0f);
            g.setColour (Colour (0xff09090b));
            g.fillRoundedRectangle (slot, 3.0f * k);
            // the blue light up to the cap; red, glowing, on the loudest band (where a system rings)
            const bool hot = loudest >= 0 && loudest < (int) controls.size() && &controls[(size_t) loudest] == &c;
            const auto lightColour = hot ? Colour (0xffef4444) : ui::accent;
            const auto fill = slot.withTop (cap.getCentreY());
            if (hot)
            {
                const auto glow = r.withTrimmedTop (cap.getHeight() * 0.25f).withTrimmedBottom (cap.getHeight() * 0.25f);
                for (int ring = 3; ring >= 1; --ring)
                {
                    g.setColour (Colour (0xffef4444).withAlpha (0.10f));
                    g.fillRoundedRectangle (glow.expanded (3.0f * (float) ring * k, 2.0f * (float) ring * k), 6.0f * k);
                }
            }
            g.setColour (lightColour.withAlpha (0.25f));
            g.fillRoundedRectangle (fill.expanded (2.0f, 0.0f), 4.0f * k);
            g.setColour (lightColour);
            g.fillRoundedRectangle (fill, 3.0f * k);
            g.setColour (Colours::black.withAlpha (0.6f));
            g.fillRoundedRectangle (cap.translated (0.0f, 3.0f * k), 4.0f * k);
            g.setColour (Colour (0xff27272a));
            g.fillRoundedRectangle (cap, 4.0f * k);
            if (hot)
            {
                g.setColour (Colour (0xffef4444).withAlpha (0.9f));
                g.drawRoundedRectangle (cap.expanded (1.0f), 4.0f * k + 1.0f, jmax (1.5f, 1.5f * k));
            }
            g.setColour (Colours::white.withAlpha (0.15f));
            g.drawLine (cap.getX() + 3.0f * k, cap.getY() + 0.75f, cap.getRight() - 3.0f * k, cap.getY() + 0.75f, 1.0f);
            // the coloured lines (one, or four alternating)
            const bool two = ! c.colour2.isTransparent();
            const int lines = two ? 4 : 1;
            const float lh = jmax (1.5f, 3.0f * k), gap = jmax (1.5f, 3.0f * k), total = (float) lines * lh + (float) (lines - 1) * gap;
            for (int i = 0; i < lines; ++i)
            {
                g.setColour (two && i % 2 == 1 ? c.colour2 : colour);
                g.fillRoundedRectangle (cap.getX() + 4.0f * k, cap.getCentreY() - total * 0.5f + (float) i * (lh + gap), cap.getWidth() - 8.0f * k, lh, lh * 0.5f);
            }
        }
        if (c.caption.isNotEmpty())
        {
            g.setColour (spec.ink);
            g.setFont (font (8.5f, true));
            if (isLever (c) && c.style == KnobStyle::module) g.drawText (c.caption, Rectangle<float> (r.getX(), r.getY() - 24.0f, r.getWidth(), 11.0f), Justification::centred, false);
            else if (isLever (c)) g.drawText (c.caption, Rectangle<float> (r.getX(), r.getY() - 12.0f, r.getWidth(), 11.0f), Justification::centredLeft, false);
            else g.drawText (c.caption, Rectangle<float> (r.getCentreX() - 40.0f, r.getBottom() + 4.0f, 80.0f, 11.0f), Justification::centred, false);
        }
    }

    void paintCurve (Graphics& g, const Control& c)
    {
        const auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        g.setColour (Colour (0xff0e1013));
        g.fillRoundedRectangle (r.expanded (4.0f), 5.0f);
        // grid: decades of frequency, steps of 6 dB
        auto xOf = [&] (double hz) { return r.getX() + r.getWidth() * (float) (std::log (hz / 20.0) / std::log (1000.0)); };
        auto yOf = [&] (double db) { return r.getCentreY() - (float) db / c.range * r.getHeight() * 0.5f; };
        g.setFont (font (9.0f));
        for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
        {
            g.setColour (Colours::white.withAlpha (0.07f));
            g.drawVerticalLine ((int) xOf (hz), r.getY(), r.getBottom());
            g.setColour (Colours::white.withAlpha (0.35f));
            g.drawText (hz >= 1000.0 ? String (hz / 1000.0) + "k" : String ((int) hz), Rectangle<float> (xOf (hz) - 20.0f, r.getBottom() - 13.0f, 40.0f, 12.0f), Justification::centred, false);
        }
        for (float db = -c.range; db <= c.range + 0.01f; db += 6.0f)
        {
            g.setColour (Colours::white.withAlpha (db == 0.0f ? 0.18f : 0.07f));
            g.drawHorizontalLine ((int) yOf (db), r.getX(), r.getRight());
            if (db != 0.0f && std::abs (db) < c.range)
            {
                g.setColour (Colours::white.withAlpha (0.35f));
                g.drawText ((db > 0 ? "+" : "") + String ((int) db), Rectangle<float> (r.getX() + 3.0f, yOf (db) - 6.0f, 24.0f, 12.0f), Justification::centredLeft, false);
            }
        }
        if (c.light) paintSpectrum (g, r);   // the RTA behind the response
        // the response
        if (spec.response != nullptr)
        {
            const int n = jmax (64, (int) r.getWidth() / 3);
            std::vector<double> hz ((size_t) n), db ((size_t) n);
            for (int i = 0; i < n; ++i) hz[(size_t) i] = 20.0 * std::pow (1000.0, (double) i / (n - 1));
            std::vector<float> values;
            for (auto* p : params) values.push_back (p->getValue());
            spec.response (values, hz, db);
            Path curve, fill;
            for (int i = 0; i < n; ++i)
            {
                const Point<float> p (r.getX() + r.getWidth() * (float) i / (n - 1), jlimit (r.getY(), r.getBottom(), yOf (db[(size_t) i])));
                if (i == 0) curve.startNewSubPath (p); else curve.lineTo (p);
            }
            fill = curve;
            fill.lineTo (r.getRight(), r.getCentreY());
            fill.lineTo (r.getX(), r.getCentreY());
            fill.closeSubPath();
            g.setColour (ui::accent.withAlpha (0.18f));
            g.fillPath (fill);
            g.setColour (ui::accent.brighter (0.25f));
            g.strokePath (curve, PathStrokeType (2.0f));
        }
        // the bands' dots
        for (int i = 0; i < (int) c.dots.size(); ++i)
        {
            const auto p = dotPos (c, i);
            g.setColour (dotColour (i).withAlpha (i == page ? 0.55f : 0.3f));
            g.fillEllipse (Rectangle<float> (i == page ? 32.0f : 24.0f, i == page ? 32.0f : 24.0f).withCentre (p));
            if (i == page)
            {
                g.setColour (Colours::white);
                g.drawEllipse (Rectangle<float> (18.0f, 18.0f).withCentre (p), 2.0f);
            }
            g.setColour (dotColour (i));
            g.fillEllipse (Rectangle<float> (14.0f, 14.0f).withCentre (p));
            if (c.dots.size() == 1) continue;   // one handle needs no page number
            g.setColour (Colours::black);
            g.setFont (font (9.0f, true));
            g.drawText (String (i + 1), Rectangle<float> (14.0f, 14.0f).withCentre (p), Justification::centred, false);
        }
    }

    // a digital unit's readout: LED digits (style black) or a backlit LCD (style silver), showing a param's value
    // a 5 x 7 dot-matrix font, as on the digital reverbs' displays (row bits, MSB the left dot)
    static const uint8* dotGlyph (juce_wchar ch)
    {
        struct Glyph { char c; uint8 rows[7]; };
        static const Glyph glyphs[] = {
        { '#', { 10, 10, 31, 10, 31, 10, 10 } },
        { '%', { 24, 25, 2, 4, 8, 19, 3 } },
        { '\'', { 4, 4, 8, 0, 0, 0, 0 } },
        { '(', { 2, 4, 8, 8, 8, 4, 2 } },
        { ')', { 8, 4, 2, 2, 2, 4, 8 } },
        { '+', { 0, 4, 4, 31, 4, 4, 0 } },
        { ',', { 0, 0, 0, 0, 12, 4, 8 } },
        { '-', { 0, 0, 0, 31, 0, 0, 0 } },
        { '.', { 0, 0, 0, 0, 0, 12, 12 } },
        { '/', { 0, 1, 2, 4, 8, 16, 0 } },
        { '0', { 14, 17, 19, 21, 25, 17, 14 } },
        { '1', { 4, 12, 4, 4, 4, 4, 14 } },
        { '2', { 14, 17, 1, 2, 4, 8, 31 } },
        { '3', { 31, 2, 4, 2, 1, 17, 14 } },
        { '4', { 2, 6, 10, 18, 31, 2, 2 } },
        { '5', { 31, 16, 30, 1, 1, 17, 14 } },
        { '6', { 6, 8, 16, 30, 17, 17, 14 } },
        { '7', { 31, 1, 2, 4, 8, 8, 8 } },
        { '8', { 14, 17, 17, 14, 17, 17, 14 } },
        { '9', { 14, 17, 17, 15, 1, 2, 12 } },
        { ':', { 0, 12, 12, 0, 12, 12, 0 } },
        { 'A', { 14, 17, 17, 31, 17, 17, 17 } },
        { 'B', { 30, 17, 17, 30, 17, 17, 30 } },
        { 'C', { 14, 17, 16, 16, 16, 17, 14 } },
        { 'D', { 28, 18, 17, 17, 17, 18, 28 } },
        { 'E', { 31, 16, 16, 30, 16, 16, 31 } },
        { 'F', { 31, 16, 16, 30, 16, 16, 16 } },
        { 'G', { 14, 17, 16, 23, 17, 17, 15 } },
        { 'H', { 17, 17, 17, 31, 17, 17, 17 } },
        { 'I', { 14, 4, 4, 4, 4, 4, 14 } },
        { 'J', { 7, 2, 2, 2, 2, 18, 12 } },
        { 'K', { 17, 18, 20, 24, 20, 18, 17 } },
        { 'L', { 16, 16, 16, 16, 16, 16, 31 } },
        { 'M', { 17, 27, 21, 21, 17, 17, 17 } },
        { 'N', { 17, 17, 25, 21, 19, 17, 17 } },
        { 'O', { 14, 17, 17, 17, 17, 17, 14 } },
        { 'P', { 30, 17, 17, 30, 16, 16, 16 } },
        { 'Q', { 14, 17, 17, 17, 21, 18, 13 } },
        { 'R', { 30, 17, 17, 30, 20, 18, 17 } },
        { 'S', { 15, 16, 16, 14, 1, 1, 30 } },
        { 'T', { 31, 4, 4, 4, 4, 4, 4 } },
        { 'U', { 17, 17, 17, 17, 17, 17, 14 } },
        { 'V', { 17, 17, 17, 17, 17, 10, 4 } },
        { 'W', { 17, 17, 17, 21, 21, 21, 10 } },
        { 'X', { 17, 17, 10, 4, 10, 17, 17 } },
        { 'Y', { 17, 17, 17, 10, 4, 4, 4 } },
        { 'Z', { 31, 1, 2, 4, 8, 16, 31 } },
        { '_', { 0, 0, 0, 0, 0, 0, 31 } },
        };
        static const uint8 blank[7] {};
        // accents off (the displays print Portuguese names): the letter alone
        const String plain = String::charToString (ch).replaceCharacters (String::fromUTF8 ("ÁÀÂÃÄÉÈÊËÍÌÎÏÓÒÔÕÖÚÙÛÜÇÑ"), "AAAAAEEEEIIIIOOOOOUUUUCN");
        const juce_wchar c = plain.isEmpty() ? ch : plain[0];
        for (auto& g : glyphs) if ((juce_wchar) g.c == c) return g.rows;
        return blank;
    }
    // text in dots across a box, centred: lit dots in the ink (with a glow for LEDs), unlit ones faint like real glass
    static void drawDotText (Graphics& g, const String& text, Rectangle<float> r, Colour ink, bool glow)
    {
        const int n = jmax (1, text.length());
        const float pitch = jmin (r.getHeight() * 0.86f / 7.0f, r.getWidth() / (float) (n * 6 - 1));
        const float w = pitch * (float) (n * 6 - 1), h = pitch * 7.0f;
        const float x0 = r.getCentreX() - w * 0.5f, y0 = r.getCentreY() - h * 0.5f, dot = pitch * 0.78f;
        // the whole grid of the line, unlit
        g.setColour (ink.withAlpha (0.07f));
        for (int i = 0; i < n; ++i)
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 5; ++col)
                    g.fillRoundedRectangle (x0 + (float) (i * 6 + col) * pitch, y0 + (float) row * pitch, dot, dot, dot * 0.3f);
        for (int pass = glow ? 0 : 1; pass < 2; ++pass)
        {
            g.setColour (pass == 0 ? ink.withAlpha (0.28f) : ink);
            const float grow = pass == 0 ? pitch * 0.35f : 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const auto* rows = dotGlyph (text[i]);
                for (int row = 0; row < 7; ++row)
                    for (int col = 0; col < 5; ++col)
                        if (rows[row] & (1 << (4 - col)))
                            g.fillRoundedRectangle (x0 + (float) (i * 6 + col) * pitch - grow, y0 + (float) row * pitch - grow, dot + 2.0f * grow, dot + 2.0f * grow, (dot + 2.0f * grow) * 0.35f);
            }
        }
    }

    void paintDisplay (Graphics& g, const Control& c)
    {
        const auto r = Rectangle<float> (c.x, c.y, c.w, c.h);
        const bool lcd = c.style == KnobStyle::silver;
        g.setColour (Colour (0xff050505));
        g.fillRoundedRectangle (r.expanded (3.0f), 3.0f);
        const auto glass = lcd ? Colour (0xff9db06a) : Colour (0xff120606);
        g.setGradientFill (ColourGradient (glass.brighter (0.15f), r.getX(), r.getY(), glass.darker (0.3f), r.getX(), r.getBottom(), false));
        g.fillRoundedRectangle (r, 2.0f);
        const auto ink = lcd ? Colour (0xff1d2410) : (c.colour.isTransparent() ? Colour (0xffff3b30) : c.colour);
        const String t = textOf (c.param, params[c.param]->getValue()).toUpperCase();
        // a dot-matrix readout (LEDs glow): ~1000 small shapes, so drawn once per text into an image at the screen's
        // pixel density, then copied -- a repaint (a knob turning, a value bubble fading) costs a blit
        {
            const auto box = r.reduced (6.0f, 3.0f);
            const float k = jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
            const auto key = t + "|" + String (box.getWidth(), 1) + "x" + String (box.getHeight(), 1) + "|" + String::toHexString ((int) ink.getARGB())
                           + (lcd ? "|l" : "|d") + "@" + String (k, 2);
            auto it = dotCache.find (key);
            if (it == dotCache.end())
            {
                if (dotCache.size() > 48) dotCache.clear();
                Image img (Image::ARGB, jmax (1, roundToInt (box.getWidth() * k)), jmax (1, roundToInt (box.getHeight() * k)), true);
                {
                    Graphics dg (img);
                    dg.addTransform (AffineTransform::scale (k));
                    drawDotText (dg, t, box.withZeroOrigin(), ink, ! lcd);
                }
                it = dotCache.emplace (key, img).first;
            }
            g.drawImage (it->second, box);
        }
        g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.12f), r.getX(), r.getY(), Colours::transparentWhite, r.getX(), r.getCentreY(), false));
        g.fillRect (r.withTrimmedBottom (r.getHeight() * 0.5f));
        if (c.caption.isNotEmpty())
        {
            g.setColour (spec.ink);
            g.setFont (font (9.0f, true));
            g.drawText (c.caption.toUpperCase(), Rectangle<float> (c.x, c.y - 15.0f, c.w, 12.0f), Justification::centredLeft, false);
        }
    }

    void paintPages (Graphics& g, const Control& c)
    {
        const int n = c.marks.size();
        for (int i = 0; i < n; ++i)
        {
            const float keyH = jmin (c.h, 32.0f);
            auto b = Rectangle<float> (c.x + c.w * (float) i / (float) n, c.y + (c.h - keyH) * 0.5f,
                                       c.w / (float) n, keyH).reduced (2.0f);
            const bool on = i == page;
            g.setColour (on ? ui::accent : ui::surface);
            g.fillRoundedRectangle (b, ui::radius);
            g.setColour (on ? ui::accent.brighter (0.25f) : ui::border);
            g.drawRoundedRectangle (b.reduced (0.5f), ui::radius, 1.0f);
            g.setColour (on ? Colours::white : ui::dim);
            g.setFont (font (jlimit (8.0f, 12.0f, b.getHeight() * 0.42f), true));
            g.drawFittedText (c.marks[i], b.toNearestInt().reduced (2, 0), Justification::centred, 1, 0.7f);
        }
    }

    void paintControl (Graphics& g, const Control& c, int index)
    {
        if (c.hidden) return;
        switch (c.kind)
        {
            case Control::pages:   paintPages (g, c); break;
            case Control::display: if (c.param >= 0 && c.param < params.size()) paintDisplay (g, c); break;
            case Control::knob:    if (c.param >= 0 && c.param < params.size()) paintAppKnob (g, c); break;
            case Control::toggle:  if (c.param >= 0 && c.param < params.size()) paintAppToggle (g, c); break;
            case Control::buttons: if (c.param >= 0 && c.param < params.size()) paintAppKeys (g, c); break;
            case Control::runAction:  paintAction (g, c); break;
            case Control::vu:      paintVuNeedle (g, c, needles[(size_t) index]); break;
            case Control::led:     paintLed (g, c, needles[(size_t) index]); break;
            case Control::lamp:    paintLamp (g, c); break;
            case Control::reels:   paintReels (g, c, needles[(size_t) index]); break;
            case Control::fader:   if (c.param >= 0 && c.param < params.size()) paintAppFader (g, c); break;
            case Control::curve:   paintCurve (g, c); break;
            case Control::rta:     paintRta (g, c); break;
            case Control::grplot:  paintGrPlot (g, c); break;
            default: break;
        }
    }

    void paintBubble (Graphics& g, const Control& c, float alpha)
    {
        if (alpha <= 0.0f) return;
        Graphics::ScopedSaveState fade (g);
        g.beginTransparencyLayer (alpha);
        const String t = textOf (c.param, params[c.param]->getValue());
        g.setFont (font (12.0f, true));
        const float w = GlyphArrangement::getStringWidth (g.getCurrentFont(), t) + 14.0f;
        auto at = c.kind == Control::knob ? Point<float> (c.x, c.y + c.w * 0.5f + 16.0f) : Point<float> (c.x + c.w * 0.5f, c.y + c.h + 14.0f);
        auto r = Rectangle<float> (w, 20.0f).withCentre (at);
        r.setX (jlimit (2.0f, (float) spec.w - w - 2.0f, r.getX()));
        r.setY (jmin (r.getY(), (float) spec.h - 22.0f));
        g.setColour (Colour (0xee101418));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (Colours::white);
        g.drawText (t, r, Justification::centred, false);
        g.endTransparencyLayer();
    }

    // paged controls take their page's param, scale and caption
    void applyPage()
    {
        for (size_t i = 0; i < controls.size(); ++i)
        {
            auto& c = controls[i];
            const auto& src = spec.controls[i];
            if (src.pageParams.empty()) continue;
            c.param = page < (int) src.pageParams.size() ? src.pageParams[(size_t) page] : -1;
            if (page < (int) src.pageMarks.size()) c.marks = src.pageMarks[(size_t) page];
            if (page < src.pageCaptions.size()) c.caption = src.pageCaptions[page];
            if (switchOn (src))
            {
                c.param = page < (int) src.pageAlt.size() ? src.pageAlt[(size_t) page] : -1;
                if (page < (int) src.pageAltMarks.size()) c.marks = src.pageAltMarks[(size_t) page];
                if (page < src.pageAltCaptions.size() && src.pageAltCaptions[page].isNotEmpty()) c.caption = src.pageAltCaptions[page];
            }
            c.hidden = c.param < 0;
        }
        switchesSeen = switchState();
        background = {};   // the printed scales change with the page
        repaint();
    }
    // this page's switch (pageSwitch) is on, for a control
    bool switchOn (const Control& src) const
    {
        if (page >= (int) src.pageSwitch.size()) return false;
        const int id = src.pageSwitch[(size_t) page];
        return id >= 0 && id < params.size() && params[id]->getValue() > 0.5f;
    }
    // the switches that matter on this page, as bits: a change lays the page out again
    int switchState() const
    {
        int bits = 0, k = 0;
        for (const auto& src : spec.controls)
            if (! src.pageSwitch.empty()) bits |= (switchOn (src) ? 1 : 0) << (k++ % 30);
        return bits;
    }
    void setPage (int p)
    {
        if (p == page) return;
        page = p;
        applyPage();
    }

    Spec spec;
    std::function<Spec (int, int)> layout;
    // the RTA, the gain-reduction history, the lingering value bubble
    std::vector<float> spectrum;
    std::vector<std::complex<float>> fftBuffer;
    uint32_t lastScopeAt = 0;
    static constexpr int historySize = 180;   // 6 s at 30 Hz
    std::deque<float> grHistory, inHistory;
    bool wantsSpectrum = false, wantsHistory = false;
    std::map<String, Image> dotCache;   // the dot-matrix readouts, drawn once per text
    std::vector<float> bandLevel;   // per control: a band fader's level in dB (see Control::hz)
    int loudest = -1;               // the band fader that glows red
    int lingering = -1;
    double lingerFrom = 0.0;
    Point<int> laidOut;
    std::vector<Control> controls;
    int page = 0;
    int switchesSeen = 0;
    bool dragQ = false;
    const lr::Meters* meters;
    Array<AudioProcessorParameter*> params;
    std::vector<float> needles;
    Image background;
    int dragging = -1, dragDot = -1;
    float dragStart = 0.0f, accum = 0.0f, lastY = 0.0f, lastX = 0.0f, lastSum = -1.0f;
};
}

AudioProcessorEditor* createEditor (AudioProcessor& p, const Spec& s, const lr::Meters* m) { return new Editor (p, s, m); }

Image render (AudioProcessor& p, const Spec& s, const lr::Meters* m, int width)
{
    // the panel at its own design size, snapshotted at the scale that gives the width asked for: the layout is the
    // panel's real one (not squeezed into a small window) and the printing sharp. A tall module: the whole module
    Editor e (p, s, m);
    e.setSize (s.w, s.h);
    const float k = jlimit (0.5f, 4.0f, (float) width / (float) jmax (1, s.w));
    return e.createComponentSnapshot (e.getLocalBounds(), true, k);
}
}
