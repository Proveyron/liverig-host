// The front panels of LiveRig's 20 analog-style plugins: layout, colours, knob styles and printed scales,
// each modeled on the control set and arrangement of the classic unit it is inspired by, drawn as LiveRig's
// own artwork.
#include "HardwarePanel.h"
#include "Overlay.h"
#include "../plugins/analog/Dynamics.h"
#include "../plugins/analog/Equalizers.h"
#include "../plugins/analog/TapeSpace.h"
#include "../plugins/analog/Reverbs.h"
#include "../plugins/eq7/Eq7Plugin.h"
#include "../plugins/geq31/Geq31Dsp.h"
#include "../plugins/defeedback/DefeedbackDsp.h"
#include "../plugins/denoise/DenoiseDsp.h"
#include "../plugins/magicmaster/MagicMasterDsp.h"
#include "../plugins/magicdrums/MagicDrumsDsp.h"
#include "Touch.h"
#include "../plugins/comp/CompDsp.h"
#include "../plugins/gate/GateDsp.h"

using namespace juce;

namespace hw
{
namespace
{

StringArray marks (std::initializer_list<const char*> m) { StringArray a; for (auto* s : m) a.add (String::fromUTF8 (s)); return a; }

// builds a Spec control by control
struct B
{
    Spec s;
    B (const char* model, const char* subtitle, int w, int h, uint32 face, uint32 ink, Finish f = Finish::painted)
    {
        s.model = model; s.subtitle = subtitle; s.w = w; s.h = h; s.face = Colour (face); s.ink = Colour (ink); s.finish = f;
    }
    Control& add (Control::Kind k) { s.controls.push_back ({}); s.controls.back().kind = k; return s.controls.back(); }

    B& knob (int p, float x, float y, float d, const char* caption, KnobStyle st, StringArray m = {}, uint32 colour = 0)
    {
        auto& c = add (Control::knob);
        c.param = p; c.x = x; c.y = y; c.w = d; c.caption = String::fromUTF8 (caption); c.style = st; c.marks = m; c.colour = Colour (colour);
        return *this;
    }
    B& toggle (int p, float x, float y, float h, const char* caption, StringArray m = {})
    {
        auto& c = add (Control::toggle);
        c.param = p; c.x = x; c.y = y; c.w = 22; c.h = h; c.caption = caption; c.marks = m;
        return *this;
    }
    B& buttons (int p, float x, float y, float w, float h, const char* caption, StringArray m = {}, uint32 lit = 0)
    {
        auto& c = add (Control::buttons);
        c.param = p; c.x = x; c.y = y; c.w = w; c.h = h; c.caption = caption; c.marks = m; c.colour = Colour (lit);
        return *this;
    }
    // a meter: param picks its mode per choice ("gr", "out", "in", "off"); without one, fixed (0 gr, 1 out, 2 in)
    B& vu (float x, float y, float w, float h, int param = -1, StringArray modes = {}, int fixed = 0, const char* caption = "", uint32 paper = 0)
    {
        auto& c = add (Control::vu);
        c.x = x; c.y = y; c.w = w; c.h = h; c.param = param; c.marks = modes; c.meter = fixed; c.caption = caption; c.colour = Colour (paper);
        return *this;
    }
    B& led (float x, float y, float w, float h, int param = -1, StringArray modes = {}, int fixed = 0, const char* caption = "")
    {
        auto& c = add (Control::led);
        c.x = x; c.y = y; c.w = w; c.h = h; c.param = param; c.marks = modes; c.meter = fixed; c.caption = caption;
        return *this;
    }
    B& lamp (float x, float y, float d, int param = -1, uint32 colour = 0, const char* caption = "")
    {
        auto& c = add (Control::lamp);
        c.x = x; c.y = y; c.w = d; c.param = param; c.colour = Colour (colour); c.caption = caption;
        return *this;
    }
    B& text (const char* t, float x, float y, float w, float size, uint32 colour = 0, bool bold = true)
    {
        auto& c = add (Control::text);
        c.caption = String::fromUTF8 (t); c.x = x; c.y = y; c.w = w; c.h = size + 4; c.textSize = size; c.colour = Colour (colour);
        c.style = bold ? KnobStyle::big : KnobStyle::black;
        return *this;
    }
    B& section (float x, float y, float w, float h, const char* caption = "", uint32 colour = 0)
    {
        auto& c = add (Control::section);
        c.x = x; c.y = y; c.w = w; c.h = h; c.caption = caption; c.colour = Colour (colour);
        return *this;
    }
    B& reels (float x, float y, float w, float h)
    {
        auto& c = add (Control::reels);
        c.x = x; c.y = y; c.w = w; c.h = h;
        return *this;
    }
    B& fader (int p, float x, float y, float w, float h, const String& caption, uint32 colour = 0)
    {
        auto& c = add (Control::fader);
        c.param = p; c.x = x; c.y = y; c.w = w; c.h = h; c.caption = caption; c.colour = Colour (colour);
        return *this;
    }
    B& curve (float x, float y, float w, float h, float range, std::vector<std::pair<int, int>> dots)
    {
        auto& c = add (Control::curve);
        c.x = x; c.y = y; c.w = w; c.h = h; c.range = range; c.dots = std::move (dots);
        return *this;
    }
    B& display (int p, float x, float y, float w, float h, const char* caption, uint32 colour)
    {
        auto& c = add (Control::display);
        c.param = p; c.x = x; c.y = y; c.w = w; c.h = h; c.caption = caption; c.colour = Colour (colour);
        return *this;
    }
    B& noEars() { s.ears = false; return *this; }
    // the last control takes a hardware set's look (KnobStyle), or its variant (light)
    B& styled (KnobStyle st) { s.controls.back().style = st; return *this; }
    B& lit() { s.controls.back().light = true; return *this; }
    B& title (float x, float y, float size) { s.title = { x, y }; s.titleSize = size; return *this; }
};

StringArray range (int from, int to, int step) { StringArray a; for (int v = from; v <= to; v += step) a.add ((v > 0 && from < 0 ? "+" : "") + String (v)); return a; }


// the LiveRig control designs: each knob, key and fader takes its family and colour from the design set
void restyle (Spec& s)
{
    struct Map { uint32 from; KnobStyle style; uint32 to; bool light; };
    static const Map caps[] = {
        { 0xff2a2a2a, KnobStyle::cap, 0xff18181b, false }, { 0xff2f5fae, KnobStyle::cap, 0xff1d4ed8, false },
        { 0xff2f8a4a, KnobStyle::cap, 0xff15803d, false }, { 0xffc0352b, KnobStyle::cap, 0xffb91c1c, false },
        { 0xff6b4a2e, KnobStyle::cap, 0xff78350f, false }, { 0xffe5d36a, KnobStyle::cap, 0xfffacc15, true },
        { 0xffd0d0d0, KnobStyle::cap, 0xffd4d4d8, true },  { 0xff3a62b3, KnobStyle::cap, 0xff1d4ed8, false },
        { 0xffb33a2e, KnobStyle::cap, 0xffb91c1c, false }, { 0xffd8d8d8, KnobStyle::cap, 0xff71717a, false },
        { 0xffb52b21, KnobStyle::marconi, 0xffb91c1c, false }, { 0xff3d6fb5, KnobStyle::marconi, 0xff1e40af, false },
        { 0xff8d8d8d, KnobStyle::marconi, 0xff71717a, false }, { 0xffb23a2e, KnobStyle::marconi, 0xffb91c1c, false },
        { 0xff4fb0ff, KnobStyle::studio, 0xff1d4ed8, false },  { 0xffbfc6cf, KnobStyle::studio, 0xffcbd5e1, true },
        { 0xff4f8dff, KnobStyle::liverig, 0xff0284c7, false }, { 0xff9a9a9a, KnobStyle::liverig, 0xff71717a, false },
        { 0xffe8e8e8, KnobStyle::liverig, 0xfff5f5f4, false },
    };
    static const std::pair<uint32, uint32> keys[] = {
        { 0xfff5f0e0, 0xfff5ecd7 }, { 0xffffb020, 0xfff59e0b }, { 0xffff4f3a, 0xffea580c }, { 0xffff5b4f, 0xffb91c1c },
        { 0xffe02a1a, 0xffff2d2d }, { 0xff57ff6a, 0xff4ade80 }, { 0xff52d06a, 0xff15803d }, { 0xff4fb0ff, 0xff38bdf8 },
        { 0xff6fb6ff, 0xffbae6fd }, { 0xffffcf5a, 0xfffde047 }, { 0xffe0a040, 0xffca8a04 }, { 0xff4f8dff, 0xff2563eb },
    };
    static const std::pair<uint32, uint32> faders[] = {
        { 0xff3a3a3a, 0xff3f3f46 }, { 0xffff5b4f, 0xffdc2626 }, { 0xfff0f0f0, 0xfff5f5f4 }, { 0xff57ff6a, 0xff16a34a },
        { 0xffd23b2b, 0xffdc2626 }, { 0xff2f6fd0, 0xff2563eb }, { 0xffe8d24a, 0xfffacc15 }, { 0xff3fa04a, 0xff16a34a },
    };
    for (auto& c : s.controls)
    {
        const auto argb = c.colour.getARGB();
        if (c.kind == Control::knob && c.style == KnobStyle::cap)
            for (auto& m : caps)
                if (m.from == argb) { c.style = m.style; c.colour = Colour (m.to); c.light = m.light; break; }
        if (c.kind == Control::buttons)
        {
            if (c.colour.isTransparent()) c.colour = Colour (0xfff5ecd7);
            for (auto& [from, to] : keys)
                if (from == argb) { c.colour = Colour (to); break; }
        }
        if (c.kind == Control::fader)
        {
            if (argb == 0xff4f8dff || argb == 0xffd0d0d0) { c.colour = Colour (0xff2563eb); c.colour2 = Colour (0xffa1a1aa); }   // GEQ31
            for (auto& [from, to] : faders)
                if (from == argb) { c.colour = Colour (to); break; }
        }
    }
}

//==============================================================================
// responsive layouts. Design units: the window's points divided by a zoom, so print stays readable and the
// controls take the whole window, whatever its shape (a desktop window, a phone either way up)
float zoomFor (int w, int h) { return jlimit (1.0f, 2.4f, (float) jmin (w, h) / 300.0f); }

// n cells in the column count that gives the biggest cells (aspect: how much wider than tall a cell wants to be)
std::vector<Rectangle<float>> grid (Rectangle<float> area, int n, float aspect = 1.0f)
{
    int best = 1;
    float bestSize = -1.0f;
    for (int cols = 1; cols <= n; ++cols)
    {
        const int rows = (n + cols - 1) / cols;
        const float size = jmin (area.getWidth() / (float) cols / aspect, area.getHeight() / (float) rows);
        if (size > bestSize + 0.5f) { bestSize = size; best = cols; }
    }
    const int rows = (n + best - 1) / best;
    const float cw = area.getWidth() / (float) best, ch = area.getHeight() / (float) rows;
    std::vector<Rectangle<float>> cells;
    for (int i = 0; i < n; ++i)
    {
        const int row = i / best, inRow = jmin (best, n - row * best);
        const float x0 = area.getX() + (area.getWidth() - cw * (float) inRow) * 0.5f;   // a short last row is centred
        cells.push_back ({ x0 + (float) (i % best) * cw, area.getY() + (float) row * ch, cw, ch });
    }
    return cells;
}

float knobIn (Rectangle<float> cell, float scale = 1.0f) { return jlimit (34.0f, 130.0f, jmin (cell.getWidth() * 0.56f, cell.getHeight() * 0.5f) * scale); }

// one control per cell, each placed to suit its kind
struct CellItem
{
    enum { knob, vu, buttons, led, toggle } kind = knob;
    int param = -1;
    const char* caption = "";
    StringArray marks;
    uint32 colour = 0;
    KnobStyle style = KnobStyle::cap;
    float size = 1.0f;   // knob: relative size
};

void place (B& b, const CellItem& it, Rectangle<float> cell)
{
    const auto c = cell.getCentre();
    switch (it.kind)
    {
        case CellItem::knob:
            b.knob (it.param, c.x, c.y + cell.getHeight() * 0.06f, knobIn (cell, it.size), it.caption, it.style, it.marks, it.colour);
            break;
        case CellItem::vu:
        {
            const float w = jmin (cell.getWidth() - 20.0f, (cell.getHeight() - 34.0f) * 1.35f, 260.0f);
            b.vu (c.x - w * 0.5f, c.y - w / 1.35f * 0.5f - 6.0f, w, w / 1.35f, -1, {}, 0, it.caption);
            break;
        }
        case CellItem::buttons:
        {
            const float w = jmin (cell.getWidth() - 16.0f, 230.0f), h = jlimit (28.0f, 46.0f, cell.getHeight() * 0.28f);
            b.buttons (it.param, c.x - w * 0.5f, c.y - h * 0.5f + 6.0f, w, h, it.caption, it.marks, it.colour);
            break;
        }
        case CellItem::led:
        {
            const float w = jmin (cell.getWidth() - 24.0f, 260.0f);
            b.led (c.x - w * 0.5f, c.y - 7.0f, w, 14, -1, {}, 0, it.caption);
            break;
        }
        case CellItem::toggle:
        {
            const float h = jlimit (30.0f, 64.0f, cell.getHeight() * 0.42f);
            b.toggle (it.param, c.x - 11.0f, c.y - h * 0.5f + 4.0f, h, it.caption, marks ({ "Off", "On" }));
            break;
        }
    }
}

constexpr uint32 graphite = 0xff23272c, light = 0xffe4e6e8, accent = 0xff4f8dff;
constexpr float headerH = 62.0f, pad = 16.0f, footH = 42.0f;

// LiveRig's own panels (EQ7, GEQ31, Comp, Gate, DeFeedback) wear the black 500-series face of the FET 76 module: dark
// paint with fine horizontal lines, the module's dark frame with an x screw in each corner, light grey printing
void fetFace (B& b)
{
    auto& s = b.s;
    s.face = Colour (0xff252623);
    s.face2 = Colour (0xff2e2f2b);
    s.face3 = Colour();
    s.finish = Finish::lines;
    s.ink = Colour (0xffdddcd3);
    s.moduleFrame = true;
    const float W = (float) s.w, H = (float) s.h;
    s.screws = { { 22.0f, 20.0f }, { W - 22.0f, 20.0f }, { 22.0f, H - 24.0f }, { W - 22.0f, H - 24.0f } };
    b.title (44.0f, 14.0f, 22.0f);   // between the top screws
}

// the room for the controls: under the title, clear of the frame, the bottom screws and the LIVERIG mark
Rectangle<float> body (const B& b) { return Rectangle<float> ((float) b.s.w, (float) b.s.h).withTrimmedTop (headerH).reduced (pad + 6.0f, 0).withTrimmedBottom (footH); }

// EQ7: the response curve across the panel with a dot per band; the band keys and one set of knobs for the band picked
// under it (in one row on a wide panel). Band 1 / 7 can be a high- / low-pass: its knobs then show frequency and slope
Spec makeEq7 (int w, int h)
{
    B b ("LIVERIG EQ15", "15-band equalizer with high- and low-pass filters", w, h, graphite, light, Finish::brushed);
    b.noEars();
    fetFace (b);
    auto area = body (b);
    const bool wide = area.getWidth() > area.getHeight() * 1.8f;
    const float rowH = wide ? jlimit (100.0f, 150.0f, area.getHeight() * 0.3f) : jlimit (100.0f, 160.0f, area.getHeight() * 0.42f);
    auto curveArea = wide ? area.removeFromTop (300.0f).withTrimmedBottom (14.0f)
                          : area.removeFromTop (area.getHeight() * 0.42f).withTrimmedBottom (pad);
    std::vector<std::pair<int, int>> dots;
    for (int band = 0; band < eq15::numBands; ++band) dots.push_back ({ eq15::freqParam (band), eq15::gainParam (band) });
    b.curve (curveArea.getX(), curveArea.getY(), curveArea.getWidth(), curveArea.getHeight(), 18.0f, dots);
    b.s.controls.back().light = true;   // with the RTA behind it
    for (int band = 0; band < eq15::numBands; ++band)
        b.s.controls.back().dotQs.push_back (eq15::qParam (band));

    Rectangle<float> strip, knobsArea;
    if (wide)
    {
        auto row = area;
        auto left = row.removeFromLeft (row.getWidth() * 0.5f).withTrimmedRight (pad);
        const float stripH = jlimit (34.0f, 48.0f, left.getHeight() * 0.4f);
        strip = left.withSizeKeepingCentre (left.getWidth(), stripH).translated (0.0f, -10.0f);
        knobsArea = row;
    }
    else
    {
        const float stripH = jlimit (34.0f, 52.0f, area.getHeight() * 0.16f);
        strip = area.removeFromTop (stripH);
        area.removeFromTop (34);   // the BAND label, and room for the knobs' captions
        knobsArea = area;
    }
    auto& pg = b.add (Control::pages);
    pg.x = strip.getX(); pg.y = strip.getY(); pg.w = strip.getWidth(); pg.h = strip.getHeight();
    StringArray bandPages;
    for (int band = 0; band < eq15::numBands; ++band) bandPages.add (String (band + 1));
    bandPages.add ("HPF");
    bandPages.add ("LPF");
    pg.marks = bandPages;
    b.text ("BAND", strip.getX(), strip.getBottom() + 4, strip.getWidth(), 9);

    const auto bandHz = marks ({ "20|0", "200|0.33", "2k|0.67", "20k|1" }), bandQ = marks ({ ".3|0", "1|0.34", "10|1" }), gain = marks ({ "-18", "0", "+18" });
    const auto slope = marks ({ "12|0", "24|0.33", "36|0.67", "48|1" });
    std::vector<int> f, gn, q, on;
    std::vector<StringArray> fm, gm, qm;
    StringArray qc;
    for (int band = 0; band < eq15::numBands; ++band)
    {
        f.push_back (eq15::freqParam (band)); gn.push_back (eq15::gainParam (band)); q.push_back (eq15::qParam (band)); on.push_back (-1);
        fm.push_back (bandHz); gm.push_back (gain); qm.push_back (bandQ);
        qc.add (band == 0 || band == eq15::numBands - 1 ? "Slope" : "Q");
    }
    f.push_back (eq15::hpFreqParam); f.push_back (eq15::lpFreqParam);
    gn.push_back (-1); gn.push_back (-1);
    q.push_back (eq15::hpSlopeParam); q.push_back (eq15::lpSlopeParam);
    on.push_back (eq15::hpOnParam); on.push_back (eq15::lpOnParam);
    fm.push_back (marks ({ "20|0", "200|0.5", "2k|1" })); fm.push_back (marks ({ "1k|0", "5k|0.54", "20k|1" }));
    gm.push_back ({}); gm.push_back ({});
    qm.push_back ({}); qm.push_back ({});
    qc.add ("dB/oct"); qc.add ("dB/oct");
    // band 1 / 7 as a high- / low-pass: no gain, the cut's slope for the Q
    const int pages = eq15::numBands + 2;
    std::vector<int> sw ((size_t) pages, -1);
    sw[0] = eq15::lowTypeParam;
    sw[(size_t) eq15::numBands - 1] = eq15::highTypeParam;
    std::vector<int> noGain ((size_t) pages, -1), cutSlope ((size_t) pages, -1);
    cutSlope[0] = eq15::lowCutSlopeParam;
    cutSlope[(size_t) eq15::numBands - 1] = eq15::highCutSlopeParam;
    std::vector<StringArray> cutMarks ((size_t) pages, slope);
    StringArray cutCaps;
    for (int i = 0; i < pages; ++i) cutCaps.add ("dB/oct");

    const auto cells = grid (knobsArea, 5);
    auto paged = [&] (Rectangle<float> cell, const char* caption, std::vector<int> ids, std::vector<StringArray> pm, StringArray captions)
    {
        place (b, { CellItem::knob, ids[0], caption, pm[0], 0xffe8e8e8 }, cell);
        auto& k = b.s.controls.back();
        k.pageParams = std::move (ids);
        k.pageMarks = std::move (pm);
        k.pageCaptions = std::move (captions);
    };
    paged (cells[0], "Gain", gn, gm, {});
    b.s.controls.back().pageSwitch = sw;
    b.s.controls.back().pageAlt = noGain;
    paged (cells[1], "Frequency", f, fm, {});
    paged (cells[2], "Q", q, qm, qc);
    b.s.controls.back().pageSwitch = sw;
    b.s.controls.back().pageAlt = cutSlope;
    b.s.controls.back().pageAltMarks = cutMarks;
    b.s.controls.back().pageAltCaptions = cutCaps;
    // the HPF / LPF are always on; the Type key only changes band 1 / 15
    {
        std::vector<int> type ((size_t) pages, -1);
        type[0] = eq15::lowTypeParam;
        type[(size_t) eq15::numBands - 1] = eq15::highTypeParam;
        std::vector<StringArray> typeMarks ((size_t) pages);
        typeMarks[0] = marks ({ "Shelf", "HPF" });
        typeMarks[(size_t) eq15::numBands - 1] = marks ({ "Shelf", "LPF" });
        place (b, { CellItem::buttons, eq15::lowTypeParam, "Type", typeMarks[0], accent }, cells[3]);
        b.s.controls.back().pageParams = type;
        b.s.controls.back().pageMarks = typeMarks;
    }
    place (b, { CellItem::knob, eq15::outputParam, "Output", marks ({ "-24", "0", "+12" }), 0xff9a9a9a, KnobStyle::cap, 0.85f }, cells[4]);
    b.s.response = [] (const std::vector<float>& v, const std::vector<double>& hz, std::vector<double>& db)
    {
        eq15::Processor p;
        p.prepare (48000.0);
        for (int i = 0; i < eq15::numParams && i < (int) v.size(); ++i) p.setParam (i, v[(size_t) i]);
        for (size_t i = 0; i < hz.size(); ++i) db[i] = p.responseDb (hz[i]);
    };
    return b.s;
}

// Magic Master: 60 narrow faders for aligning a stereo system, plus Listen/Lock
static void showMagicMasterCurve (juce::AudioProcessor&);
Spec makeMagicMaster (int w, int h)
{
    using P = MagicMaster;
    B b ("MAGIC MASTER", "Stereo system alignment  -  60-band automatic GEQ", w, h, graphite, light, Finish::brushed);
    b.noEars();
    fetFace (b);
    const int top = 120;
    const float left = 48.0f, fw = 16.0f, gap = 5.0f;
    b.section (32, top - 12, (float) w - 64, 330, "", 0x22000000);
    for (int i = 0; i < P::numBands; ++i)
    {
        b.fader (i, left + (float) i * (fw + gap), (float) top, fw, 280.0f, "", 0xff2fa9e0);
        b.s.controls.back().hz = P::freq (i);   // the GEQ31 RTA glows the loudest band's fader
    }
    b.buttons (P::listenParam, 48, 58, 150, 36, "", marks ({ "Listen", "Stop" }), 0xff2fa9e0);
    b.buttons (P::lockParam, 214, 58, 150, 36, "", marks ({ "Free", "Lock" }), 0xfff0a030);
    auto& curveButton = b.add (Control::runAction);
    curveButton.x = 380; curveButton.y = 58; curveButton.w = 150; curveButton.h = 36;
    curveButton.caption = "Curve";
    curveButton.action = "curve";
    curveButton.colour = Colour (0xff2fa9e0);
    b.buttons (P::fletcherParam, 546, 58, 150, 36, "", marks ({ "Fletcher Off", "Fletcher-Munson" }), 0xfff0a030);
    b.s.onAction = [] (juce::AudioProcessor& processor, const juce::String& id)
    {
        if (id == "curve") showMagicMasterCurve (processor);
    };
    const float span = (P::numBands - 1) * (fw + gap);
    auto labelX = [&] (double f) { return left + (float) (std::log (f / 20.0) / std::log (1000.0)) * span; };
    b.text ("20 Hz", left - 8, top + 300, 58, 12, 0xffb8bcc4);
    b.text ("100 Hz", labelX (100.0) - 24, top + 300, 66, 12, 0xffb8bcc4);
    b.text ("1 kHz", labelX (1000.0) - 20, top + 300, 58, 12, 0xffb8bcc4);
    b.text ("10 kHz", labelX (10000.0) - 24, top + 300, 66, 12, 0xffb8bcc4);
    b.text ("20 kHz", (float) w - 100, top + 300, 68, 12, 0xffb8bcc4);
    b.text ("LISTEN cuts the loudest band by 0.5 dB until LOCK  -  CURVE draws the reference-mic compensation", 730, 70, 600, 12, 0xff9ca9c1);
    return b.s;
}

//==============================================================================
// The custom curve drawer: a 14-band PEQ the user draws to compensate the reference microphone's response.
static juce::File magicCurveFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
             .getChildFile ("LiveRig Host").getChildFile ("Curves").getChildFile ("MagicMaster");
}

static void curveSet (juce::AudioProcessorParameter* p, float value)
{
    if (p == nullptr) return;
    p->beginChangeGesture();
    p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, value));
    p->endChangeGesture();
}

static void curveDefaults (const juce::Array<juce::AudioProcessorParameter*>& params)
{
    for (int b = 0; b < MagicMaster::curveBands; ++b)
    {
        if (auto* g = params[MagicMaster::curveGainParam (b)]) curveSet (g, g->getDefaultValue());
        if (auto* q = params[MagicMaster::curveQParam (b)]) curveSet (q, q->getDefaultValue());
    }
}

Spec makeMagicMasterCurve (int w, int h)
{
    using P = MagicMaster;
    const uint32 accent = 0xff2fa9e0;
    B b ("MAGIC MASTER  CURVE", "Reference microphone compensation  -  14-band PEQ", w, h, graphite, light, Finish::brushed);
    b.noEars();
    fetFace (b);
    auto area = body (b);
    auto curveArea = area.removeFromTop (jlimit (230.0f, 360.0f, area.getHeight() * 0.58f)).reduced (10.0f, 4.0f);
    b.section (curveArea.getX() - 8.0f, curveArea.getY() - 6.0f, curveArea.getWidth() + 16.0f, curveArea.getHeight() + 12.0f, "", 0x22000000);
    std::vector<std::pair<int, int>> dots;
    std::vector<float> xs;
    for (int band = 0; band < P::curveBands; ++band)
    {
        dots.push_back ({ -1, P::curveGainParam (band) });
        xs.push_back ((float) (std::log (P::curveFreq (band) / 20.0) / std::log (1000.0)));
    }
    b.curve (curveArea.getX(), curveArea.getY(), curveArea.getWidth(), curveArea.getHeight(), (float) P::maxCurveGain, dots);
    auto& curve = b.s.controls.back();
    curve.light = true;
    curve.fixedDotX = xs;
    b.s.response = [] (const std::vector<float>& v, const std::vector<double>& hz, std::vector<double>& db)
    {
        db.assign (hz.size(), 0.0);
        for (int band = 0; band < P::curveBands; ++band)
        {
            if ((size_t) P::curveGainParam (band) >= v.size()) break;
            const double gain = lr::linFrom (v[(size_t) P::curveGainParam (band)], -P::maxCurveGain, P::maxCurveGain);
            if (std::abs (gain) < 0.001) continue;
            const double q = lr::logFrom (v[(size_t) P::curveQParam (band)], 0.3, 10.0);
            const auto coeff = lr::design (lr::Shape::peak, 48000.0, P::curveFreq (band), gain, q);
            for (size_t i = 0; i < hz.size(); ++i)
                db[i] += lr::magnitudeDb (coeff, hz[i], 48000.0);
        }
    };

    auto& pg = b.add (Control::pages);
    StringArray bandPages;
    for (int band = 0; band < P::curveBands; ++band) bandPages.add (String (band + 1));
    auto pageRow = area.removeFromTop (34.0f).reduced (10.0f, 2.0f);
    pg.x = pageRow.getX(); pg.y = pageRow.getY(); pg.w = pageRow.getWidth(); pg.h = pageRow.getHeight();
    pg.marks = bandPages;
    area.removeFromTop (10.0f);

    std::vector<int> gains, qs;
    for (int band = 0; band < P::curveBands; ++band)
    {
        gains.push_back (P::curveGainParam (band));
        qs.push_back (P::curveQParam (band));
    }
    auto left = area.removeFromLeft (jmin (440.0f, area.getWidth() * 0.46f));
    const auto gainMarks = marks ({ "-18", "0", "+18" }), qMarks = marks ({ ".3", "1", "10" });
    b.text ("GAIN", left.getX() + 4.0f, left.getY() + 20.0f, 120.0f, 11, 0xffd0d0d0);
    b.knob (gains[0], left.getX() + 44.0f, left.getY() + 86.0f, 84.0f, "", KnobStyle::cap, gainMarks, accent);
    b.s.controls.back().pageParams = gains;
    b.text ("Q", left.getX() + 190.0f, left.getY() + 20.0f, 40.0f, 11, 0xffd0d0d0);
    b.knob (qs[0], left.getX() + 210.0f, left.getY() + 86.0f, 84.0f, "", KnobStyle::cap, qMarks);
    b.s.controls.back().pageParams = qs;

    auto actions = area.reduced (10.0f, 4.0f);
    auto addAction = [&] (const char* label, const char* id, juce::Rectangle<float> r, uint32 colour)
    {
        auto& a = b.add (Control::runAction);
        a.x = r.getX(); a.y = r.getY(); a.w = r.getWidth(); a.h = r.getHeight();
        a.caption = label; a.action = id; a.colour = Colour (colour);
    };
    auto row = actions.removeFromTop (40.0f);
    b.buttons (P::curveOnParam, row.getX(), row.getY(), 150.0f, 38.0f, "", marks ({ "Comp Off", "Comp On" }), accent);
    row.removeFromLeft (166.0f);
    addAction ("Save", "curve-save", row.removeFromLeft (132.0f), 0xff3f6f8f);
    row.removeFromLeft (8.0f);
    addAction ("Recall", "curve-recall", row.removeFromLeft (132.0f), 0xff3f6f8f);
    row.removeFromLeft (8.0f);
    addAction ("Flat", "curve-flat", row.removeFromLeft (132.0f), 0xff5a5f68);
    b.text ("Drag a point up/down to draw the curve; the Gain and Q knobs edit the selected band. Save/Recall keeps named curves.",
            actions.getX(), actions.getY() + 48.0f, actions.getWidth(), 11, 0xff9ca9c1, false);
    return b.s;
}

static void showMagicMasterCurve (juce::AudioProcessor& processor)
{
    auto spec = makeMagicMasterCurve (1160, 680);
    spec.onAction = [] (juce::AudioProcessor& proc, const juce::String& id)
    {
        const auto params = proc.getParameters();
        if (id == "curve-flat")
        {
            curveDefaults (params);
            return;
        }
        if (id == "curve-save")
        {
            Overlay::prompt ("Guardar curva", "Curva", "Guardar", [params] (juce::String name)
            {
                auto folder = magicCurveFolder();
                folder.createDirectory();
                const auto file = folder.getChildFile (juce::File::createLegalFileName (name) + ".lrcurve");
                juce::String text;
                for (int b = 0; b < MagicMaster::curveBands; ++b)
                    text << juce::String (params[MagicMaster::curveGainParam (b)]->getValue(), 6) << " "
                         << juce::String (params[MagicMaster::curveQParam (b)]->getValue(), 6) << "\n";
                file.replaceWithText (text);
            });
            return;
        }
        if (id == "curve-recall")
        {
            auto files = magicCurveFolder().findChildFiles (juce::File::findFiles, false, "*.lrcurve");
            files.sort();
            if (files.isEmpty())
            {
                Overlay::message ("Curvas", "Ainda nao ha curvas guardadas para o Magic Master.");
                return;
            }
            juce::StringArray names;
            for (const auto& f : files) names.add (f.getFileNameWithoutExtension());
            Overlay::choose ("Carregar curva", names, {}, [params, files] (juce::String chosen)
            {
                for (const auto& f : files)
                {
                    if (f.getFileNameWithoutExtension() != chosen) continue;
                    const auto lines = juce::StringArray::fromLines (f.loadFileAsString());
                    for (int b = 0; b < MagicMaster::curveBands && b < lines.size(); ++b)
                    {
                        const auto parts = juce::StringArray::fromTokens (lines[b], " ,", "");
                        if (parts.size() < 2) continue;
                        curveSet (params[MagicMaster::curveGainParam (b)], parts[0].getFloatValue());
                        curveSet (params[MagicMaster::curveQParam (b)], parts[1].getFloatValue());
                    }
                    break;
                }
            });
            return;
        }
    };
    auto* editor = hw::createEditor (processor, spec, nullptr);
    Overlay::panel ("Magic Master  -  Curve", std::unique_ptr<juce::Component> (editor), 1160 + 32, 680 + 62);
}

// GEQ31: 31 faders, +-12 dB, in one row or wrapped onto two or three on a narrow screen; width and output aside
Spec makeGeq31 (int w, int h)
{
    B b ("LIVERIG GEQ31", "31-band graphic equalizer", w, h, graphite, light, Finish::brushed);
    b.noEars();
    fetFace (b);
    auto area = body (b);
    const bool side = area.getWidth() > area.getHeight() * 1.5f;
    auto knobs = side ? area.removeFromRight (jlimit (90.0f, 150.0f, area.getWidth() * 0.12f)) : area.removeFromBottom (jlimit (100.0f, 170.0f, area.getHeight() * 0.2f));
    // the RTA is drawn behind the faders themselves (each band's level at its fader), the loudest band's fader red
    const int n = Geq31::numBands;
    // the bands per row: one row of 31, two of 15 + 16, or three of 10 + 10 + 11 (the longer row last)
    auto split = [n] (int rows)
    {
        std::vector<int> counts ((size_t) rows, n / rows);
        for (int extra = n % rows, r = rows - 1; extra > 0; --extra, --r) ++counts[(size_t) r];
        return counts;
    };
    // one to three rows: whichever gives faders that are both wide enough and long enough
    int rows = 1;
    float bestFit = 0.0f;
    for (int r = 1; r <= 3; ++r)
    {
        const int longest = split (r).back();
        const float spacing = (area.getWidth() - 30.0f) / (float) longest, throwH = area.getHeight() / (float) r - 42.0f;
        if (const float fit = jmin (spacing * 5.0f, throwH); fit > bestFit) { bestFit = fit; rows = r; }
    }
    const auto counts = split (rows);
    const float rowH = area.getHeight() / (float) rows;
    // every row has the longest row's spacing (same fader size everywhere), centred, with its dB scale just left of it
    const float spacing = (area.getWidth() - 30.0f) / (float) counts.back();
    const float fw = jmin (spacing * 0.66f, 28.0f);
    int first = 0;
    for (int r = 0; r < rows; ++r)
    {
        auto row = Rectangle<float> (area.getX(), area.getY() + (float) r * rowH, area.getWidth(), rowH).reduced (0, 6);
        const float top = row.getY() + 8.0f, fh = row.getHeight() - 30.0f;
        const int count = counts[(size_t) r];
        const float groupW = spacing * (float) count;
        const float left = row.getX() + 30.0f + (row.getWidth() - 30.0f - groupW) * 0.5f;
        const float scaleX = left - 30.0f + (spacing - fw) * 0.5f;
        b.text ("+30", scaleX, top - 2, 26, 9).text ("0", scaleX, top + fh * 0.5f - 6, 26, 9).text ("-30", scaleX, top + fh - 10, 26, 9);
        row.setX (left);
        const int rowFirst = first;
        first += count;
        for (int k = 0; k < count; ++k)
        {
            const int band = rowFirst + k;
            if (band >= n) break;
            const double fq = Geq31::freq (band);
            const String label = fq >= 1000.0 ? String (fq / 1000.0, fq >= 10000.0 || std::fmod (fq, 1000.0) == 0.0 ? 0 : 1) + "k" : String ((int) std::round (fq));
            b.fader (band, row.getX() + (float) k * spacing + (spacing - fw) * 0.5f, top, fw, fh, label, band % 2 == 0 ? accent : 0xffd0d0d0);
            b.s.controls.back().hz = fq;
        }
    }
    const auto cells = side ? std::vector<Rectangle<float>> { knobs.withHeight (knobs.getHeight() * 0.5f), knobs.withTrimmedTop (knobs.getHeight() * 0.5f) }
                            : std::vector<Rectangle<float>> { knobs.withWidth (knobs.getWidth() * 0.5f), knobs.withTrimmedLeft (knobs.getWidth() * 0.5f) };
    place (b, { CellItem::knob, Geq31::widthParam, "Width Q", marks ({ "1.5|0", "4.3|0.59", "9|1" }), 0xffd0d0d0 }, cells[0]);
    place (b, { CellItem::knob, Geq31::outputParam, "Output", marks ({ "-24", "0", "+12" }), 0xffd0d0d0 }, cells[1]);
    return b.s;
}

// Magic Drums: live RTA with the Q3 band-pass on top, gate controls and GR plot below
Spec makeMagicDrums (int w, int h)
{
    using P = MagicDrums;
    const uint32 accent = 0xff2fa9e0, ink = 0xffd0d0d0;
    B b ("MAGIC DRUMS", "Drum gate  -  24 dB/oct band-pass internal sidechain", w, h, graphite, light, Finish::brushed);
    b.noEars();
    fetFace (b);
    auto area = body (b);
    auto top = area.removeFromTop (300.0f).reduced (10.0f, 6.0f);
    auto& rta = b.add (Control::curve);
    rta.x = top.getX(); rta.y = top.getY(); rta.w = top.getWidth(); rta.h = top.getHeight();
    rta.caption = "RTA  -  drag the band-pass to set the centre frequency";
    rta.range = 24.0f;
    rta.light = true;
    rta.dots = { { P::freq, P::threshold } };
    b.s.response = [] (const std::vector<float>& v, const std::vector<double>& hz, std::vector<double>& db)
    {
        const double fc = P::value (P::freq, v[(size_t) P::freq]);
        for (size_t i = 0; i < hz.size(); ++i)
        {
            const double r = hz[i] / fc;
            const double x = P::q * (r - 1.0 / std::max (r, 1e-6));
            const double mag = std::pow (1.0 / std::sqrt (1.0 + x * x), (double) P::bpStages);
            db[i] = std::max (-24.0, 20.0 * std::log10 (std::max (mag, 1e-6)));
        }
    };

    auto lower = area;
    auto plot = lower.removeFromRight (330.0f).withTrimmedLeft (12.0f).reduced (0.0f, 4.0f);
    auto& gr = b.add (Control::grplot);
    gr.x = plot.getX(); gr.y = plot.getY(); gr.w = plot.getWidth(); gr.h = plot.getHeight();
    gr.caption = "Attenuation";
    gr.plotThreshold = P::threshold;
    gr.plotExtra = P::range;
    gr.plotRange = true;
    gr.plotFloor = -80.0f;

    auto buttons = lower.removeFromTop (42.0f);
    b.buttons (P::listen, buttons.removeFromLeft (150.0f).getX(), buttons.getY(), 150.0f, 34.0f,
               "", marks ({ "Listen", "Stop" }), accent);
    buttons.removeFromLeft (10.0f);
    b.buttons (P::disableSc, buttons.removeFromLeft (150.0f).getX(), buttons.getY(), 150.0f, 34.0f,
               "", marks ({ "SC On", "SC Off" }), 0xfff0a030);
    lower.removeFromTop (8.0f);

    const std::vector<CellItem> items {
        { CellItem::knob, P::threshold, "Threshold", marks ({ "-80", "-60", "-40", "-20", "0" }), accent, KnobStyle::cap, 1.08f },
        { CellItem::knob, P::range, "Range", marks ({ "0", "40", "80" }), ink },
        { CellItem::knob, P::attack, "Attack (ms)", marks ({ ".05|0", ".5|0.33", "5|0.67", "50|1" }), ink },
        { CellItem::knob, P::hold, "Hold (ms)", marks ({ "0", "250", "500" }), ink },
        { CellItem::knob, P::release, "Release (ms)", marks ({ "5|0", "50|0.38", "500|0.77", "2k|1" }), ink },
        { CellItem::knob, P::hysteresis, "Hysteresis", marks ({ "0", "6", "12" }), ink },
    };
    const auto cells = grid (lower, (int) items.size());
    for (size_t i = 0; i < items.size(); ++i) place (b, items[i], cells[i]);
    return b.s;
}

// Comp and Gate: their controls in a grid that fills the panel
Spec makeGrid (const char* model, const char* subtitle, int w, int h, const std::vector<CellItem>& items)
{
    B b (model, subtitle, w, h, graphite, light, Finish::brushed);
    b.noEars();
    fetFace (b);
    auto area = body (b);
    const bool wide = area.getWidth() > area.getHeight() * 2.2f;
    const auto plot = wide ? area.removeFromRight (area.getWidth() * 0.26f).withTrimmedLeft (14.0f).reduced (0.0f, 8.0f)
                           : area.removeFromTop (jlimit (70.0f, 200.0f, area.getHeight() * 0.22f)).withTrimmedBottom (14.0f).reduced (4.0f, 0.0f);
    auto& gr = b.add (Control::grplot);
    gr.x = plot.getX(); gr.y = plot.getY(); gr.w = plot.getWidth(); gr.h = plot.getHeight();
    const bool gate = String (model) == "LIVERIG GATE";
    gr.caption = gate ? "Attenuation" : "Gain Reduction";
    // the threshold on the plot, and the knee (Comp) or the range (Gate)
    gr.plotThreshold = gate ? (int) Gate::threshold : (int) Comp::threshold;
    gr.plotExtra = gate ? (int) Gate::range : (int) Comp::knee;
    gr.plotRange = gate;
    gr.plotFloor = gate ? -80.0f : -60.0f;
    const auto cells = grid (area, (int) items.size());
    for (size_t i = 0; i < items.size(); ++i) place (b, items[i], cells[i]);
    return b.s;
}

Spec makeComp (int w, int h)
{
    using P = Comp;
    const uint32 g = 0xffd0d0d0;
    return makeGrid ("LIVERIG COMP", "Compressor with sidechain", w, h, {
        { CellItem::knob, P::threshold, "Threshold", marks ({ "-60", "-40", "-20", "0" }), accent, KnobStyle::cap, 1.08f },
        { CellItem::knob, P::ratio, "Ratio", marks ({ "1|0", "2|0.23", "4|0.46", "10|0.77", "20|1" }), g },
        { CellItem::knob, P::attack, "Attack (ms)", marks ({ ".1|0", "1|0.33", "10|0.67", "100|1" }), g },
        { CellItem::knob, P::release, "Release (ms)", marks ({ "10|0", "100|0.43", "1k|0.87", "2k|1" }), g },
        { CellItem::knob, P::knee, "Knee", marks ({ "0", "12", "24" }), g },
        { CellItem::knob, P::makeup, "Makeup", marks ({ "0", "12", "24" }), g },
        { CellItem::knob, P::mix, "Mix", marks ({ "0", "50", "100" }), g },
        { CellItem::knob, P::keyHp, "Key HPF", marks ({ "Off|0", "100|0.5", "500|1" }), 0, KnobStyle::black, 0.85f },
        { CellItem::vu, -1, "Gain Reduction" },
        { CellItem::buttons, P::sidechain, "Sidechain", marks ({ "Interno", "Externo" }), accent },
    });
}

Spec makeGate (int w, int h)
{
    using P = Gate;
    const uint32 g = 0xffd0d0d0;
    return makeGrid ("LIVERIG GATE", "Gate with sidechain", w, h, {
        { CellItem::knob, P::threshold, "Threshold", marks ({ "-80", "-60", "-40", "-20", "0" }), accent, KnobStyle::cap, 1.08f },
        { CellItem::knob, P::range, "Range", marks ({ "0", "40", "80" }), g },
        { CellItem::knob, P::attack, "Attack (ms)", marks ({ ".05|0", ".5|0.33", "5|0.67", "50|1" }), g },
        { CellItem::knob, P::hold, "Hold (ms)", marks ({ "0", "250", "500" }), g },
        { CellItem::knob, P::release, "Release (ms)", marks ({ "5|0", "50|0.38", "500|0.77", "2k|1" }), g },
        { CellItem::knob, P::hysteresis, "Hysteresis", marks ({ "0", "6", "12" }), g },
        { CellItem::knob, P::keyHp, "Key HPF", marks ({ "Off|0", "200|0.5", "2k|1" }), 0, KnobStyle::black, 0.85f },
        { CellItem::knob, P::keyLp, "Key LPF", marks ({ "200|0", "2k|0.5", "Off|1" }), 0, KnobStyle::black, 0.85f },
        { CellItem::buttons, P::source, "Key Source", marks ({ "Interno", "Externo" }), accent },
        { CellItem::led, -1, "Attenuation" },
    });
}

// DeFeedback: the RTA with the notches marked on it and their depth over time, then the controls
Spec makeDefeedback (int w, int h)
{
    using P = Defeedback;
    const uint32 g = 0xffd0d0d0;
    B b ("LIVERIG DEFEEDBACK", "Adaptive feedback suppressor", w, h, graphite, light, Finish::brushed);
    b.noEars();
    fetFace (b);
    auto area = body (b);
    auto top = area.removeFromTop (314.0f).withTrimmedBottom (14.0f);
    {
        auto box = Rectangle<float> (top.getX(), top.getY(), 1100.0f, 300.0f);
        auto& rta = b.add (Control::rta);
        rta.x = box.getX(); rta.y = box.getY(); rta.w = box.getWidth(); rta.h = box.getHeight();
    }
    auto lower = area;
    {
        auto box = Rectangle<float> (lower.getRight() - 330.0f, lower.getY(), 330.0f, 190.0f);
        auto& gr = b.add (Control::grplot);
        gr.x = box.getX(); gr.y = box.getY(); gr.w = box.getWidth(); gr.h = box.getHeight();
        gr.caption = "Notch Depth";
    }
    lower.removeFromRight (346.0f);
    const std::vector<CellItem> items {
        { CellItem::knob, P::sensitivity, "Sensitivity", marks ({ "0", "50", "100" }), accent, KnobStyle::cap, 1.08f },
        { CellItem::knob, P::depth, "Depth / Step", marks ({ "-3", "-9", "-15" }), g },
        { CellItem::knob, P::maxDepth, "Max Depth", marks ({ "-6", "-24", "-40" }), g },
        { CellItem::knob, P::width, "Q", marks ({ "10|0", "30|0.48", "100|1" }), g },
        { CellItem::knob, P::notches, "Notches", marks ({ "1|0", "12|0.48", "24|1" }), g },
        { CellItem::buttons, P::mode, "Mode", marks ({ "Auto", "Travar", "Limpar" }), accent },
    };
    const auto cells = grid (lower, (int) items.size());
    for (size_t i = 0; i < items.size(); ++i) place (b, items[i], cells[i]);
    return b.s;
}

// Denoise: the gate over time (the input faint behind it), the VAD threshold, the graces and the mix
Spec makeDenoise (int w, int h)
{
    using P = Denoise;
    const uint32 g = 0xffd0d0d0;
    B b ("LIVERIG DENOISE", "Voice noise suppression  -  RNNoise", w, h, graphite, light, Finish::brushed);
    b.noEars();
    fetFace (b);
    auto area = body (b);
    {
        const auto plot = area.removeFromTop (300.0f).withTrimmedBottom (14.0f).reduced (4.0f, 0.0f);
        auto& gr = b.add (Control::grplot);
        gr.x = plot.getX(); gr.y = plot.getY(); gr.w = plot.getWidth(); gr.h = plot.getHeight();
        gr.caption = "Silenced";
    }
    const std::vector<CellItem> items {
        { CellItem::knob, P::threshold, "VAD Threshold", marks ({ "Off|0", "50|0.505", "99|1" }), accent, KnobStyle::cap, 1.08f },
        { CellItem::knob, P::grace, "VAD Grace (ms)", marks ({ "0", "500", "1000" }), g },
        { CellItem::knob, P::retro, "Retro Grace (ms)", marks ({ "0", "100", "200" }), g },
        { CellItem::knob, P::mix, "Mix", marks ({ "0", "50", "100" }), g },
    };
    const auto cells = grid (area, (int) items.size());
    for (size_t i = 0; i < items.size(); ++i) place (b, items[i], cells[i]);
    return b.s;
}


//==============================================================================
struct Group { float from, to; };

Range<float> extentOf (const Control& c)
{
    switch (c.kind)
    {
        case Control::knob:   return { c.x - c.w * 0.5f - 13.0f, c.x + c.w * 0.5f + 13.0f };
        case Control::lamp:   return { c.x - c.w * 0.5f - 8.0f, c.x + c.w * 0.5f + 8.0f };
        case Control::toggle: return { c.x - 8.0f, c.x + c.w + 50.0f };
        default:              return { c.x - 4.0f, c.x + c.w + 4.0f };
    }
}
float topOf (const Control& c) { return c.kind == Control::knob || c.kind == Control::lamp ? c.y - c.w * 0.5f - 30.0f : c.y - 20.0f; }
float centreX (const Control& c) { return c.kind == Control::knob || c.kind == Control::lamp ? c.x : c.x + c.w * 0.5f; }

Spec wrap (const Spec& base, int w, int h)
{
    // the groups: controls whose extents overlap (sections and printing don't join groups)
    std::vector<Range<float>> spans;
    float bandTop = (float) base.h;
    for (auto& c : base.controls)
    {
        if (c.kind == Control::section || c.kind == Control::text) continue;
        spans.push_back (extentOf (c));
        bandTop = jmin (bandTop, topOf (c));
    }
    if (spans.size() < 2) return base;
    std::sort (spans.begin(), spans.end(), [] (auto a, auto b) { return a.getStart() < b.getStart(); });
    std::vector<Group> groups;
    for (auto& s : spans)
        if (groups.empty() || s.getStart() > groups.back().to) groups.push_back ({ s.getStart(), s.getEnd() });
        else groups.back().to = jmax (groups.back().to, s.getEnd());
    if (groups.size() < 2) return base;

    const float edge = base.ears ? 34.0f + 14.0f : 14.0f, gap = 22.0f;
    const float titleH = (base.lip.isTransparent() ? 12.0f : 28.0f) + base.titleSize + 24.0f;
    bandTop = jlimit (0.0f, (float) base.h - 40.0f, bandTop - 4.0f);
    const float bandH = (float) base.h - bandTop;

    // the row count with the biggest scale; rows balanced by width
    struct Plan { int rows = 1; std::vector<int> rowOf; float w = 0, h = 0, scale = 0; };
    auto planFor = [&] (int rows)
    {
        Plan p; p.rows = rows;
        float total = 0;
        for (auto& g : groups) total += g.to - g.from;
        const float target = total / (float) rows;
        int row = 0; float used = 0, widest = 0;
        for (size_t i = 0; i < groups.size(); ++i)
        {
            const float gw = groups[i].to - groups[i].from;
            const int left = (int) groups.size() - (int) i;
            if (used > 0 && row < rows - 1 && (used + gw * 0.5f > target || left <= rows - 1 - row)) { widest = jmax (widest, used); ++row; used = 0; }
            p.rowOf.push_back (row);
            used += gw + (used > 0 ? gap : 0.0f);
        }
        widest = jmax (widest, used);
        p.rows = row + 1;
        p.w = widest + edge * 2.0f;
        p.h = p.rows == 1 ? (float) base.h : titleH + bandH * (float) p.rows;
        p.scale = jmin ((float) w / p.w, (float) h / p.h);
        return p;
    };
    Plan best = planFor (1);
    best.w = (float) base.w; best.h = (float) base.h; best.scale = jmin ((float) w / best.w, (float) h / best.h);
    for (int rows = 2; rows <= jmin (6, (int) groups.size()); ++rows)
        if (auto p = planFor (rows); p.scale > best.scale * 1.08f) best = p;
    if (best.rows == 1) return base;

    // each group's new place: its row, and how far along it
    std::vector<Point<float>> shift (groups.size());
    {
        std::vector<float> rowWidth ((size_t) best.rows, 0.0f), cursor ((size_t) best.rows, 0.0f);
        for (size_t i = 0; i < groups.size(); ++i)
            rowWidth[(size_t) best.rowOf[i]] += (groups[i].to - groups[i].from) + (rowWidth[(size_t) best.rowOf[i]] > 0 ? gap : 0.0f);
        for (size_t i = 0; i < groups.size(); ++i)
        {
            const int r = best.rowOf[i];
            const float x0 = (best.w - rowWidth[(size_t) r]) * 0.5f;   // rows centred
            shift[i] = { x0 + cursor[(size_t) r] - groups[i].from, titleH + bandH * (float) r - bandTop };
            cursor[(size_t) r] += (groups[i].to - groups[i].from) + gap;
        }
    }
    auto groupAt = [&] (float x)
    {
        size_t k = 0;
        for (size_t i = 0; i < groups.size(); ++i) if (x >= groups[i].from - gap * 0.5f) k = i;
        return k;
    };

    Spec s = base;
    s.w = roundToInt (best.w);
    s.h = roundToInt (best.h);
    s.title = {};   // top left
    if (! base.screws.empty())   // the face's screws go to the corners of the new shape
        s.screws = { { (float) s.w - 18.0f, 30.0f }, { 18.0f, (float) s.h - 18.0f }, { (float) s.w - 18.0f, (float) s.h - 18.0f } };
    s.controls.clear();
    for (auto c : base.controls)
    {
        if (c.kind == Control::text && c.y + c.h < bandTop) continue;   // printing up in the title strip
        if (c.kind == Control::section)
        {
            // a frame around several groups: one piece per group it covers
            bool first = true;
            for (size_t i = 0; i < groups.size(); ++i)
            {
                const float a = jmax (c.x, groups[i].from), b = jmin (c.x + c.w, groups[i].to);
                if (b - a < 8.0f) continue;
                auto piece = c;
                piece.x = a + shift[i].x; piece.w = b - a; piece.y += shift[i].y;
                if (! first) piece.caption = {};
                first = false;
                s.controls.push_back (piece);
            }
            continue;
        }
        const auto d = shift[groupAt (centreX (c))];
        c.x += d.x; c.y += d.y;
        s.controls.push_back (c);
    }
    return s;
}


//==============================================================================
// the analog emulations as 500-series rack modules: each plugin's own controls (knobs, switches, its meter and
// readouts, their scales) laid out down a tall module, in one family look
enum class Surface { silver, ivory, pale, blue, navy, black, teal, red, purple, sage };
// faders: every continuous control a fader (a unit run from a fader remote); the original's own faders are kept anyway
struct ModuleLook { Surface surface; bool roundMeter = false; bool faders = false; };
using ParamTable = const std::vector<lr::Param>& (*)();

void dressModule (Spec& s, Surface surface)
{
    struct Face { uint32 a, b, c; Finish finish; uint32 ink; bool silverKnobs; };
    static const std::map<Surface, Face> faces {
        { Surface::silver, { 0xffd9dad3, 0xffb8b9b3, 0, Finish::lines, 0xff242421, true } },
        { Surface::ivory,  { 0xffebe9de, 0xffd4d2c7, 0, Finish::grain, 0xff171815, false } },
        { Surface::pale,   { 0xffb4bfb4, 0xffd0d7cb, 0xffadb8b0, Finish::painted, 0xff202420, false } },
        { Surface::blue,   { 0xff234957, 0xff31647a, 0xff204455, Finish::painted, 0xffd5ded9, false } },
        { Surface::navy,   { 0xff263d54, 0xff1a2f45, 0xff102237, Finish::painted, 0xffd5d9d3, false } },
        { Surface::black,  { 0xff252623, 0xff2e2f2b, 0, Finish::lines, 0xffdddcd3, false } },
        { Surface::teal,   { 0xff087a7b, 0xff148e8e, 0xff066463, Finish::painted, 0xffcfddd1, false } },
        { Surface::red,    { 0xffa31710, 0xffe52d22, 0xffae1a14, Finish::painted, 0xfff2d8ad, false } },
        { Surface::purple, { 0xff703c5b, 0xff8d4d70, 0xff6b3858, Finish::painted, 0xffeee1df, false } },
        { Surface::sage,   { 0xff869e86, 0xff9cae93, 0xff748e77, Finish::painted, 0xffe9e9dc, false } },
    };
    const auto& f = faces.at (surface);
    s.face = Colour (f.a);
    s.face2 = Colour (f.b);
    s.face3 = Colour (f.c);
    s.finish = f.finish;
    s.ink = Colour (f.ink);
    for (auto& c : s.controls)
        if (c.kind == Control::knob && c.colour.isTransparent()) c.light = f.silverKnobs;
}

// width / height 0: the natural design (300 or 400 wide, as tall as it needs); otherwise it fills that size, the knobs
// as big as the room after the meter, the readouts and the keys allows
Spec toModule (const Spec& old, const ModuleLook& look, ParamTable table, int width = 0, int height = 0)
{
    const auto& params = table();
    auto paramName = [&] (int id) { return id >= 0 && id < (int) params.size() ? String::fromUTF8 (params[(size_t) id].name) : String(); };
    auto choicesOf = [&] (int id)
    {
        StringArray a;
        if (id >= 0 && id < (int) params.size() && params[(size_t) id].curve == lr::Param::choice)
            for (auto* c : params[(size_t) id].choices) a.add (String::fromUTF8 (c));
        return a;
    };
    // a caption that is only a unit ("dB", "kHz", "Q") or missing: the parameter's own name
    auto captionFor = [&] (const Control& c)
    {
        const auto cap = c.caption.trimCharactersAtStart ("_").trim();
        return cap.length() <= 3 ? paramName (c.param) : cap;
    };
    // what the old panel has, in its order
    const Control* meter = nullptr;
    std::vector<const Control*> faders;
    std::vector<const Control*> displays, knobs, keys;
    for (auto& c : old.controls)
    {
        if (c.kind == Control::vu && (meter == nullptr || meter->kind != Control::vu)) meter = &c;
        else if (c.kind == Control::led && meter == nullptr) meter = &c;
        else if (c.kind == Control::display && c.param >= 0) displays.push_back (&c);
        else if (c.kind == Control::fader && c.param >= 0) faders.push_back (&c);   // the hardware's sliders and levers stay faders
        else if (c.kind == Control::knob && c.param >= 0) (look.faders ? faders : knobs).push_back (&c);
        else if ((c.kind == Control::toggle || c.kind == Control::buttons) && c.param >= 0) keys.push_back (&c);
    }
    const int n = (int) knobs.size();
    const float W = width > 0 ? (float) width : (n > 10 || (int) faders.size() + (look.faders ? n : 0) > 5 ? 400.0f : 300.0f), edge = 18.0f;
    B b (old.model.toRawUTF8(), old.subtitle.toRawUTF8(), (int) W, 100, 0xff808080, 0xff000000);
    b.noEars().title (42.0f, 20.0f, 15.0f);   // between the top screws
    b.s.moduleFrame = true;
    float y = 64.0f;

    // the meter, its bezel round it (round on some modules)
    if (meter != nullptr)
    {
        const float mw = W * 0.72f, mh = height > 0 ? jmin (W * 0.36f, (float) height * 0.2f) : W * 0.36f;
        auto& v = b.add (Control::vu);
        v = *meter;
        v.kind = Control::vu;
        v.x = (W - mw) * 0.5f; v.y = y + 12.0f; v.w = mw; v.h = mh;
        v.style = KnobStyle::module;
        v.light = look.roundMeter;
        v.colour = {};
        if (v.caption.isEmpty()) v.caption = "GR";
        y += mh + 40.0f;
    }
    // readouts (the digital reverbs' program and time)
    for (auto* d : displays)
    {
        auto& c = b.add (Control::display);
        c = *d;
        c.x = edge + 6.0f; c.y = y + 14.0f; c.w = W - 2.0f * edge - 12.0f; c.h = 34.0f;
        y += 62.0f;
    }
    // the faders (the hardware's sliders and levers), in rows across the module above the knobs, spread evenly (no row
    // of one); a channel strip's lone output fader is a horizontal throw across the module under the knobs instead
    const bool fadersLast = ! look.faders && faders.size() == 1;
    const float KW = W;   // the knobs' width
    auto fadersHeight = [&] (float yAt)
    {
        if (faders.empty()) return 0.0f;
        const int nf = (int) faders.size(), most = jmin (nf, jmax (2, (int) ((W - 2.0f * edge) / (touchUi() ? 52.0f : 66.0f)))), rowsF = (nf + most - 1) / most;
        return (float) rowsF * jlimit (170.0f, 460.0f, height > 0 ? ((float) height - yAt) * 0.45f / (float) rowsF : W * 0.7f);
    };
    auto placeFaders = [&]
    {
        if (faders.empty()) return;
        const int nf = (int) faders.size();
        // a finger needs a wider cap: on a touch screen each is about half as wide again
        const int most = jmin (nf, jmax (2, (int) ((W - 2.0f * edge) / (touchUi() ? 52.0f : 66.0f))));
        const int rowsF = (nf + most - 1) / most;
        // spread evenly, rows differing by one at most: 10 in three rows -> 4 + 3 + 3, 5 in two -> 3 + 2
        const int baseRow = nf / rowsF, extraRows = nf % rowsF, perRow = baseRow + (extraRows > 0 ? 1 : 0);
        auto rowOf = [&] (int i, int& col, int& inRow)
        {
            int at = 0;
            for (int r = 0; r < rowsF; ++r)
            {
                const int count = baseRow + (r < extraRows ? 1 : 0);
                if (i < at + count) { col = i - at; inRow = count; return r; }
                at += count;
            }
            col = 0; inRow = 1; return rowsF - 1;
        };
        // the throw: on a sized window the rows share what's left after the keys (and the knobs, if any) -- a module run
        // on faders gives them all of it; laid out freely, a set height
        float fRowH = W * 0.7f;
        if (height > 0)
        {
            const float keysH = keys.empty() ? 0.0f : 8.0f + 56.0f * (float) keys.size();   // at most a row per key
            const float knobsH = knobs.empty() ? 0.0f : (float) ((int) knobs.size() + 1) / 2.0f * 130.0f;
            const float room = (float) height - y - keysH - knobsH - 56.0f;
            fRowH = room / (float) rowsF;
        }
        fRowH = jlimit (170.0f, 460.0f, fRowH);
        const float spacing = (W - 2.0f * edge) / (float) perRow, fw = touchUi() ? jmin (34.0f, spacing * 0.48f) : jmin (20.0f, spacing * 0.34f);
        for (int i = 0; i < nf; ++i)
        {
            int col = 0, inRow = 1;
            const int row = rowOf (i, col, inRow);
            const float x0 = edge + (W - 2.0f * edge - spacing * (float) inRow) * 0.5f;   // a short row centred
            auto& c = b.add (Control::fader);
            c.param = faders[(size_t) i]->param;
            c.x = x0 + spacing * ((float) col + 0.5f) - fw * 0.5f;
            c.y = y + 16.0f + (float) row * fRowH;
            c.w = fw;
            c.h = fRowH - 48.0f;
            c.caption = captionFor (*faders[(size_t) i]);
            c.style = KnobStyle::module;
            const auto col0 = faders[(size_t) i]->colour;
            c.colour = col0.getSaturation() > 0.35f && col0.getAlpha() > 0 ? col0 : Colour();
        }
        y += (float) rowsF * fRowH;
    };
    if (! fadersLast) placeFaders();
    float knobsTop = y;
    // the knobs: a few get a big row each, like the hardware's main controls; the rest go in rows of two, three or four
    auto knob = [&] (const Control& from, float cx, float cy, float d)
    {
        auto& c = b.add (Control::knob);
        c.param = from.param;
        c.x = cx; c.y = cy; c.w = d;
        c.caption = captionFor (from);
        c.marks = from.marks;
        c.style = KnobStyle::module;
        // a coloured cap stays coloured (the console's bands, the red drive...); greys and blacks take the module's
        c.colour = from.colour.getSaturation() > 0.35f && from.colour.getAlpha() > 0 ? from.colour : Colour();
        c.pageParams = from.pageParams;
        c.pageMarks = from.pageMarks;
        c.pageCaptions = from.pageCaptions;
    };
    // the keys' rows, ahead (how many decide the room left for the knobs)
    auto keyRowsFor = [&] (float w)
    {
        int rowsUsed = 0;
        float x = edge;
        for (auto* from : keys)
        {
            StringArray labels = from->marks.size() > 1 ? from->marks : choicesOf (from->param);
            const int choices = jmax (2, labels.size());
            const bool single = from->marks.size() == 1 || choices <= 2;
            const float kw = single ? 86.0f : jmin (w - 2.0f * edge, 58.0f * (float) choices);
            if (rowsUsed == 0) rowsUsed = 1;
            if (x + kw > w - edge + 0.5f) { x = edge; ++rowsUsed; }
            x += kw + 10.0f;
        }
        return rowsUsed;
    };
    const float after = (keys.empty() ? 0.0f : 8.0f + 56.0f * (float) keyRowsFor (W)) + 46.0f;
    ignoreUnused (fadersHeight);
    struct Plan { int cols = 2, big = 0; float rowH = 132.0f, bigH = 160.0f, d = 62.0f, bigD = 92.0f; };
    Plan plan;
    plan.cols = n > 10 ? 3 : 2;
    plan.big = n <= 4 ? jmin (2, n) : 0;
    if (plan.cols == 3) { plan.rowH = 118.0f; plan.d = 54.0f; }
    if (height > 0)
    {
        const float room = (float) height - y - after;
        Plan best;
        best.d = 0.0f;
        for (int cols = 2; cols <= 4; ++cols)
            for (int big : { 0, n <= 4 ? jmin (2, n) : 0 })
            {
                const int rows = (n - big + cols - 1) / cols;
                const float units = (float) rows + 1.25f * (float) big;
                if (units <= 0.0f) continue;
                Plan p2;
                p2.cols = cols; p2.big = big;
                p2.rowH = room / units;
                p2.bigH = p2.rowH * 1.25f;
                const float cellW = (KW - 2.0f * edge) / (float) cols;
                p2.d = jmin (cellW * 0.5f, p2.rowH * 0.46f, 110.0f);
                p2.bigD = jmin (KW * 0.4f, p2.bigH * 0.5f, 140.0f);
                const float size = big > 0 && rows == 0 ? p2.bigD : p2.d;
                if (size > (best.big > 0 && (n - best.big) == 0 ? best.bigD : best.d) + 0.5f) best = p2;
            }
        if (best.d >= 40.0f || (best.big > 0 && best.bigD >= 50.0f))
        {
            // rows no taller than their knobs need; what's left goes round the block
            best.rowH = jmin (best.rowH, best.d * 2.3f);
            best.bigH = jmin (best.bigH, best.bigD * 1.85f);
            plan = best;
            const int rows = (n - plan.big + plan.cols - 1) / plan.cols;
            const float used = (float) rows * plan.rowH + (float) plan.big * plan.bigH;
            y += jmax (0.0f, (room - used) * 0.4f);
        }
    }
    knobsTop = y;
    for (int i = 0; i < plan.big; ++i)
    {
        knob (*knobs[(size_t) i], KW * 0.5f, y + plan.bigH * 0.44f, plan.bigD);
        y += plan.bigH;
    }
    const int cols = plan.cols;
    const float cellW = (KW - 2.0f * edge) / (float) cols;
    for (int i = plan.big, k = 0; i < n; ++i, ++k)
    {
        const int col = k % cols;
        const int inRow = jmin (cols, n - (i - col));
        const float x0 = edge + (KW - 2.0f * edge - cellW * (float) inRow) * 0.5f;   // a short last row is centred
        knob (*knobs[(size_t) i], x0 + cellW * ((float) col + 0.5f), y + plan.rowH * 0.42f, plan.d);
        if (col == cols - 1 || i == n - 1) y += plan.rowH;
    }
    if (fadersLast)
    {
        auto& c = b.add (Control::fader);
        c.param = faders[0]->param;
        c.x = edge + 14.0f;
        c.y = y + 22.0f;   // its caption above it
        c.w = W - 2.0f * edge - 28.0f;
        c.h = touchUi() ? 32.0f : 22.0f;
        c.caption = captionFor (*faders[0]);
        c.style = KnobStyle::module;
        const auto col0 = faders[0]->colour;
        c.colour = col0.getSaturation() > 0.35f && col0.getAlpha() > 0 ? col0 : Colour();
        y = c.y + c.h + 22.0f;
        ignoreUnused (knobsTop);
    }
    // the switches: a key for two-way ones, a row of keys for the rest; packed in rows under the knobs
    if (! keys.empty()) y += 8.0f;
    float x = edge;
    const float keyH = 28.0f, rowKeys = 56.0f;
    const size_t firstKey = b.s.controls.size();
    for (auto* from : keys)
    {
        StringArray labels = from->marks.size() > 1 ? from->marks : choicesOf (from->param);
        if (labels.isEmpty()) labels = from->marks;
        const int choices = jmax (2, labels.size());
        const bool single = from->marks.size() == 1 || choices <= 2;
        if (single)
        {
            const String on = labels.size() >= 2 ? labels[1] : labels.size() == 1 ? labels[0] : from->caption;
            labels = StringArray (on.isNotEmpty() ? on : String ("ON"));
        }
        const float w = single ? 86.0f : jmin (W - 2.0f * edge, 58.0f * (float) jmax (2, choices));
        if (x + w > W - edge + 0.5f) { x = edge; y += rowKeys; }
        auto& c = b.add (Control::buttons);
        c.param = from->param;
        c.x = x; c.y = y + 18.0f; c.w = w; c.h = keyH;
        c.marks = labels;
        c.caption = single && from->caption.equalsIgnoreCase (labels[0]) ? String() : (from->caption.isNotEmpty() ? from->caption : paramName (from->param));
        c.style = KnobStyle::module;
        x += w + 10.0f;
    }
    if (! keys.empty()) y += rowKeys;
    // each row of keys centred across the module (they were packed from the left)
    for (size_t i = firstKey; i < b.s.controls.size();)
    {
        size_t j = i;
        float left = 1.0e9f, right = -1.0e9f;
        if (b.s.controls[i].kind != Control::buttons) { ++i; continue; }
        while (j < b.s.controls.size() && b.s.controls[j].kind == Control::buttons && std::abs (b.s.controls[j].y - b.s.controls[i].y) < 0.5f)
        {
            left = jmin (left, b.s.controls[j].x);
            right = jmax (right, b.s.controls[j].x + b.s.controls[j].w);
            ++j;
        }
        const float shift = (W - (right - left)) * 0.5f - left;
        for (size_t k = i; k < j; ++k) b.s.controls[k].x += shift;
        i = j;
    }
    b.s.h = height > 0 ? jmax (height, roundToInt (y + 46.0f)) : roundToInt (y + 46.0f);
    // everything under the title centred top to bottom in the room between the title and the bottom screws
    {
        float top = 1.0e9f, bottom = -1.0e9f;
        for (const auto& c : b.s.controls)
        {
            const bool round = c.kind == Control::knob || c.kind == Control::lamp;
            const float t = round ? c.y - c.w * 0.5f - 30.0f : c.y - (c.kind == Control::buttons ? 18.0f : c.kind == Control::fader && c.w > c.h ? 16.0f : 0.0f);
            const float bt = round ? c.y + c.w * 0.5f + 22.0f : c.y + c.h + (c.kind == Control::vu ? 14.0f : c.kind == Control::fader ? (c.w > c.h ? 14.0f : 18.0f) : 0.0f);
            top = jmin (top, t);
            bottom = jmax (bottom, bt);
        }
        const float roomTop = 64.0f, roomBottom = (float) b.s.h - 40.0f;
        if (bottom > top)
        {
            const float shift = jmax (((roomTop + roomBottom) - (top + bottom)) * 0.5f, jmin (0.0f, roomTop - top));   // never up into the title
            if (std::abs (shift) > 0.5f)
                for (auto& c : b.s.controls) c.y += shift;
        }
    }
    b.s.screws = { { 22.0f, 20.0f }, { W - 22.0f, 20.0f }, { 22.0f, (float) b.s.h - 24.0f }, { W - 22.0f, (float) b.s.h - 24.0f } };
    b.s.response = old.response;
    dressModule (b.s, look.surface);
    return b.s;
}

std::map<String, Spec> build()
{
    std::map<String, Spec> m;

    // LiveRig's own four: the same rack style, in LiveRig's graphite and blue (laid out again for the window)
    m["EQ7"] = makeEq7 (1160, 620);
    m["GEQ31"] = makeGeq31 (1160, 360);
    m["MagicMaster"] = makeMagicMaster (1360, 520);
    m["MagicDrums"] = makeMagicDrums (1160, 620);
    m["Comp"] = makeComp (1060, 300);
    m["Gate"] = makeGate (1060, 300);
    m["DeFeedback"] = makeDefeedback (1160, 620);
    m["Denoise"] = makeDenoise (1160, 620);

    { // tube opto leveler: light metal, two big black knobs on printed dials, a bevelled VU, chrome toggles
        using P = OptoLeveler;
        B b ("LR OPTO LEVELER", "Leveling amplifier", 900, 250, 0xffdddddb, 0xff282b27, Finish::wrinkle);
        b.noEars().title (95, 38, 23);
        b.s.face2 = Colour (0xffbdbfbc);
        b.s.titleInk = Colour (0xffb71944);
        b.s.screws = { { 85, 19 }, { 814, 20 }, { 73, 228 }, { 326, 228 }, { 577, 228 }, { 830, 229 } };
        b.knob (P::gain, 262, 146, 60, "Gain", KnobStyle::opto, range (0, 100, 10)).styled (KnobStyle::opto)
         .knob (P::peak, 641, 146, 60, "Peak Reduction", KnobStyle::opto, range (0, 100, 10)).styled (KnobStyle::opto)
         .knob (P::meter, 763, 91, 52, "Meter", KnobStyle::opto, marks ({ "GR", "+10", "+4" })).styled (KnobStyle::opto)
         .vu (372, 68, 154, 73, P::meter, marks ({ "gr", "out", "out" })).styled (KnobStyle::opto)
         .toggle (P::mode, 85, 151, 36, "", marks ({ "Compress", "Limit" })).styled (KnobStyle::opto)
         .knob (P::emphasis, 143, 168, 26, "Emphasis", KnobStyle::chrome).styled (KnobStyle::chrome);
        m["OptoLeveler"] = b.s;
    }
    { // FET limiter: black face with a lip and white handles, big dials with silver centres, push-button columns
        using P = Fet76;
        B b ("LR FET 76", "Limiting amplifier", 900, 200, 0xff393737, 0xffeeeeee, Finish::brushed);
        b.noEars().title (604, 146, 14);
        b.s.face2 = Colour (0xff100e10);
        b.s.lip = Colour (0xff82948f);
        b.s.handles = true;
        b.s.screws = { { 60, 56 }, { 60, 150 }, { 839, 56 }, { 839, 150 } };
        b.knob (P::input, 128, 108, 76, "Input", KnobStyle::fet, marks ({ "-12", "0", "+12", "+24", "+36" })).styled (KnobStyle::fet)
         .knob (P::output, 305, 108, 76, "Output", KnobStyle::fet, marks ({ "-24", "-15", "-6", "+3", "+12" })).styled (KnobStyle::fet)
         .text ("ATTACK", 410, 30, 80, 8, 0, false)
         .knob (P::attack, 450, 72, 28, "", KnobStyle::fetSmall, marks ({ "1", "3", "5", "7" })).styled (KnobStyle::fetSmall)
         .knob (P::release, 450, 145, 28, "Release", KnobStyle::fetSmall, marks ({ "1", "3", "5", "7" })).styled (KnobStyle::fetSmall)
         .buttons (P::ratio, 561, 46, 15, 130, "Ratio", marks ({ "4", "8", "12", "20", "All" })).styled (KnobStyle::fet).lit()
         .buttons (P::meter, 782, 46, 15, 112, "Meter", marks ({ "GR", "+8", "+4", "Off" })).styled (KnobStyle::fet)
         .vu (610, 62, 136, 55, P::meter, marks ({ "gr", "out", "out", "off" })).styled (KnobStyle::fet);
        m["Fet76"] = b.s;
    }
    { // guitar compressor: three knobs and the reduction meter (laid out as a module below)
        using P = RiffComp;
        B b ("LR RIFF COMP", "Guitar compressor / leveler", 900, 220, 0xffd9dad3, 0xff242421, Finish::lines);
        b.noEars();
        b.knob (P::threshold, 140, 120, 80, "Threshold", KnobStyle::black, marks ({ "-60", "-40", "-20", "0" }), 0xffd8a33a)
         .knob (P::attack, 320, 120, 60, "Attack (ms)", KnobStyle::black, marks ({ "0", "25", "50" }))
         .knob (P::output, 480, 120, 60, "Output", KnobStyle::black, marks ({ "-30", "-15", "0" }))
         .vu (600, 60, 200, 100, -1, {}, 0, "GR");
        m["RiffComp"] = b.s;
    }
    { // stereo variable-mu limiter: a grey enclosure round a black panel, rounded meter, big grooved knobs, handle knobs, an amber lamp
        using P = VariMu670;
        B b ("LR VARIMU 670", "Variable-mu tube limiter", 1170, 420, 0xffbfc2c3, 0xffededeb);
        b.noEars().title (828, 346, 26);
        b.s.face2 = Colour (0xffaaadae);
        b.s.titleInk = Colour (0xff963e2b);
        b.s.screws = { { 28, 163 }, { 1143, 163 }, { 30, 380 }, { 1135, 380 } };
        b.section (124, 44, 924, 346, "", 0xff0d0f0e)
         .vu (220, 125, 139, 68, -1, {}, 0, "Gain Reduction").styled (KnobStyle::limiter)
         .knob (P::dcThreshold, 469, 160, 64, "DC Threshold", KnobStyle::handle, range (0, 10, 2)).styled (KnobStyle::handle)
         .knob (P::inputGain, 641, 165, 112, "Input Gain", KnobStyle::limiter, marks ({ "-20", "-10", "0", "+10", "+20" })).styled (KnobStyle::limiter)
         .knob (P::threshold, 810, 165, 112, "Threshold", KnobStyle::limiter, range (0, 10, 1)).styled (KnobStyle::limiter)
         .knob (P::timeConstant, 966, 150, 46, "Time Constant", KnobStyle::handle).styled (KnobStyle::handle)
         .toggle (P::mode, 955, 292, 36, "AGC", marks ({ "Left/Right", "Lat/Vert" })).styled (KnobStyle::limiter)
         .knob (P::output, 641, 335, 90, "Output", KnobStyle::limiter, marks ({ "-20", "-10", "0", "+10" })).styled (KnobStyle::limiter)
         .lamp (158, 286, 44, -1, 0, "Power").styled (KnobStyle::limiter);
        m["VariMu670"] = b.s;
    }
    { // mastering variable-mu: blue-grey with a lip and white handles, a pale meter, bar knobs on a black panel, chrome toggles
        using P = VariMuMaster;
        B b ("LR VARIMU MASTER", "", 870, 238, 0xff343747, 0xffd4d6cd, Finish::wrinkle);
        b.noEars().title (349, 22, 26);
        b.s.face2 = Colour (0xff393d4b);
        b.s.lip = Colour (0xff898b88);
        b.s.handles = true;
        b.s.titleInk = Colour (0xffb9bdb7);
        b.s.screws = { { 84, 60 }, { 84, 200 }, { 846, 60 }, { 846, 200 } };
        b.text ("STEREO VARIABLE-MU LIMITER COMPRESSOR", 590, 30, 232, 9, 0xffc9ccc5, false)
         .vu (105, 44, 186, 79, -1, {}, 0, "Reduction dB").styled (KnobStyle::bar)
         .section (346, 52, 476, 167, "", 0xff171b1a)
         .knob (P::recovery, 397, 101, 60, "Recovery", KnobStyle::bar, marks ({ "0.2 s|0", "8 s|1" })).styled (KnobStyle::bar)
         .knob (P::output, 491, 101, 60, "Output", KnobStyle::bar, marks ({ "-20|0", "+10|1" })).styled (KnobStyle::bar)
         .knob (P::input, 585, 104, 48, "Input", KnobStyle::bar, marks ({ "-20|0", "+20|1" })).styled (KnobStyle::bar)
         .knob (P::attack, 677, 101, 60, "Attack", KnobStyle::bar, marks ({ "25|0", "70|1" })).styled (KnobStyle::bar)
         .knob (P::threshold, 772, 101, 60, "Threshold", KnobStyle::bar, marks ({ "Min|0", "Max|1" })).styled (KnobStyle::bar)
         .toggle (P::mode, 311, 148, 30, "", marks ({ "Compress", "Limit" })).styled (KnobStyle::bar)
         .toggle (P::hpKey, 530, 168, 30, "", marks ({ "Off", "HP SC" })).styled (KnobStyle::bar)
         .toggle (P::link, 620, 168, 30, "", marks ({ "Link", "Sep" })).styled (KnobStyle::bar);
        m["VariMuMaster"] = b.s;
    }
    { // console bus compressor: the console strip's blue-grey, its caps and dotted scales, a GR meter
        using P = BusG;
        B b ("LR BUS G", "Stereo bus compressor", 960, 230, 0xff35465d, 0xffc9d1de);
        b.s.face2 = Colour (0xff1b2026);
        b.knob (P::threshold, 150, 132, 64, "Threshold", KnobStyle::console, marks ({ "-30", "-20", "-10", "0", "+10" })).styled (KnobStyle::console)
         .knob (P::ratio, 285, 132, 52, "Ratio", KnobStyle::console, {}, 0xffc34c26).styled (KnobStyle::console)
         .knob (P::attack, 400, 132, 52, "Attack (ms)", KnobStyle::console, {}, 0xff2b9baa).styled (KnobStyle::console)
         .knob (P::release, 520, 132, 52, "Release (s)", KnobStyle::console, {}, 0xff2b9baa).styled (KnobStyle::console)
         .knob (P::makeup, 650, 132, 64, "Make Up", KnobStyle::console, marks ({ "-5", "0", "+5", "+10", "+15" })).styled (KnobStyle::console)
         .vu (742, 60, 168, 112, -1, {}, 0, "Compression");
        m["BusG"] = b.s;
    }
    { // VCA compressor, 1U: black, silver knobs, LED ladder
        using P = OverEasy160;
        B b ("LR OVEREASY 160", "Compressor / limiter", 960, 170, 0xff1a1a1a, 0xffe2e2e2);
        b.title (52, 8, 18)
         .knob (P::threshold, 165, 112, 50, "Threshold", KnobStyle::silver, marks ({ "-40", "-30", "-20", "-10", "0", "+10" }))
         .knob (P::compression, 295, 112, 50, "Compression", KnobStyle::silver, marks ({ "1|0", "2|0.19", "4|0.38", "10|0.62", "\xe2\x88\x9e|1" }))
         .knob (P::output, 425, 112, 50, "Output Gain", KnobStyle::silver, marks ({ "-20", "-10", "0", "+10", "+20" }))
         .buttons (P::overEasy, 505, 92, 100, 30, "", marks ({ "Hard", "OverEasy" }), 0xffffb020)
         .buttons (P::meter, 625, 92, 150, 30, "Meter", marks ({ "In", "Out", "GR" }), 0xffffb020)
         .led (792, 100, 120, 14, P::meter, marks ({ "in", "out", "gr" }));
        m["OverEasy160"] = b.s;
    }
    { // character compressor: charcoal, silver knobs, ratio buttons with lights
        using P = Distress;
        B b ("LR DISTRESS", "Compressor / distortion", 960, 200, 0xff27272a, 0xffefefef, Finish::brushed);
        b.title (52, 8, 18)
         .knob (P::input, 150, 122, 56, "Input", KnobStyle::silver, range (0, 10, 2))
         .knob (P::attack, 280, 122, 56, "Attack", KnobStyle::silver, range (0, 10, 2))
         .knob (P::release, 410, 122, 56, "Release", KnobStyle::silver, range (0, 10, 2))
         .knob (P::output, 540, 122, 56, "Output", KnobStyle::silver, range (0, 10, 2))
         .buttons (P::ratio, 612, 52, 300, 28, "Ratio", {}, 0xffff4f3a)
         .buttons (P::dist, 612, 110, 160, 28, "Distortion", marks ({ "Off", "Dist 2", "Dist 3" }), 0xffffb020)
         .buttons (P::detectorHp, 790, 110, 122, 28, "Detector", marks ({ "Normal", "HP" }), 0xffffb020)
         .led (612, 160, 300, 10, -1, {}, 0, "");
        m["Distress"] = b.s;
    }
    { // tube leveling amp: black and gold, amber VU
        using P = TubeLeveler100;
        B b ("LR TUBE LEVELER 100", "Tube leveling amplifier", 960, 230, 0xff131313, 0xffd5c39a);
        b.knob (P::gain, 150, 148, 66, "Gain", KnobStyle::silver, marks ({ "-20", "-10", "0", "+10", "+20" }))
         .knob (P::threshold, 290, 148, 66, "Threshold", KnobStyle::silver, marks ({ "-40", "-30", "-20", "-10", "0" }))
         .knob (P::attack, 430, 148, 66, "Attack (ms)", KnobStyle::silver, marks ({ ".5|0", "2|0.27", "10|0.59", "80|1" }))
         .knob (P::release, 570, 148, 66, "Release (s)", KnobStyle::silver, marks ({ ".05|0", ".2|0.3", "1|0.65", "5|1" }))
         .toggle (P::meter, 662, 120, 40, "Meter", marks ({ "GR", "Out" }))
         .vu (752, 60, 158, 112, P::meter, marks ({ "gr", "out" }), 0, "", 0xfff6c76b)
         .lamp (680, 200, 12, -1, 0xffffb020);
        m["TubeLeveler100"] = b.s;
    }
    { // passive program EQ: blue-grey, chicken heads, two rows
        using P = PassiveEq1A;
        B b ("LR PASSIVE EQ 1A", "Program equalizer", 960, 340, 0xff5d7c8b, 0xfff4f2ea, Finish::wrinkle);
        b.knob (P::lowFreq, 140, 140, 62, "Low Freq (CPS)", KnobStyle::chicken)
         .knob (P::lowBoost, 270, 140, 62, "Boost", KnobStyle::chicken, range (0, 10, 2))
         .knob (P::lowAtten, 400, 140, 62, "Atten", KnobStyle::chicken, range (0, 10, 2))
         .knob (P::highFreq, 560, 140, 62, "High Freq (KCS)", KnobStyle::chicken)
         .knob (P::highBoost, 690, 140, 62, "Boost", KnobStyle::chicken, range (0, 10, 2))
         .knob (P::bandwidth, 820, 140, 62, "Bandwidth", KnobStyle::chicken, marks ({ "Sharp|0", "Broad|1" }))
         .knob (P::attenSel, 560, 272, 62, "Atten Sel (KCS)", KnobStyle::chicken)
         .knob (P::highAtten, 690, 272, 62, "Atten", KnobStyle::chicken, range (0, 10, 2))
         .toggle (P::eqIn, 809, 250, 40, "EQ", marks ({ "Out", "In" }))
         .lamp (140, 272, 16, -1, 0xffe02a1a, "Power");
        m["PassiveEq1A"] = b.s;
    }
    { // passive midrange EQ: the same family
        using P = PassiveMid5;
        B b ("LR PASSIVE MID 5", "Midrange equalizer", 1000, 240, 0xff5d7c8b, 0xfff4f2ea, Finish::wrinkle);
        b.toggle (P::eqIn, 60, 104, 40, "EQ", marks ({ "Out", "In" }))
         .lamp (71, 196, 14, -1, 0xffe02a1a)
         .knob (P::lowPeakFreq, 200, 148, 62, "Peak (KCS)", KnobStyle::chicken, marks ({ ".2", ".3", ".5", ".7", "1" }))
         .knob (P::lowPeak, 330, 148, 62, "Peak", KnobStyle::chicken, range (0, 10, 2))
         .knob (P::dipFreq, 470, 148, 62, "Dip (KCS)", KnobStyle::chicken, marks ({ ".2", ".3", ".5", ".7", "1", "1.5", "2", "3", "4", "5", "7" }))
         .knob (P::dip, 600, 148, 62, "Dip", KnobStyle::chicken, range (0, 10, 2))
         .knob (P::highPeakFreq, 740, 148, 62, "Peak (KCS)", KnobStyle::chicken)
         .knob (P::highPeak, 870, 148, 62, "Peak", KnobStyle::chicken, range (0, 10, 2));
        m["PassiveMid5"] = b.s;
    }
    { // class-A preamp/EQ: blue-grey, red drive, grey frequency and blue gain caps
        using P = British73;
        B b ("LR BRITISH 73", "Class A microphone preamplifier / equalizer", 980, 260, 0xff4f6479, 0xfff3f3f3, Finish::wrinkle);
        b.knob (P::drive, 140, 150, 78, "Drive", KnobStyle::cap, marks ({ "-10", "-5", "0", "+5", "+10", "+15", "+20" }), 0xffb52b21)
         .knob (P::highPass, 268, 150, 48, "High Pass", KnobStyle::cap, {}, 0xff8d8d8d)
         .knob (P::lowFreq, 372, 150, 48, "Low Freq", KnobStyle::cap, {}, 0xff8d8d8d)
         .knob (P::lowGain, 474, 150, 56, "Low Gain", KnobStyle::cap, marks ({ "-16", "-8", "0", "+8", "+16" }), 0xff3d6fb5)
         .knob (P::midFreq, 582, 150, 48, "Mid (kHz)", KnobStyle::cap, {}, 0xff8d8d8d)
         .knob (P::midGain, 684, 150, 56, "Mid Gain", KnobStyle::cap, marks ({ "-18", "-9", "0", "+9", "+18" }), 0xff3d6fb5)
         .knob (P::highGain, 792, 150, 56, "12k Gain", KnobStyle::cap, marks ({ "-16", "-8", "0", "+8", "+16" }), 0xff3d6fb5)
         .knob (P::output, 888, 150, 40, "Output", KnobStyle::black, marks ({ "-24", "0", "+12" }))
         .toggle (P::eqIn, 257, 212, 34, "", marks ({ "Out", "EQ" }))
         .toggle (P::phase, 361, 212, 34, "", marks ({ "Norm", "Phase" }))
         .lamp (140, 236, 12, -1, 0xffe02a1a);
        m["British73"] = b.s;
    }
    { // 3-band American console EQ: dark slate, black knobs with cream lines
        using P = Proportional550;
        B b ("LR PROPORTIONAL 550", "Three-band equalizer", 960, 280, 0xff33373b, 0xfff0e6c8);
        b.knob (P::lowFreq, 120, 160, 48, "Low (Hz)", KnobStyle::black)
         .knob (P::lowGain, 225, 160, 64, "Gain", KnobStyle::black, marks ({ "-12", "-6", "0", "+6", "+12" }))
         .knob (P::midFreq, 365, 160, 48, "Mid (Hz)", KnobStyle::black)
         .knob (P::midGain, 470, 160, 64, "Gain", KnobStyle::black, marks ({ "-12", "-6", "0", "+6", "+12" }))
         .knob (P::highFreq, 610, 160, 48, "High (Hz)", KnobStyle::black)
         .knob (P::highGain, 715, 160, 64, "Gain", KnobStyle::black, marks ({ "-12", "-6", "0", "+6", "+12" }))
         .toggle (P::lowShape, 160, 228, 34, "", marks ({ "Peak", "Shelf" }))
         .toggle (P::highShape, 650, 228, 34, "", marks ({ "Peak", "Shelf" }))
         .toggle (P::filter, 812, 120, 40, "Filter", marks ({ "Off", "On" }))
         .buttons (P::eqIn, 800, 200, 96, 30, "EQ", marks ({ "Out", "In" }), 0xff52d06a);
        m["Proportional550"] = b.s;
    }
    { // console channel strip: landscape four-column layout (dynamics/filters, HF/HMF, LMF/LF, output)
        using P = ConsoleE;
        constexpr float S = 1.15f;
        B b ("LR CONSOLE E", "Channel strip  -  dynamics / equalizer", 900, 650, 0xff35465d, 0xffc9d1de);
        b.noEars();
        b.s.face2 = Colour (0xff1b2026);
        const uint32 red = 0xffc34c26, green = 0xff29934a, teal = 0xff2b9baa, black = 0xff424448;
        auto X = [&] (int col, float x) { return 18.0f + (float) col * 210.0f + x * S; };
        auto Y = [&] (float y) { return 58.0f + y * S; };
        auto Y2 = [&] (float y) { return 58.0f + (y - 350.0f) * S; };   // LMF/LF start at the top of their column
        auto knobAt = [&] (float cx, float cy, int id, const char* caption, uint32 colour, StringArray m)
        {
            b.knob (id, cx, cy, 37.9f * S, caption, KnobStyle::console, m, colour).styled (KnobStyle::console);
        };
        auto knob = [&] (int col, float l, float t, int id, const char* caption, uint32 colour, StringArray m)
        {
            knobAt (X (col, l + 36), Y (t + 36), id, caption, colour, m);
        };
        auto key = [&] (int col, float l, float t, int id, const char* label, bool redKey = false)
        {
            b.buttons (id, X (col, l), Y (t), 53 * S, 21 * S, "", marks ({ label }), redKey ? 0xffa53a39 : 0).styled (KnobStyle::console);
        };
        auto label = [&] (int col, float l, float t, float w, const char* text) { b.text (text, X (col, l), Y (t), w * S, 11, 0xff9ca9c1); };
        auto divider = [&] (int col, float l, float t, float w) { b.section (X (col, l), Y (t), w * S, 1).styled (KnobStyle::console); };
        const auto gain = marks ({ "-15", "-10", "-5", "0", "+5", "+10", "+15" });

        // column 0: dynamics, then the filters
        knob (0, 5, 10, P::ratio, "Ratio", 0, marks ({ "1|0", "2|0.23", "3|0.37", "5|0.54", "8|0.69", "20|1" }));
        knob (0, 78, 52, P::threshold, "Threshold", 0, marks ({ "-30", "-20", "-10", "0", "+10" }));
        label (0, 5, 96, 70, "COMPRESS");
        knob (0, 5, 110, P::release, "Release", 0, marks ({ ".1|0", ".2|0.19", ".4|0.38", ".8|0.56", "1|0.62", "2|0.81", "4|1" }));
        b.buttons (P::fastAttack, X (0, 8), Y (200), 62 * S, 12 * S, "", marks ({ "F.ATK" })).styled (KnobStyle::console).lit();
        b.led (X (0, 94), Y (140), 53 * S, 105 * S, -1, marks ({ "20", "14", "10", "6", "3" }), 0, "").styled (KnobStyle::console);
        divider (0, 0, 255, 160);
        knob (0, 5, 262, P::hpf, "Hz", 0, marks ({ "OUT|0", "70|0.48", "100|0.59", "200|0.82", "350|1" }));
        label (0, 85, 278, 70, "FILTERS");
        knob (0, 78, 307, P::lpf, "kHz", 0, marks ({ "3|0", "4|0.14", "5|0.26", "8|0.49", "12|0.69", "OUT|1" }));

        // column 1: HF and HMF
        b.section (X (1, 9), Y (8), 142 * S, 56 * S, "EQ").styled (KnobStyle::console);
        key (1, 53, 28, P::eqIn, "IN");
        divider (1, 0, 93, 160);
        knob (1, 7, 103, P::hfGain, "dB", red, gain);
        key (1, 98, 119, P::hfBell, "BELL");
        knob (1, 85, 150, P::hfFreq, "kHz", red, marks ({ "1.5|0", "2|0.12", "3|0.29", "5|0.51", "8|0.71", "10|0.8", "16|1" }));
        label (1, 53, 160, 30, "HF");
        divider (1, 0, 187, 77);
        knob (1, 7, 195, P::hmfGain, "dB", green, gain);
        knob (1, 85, 237, P::hmfFreq, "kHz", green, marks ({ ".6|0", "1|0.21", "1.5|0.37", "3|0.66", "4.5|0.82", "7|1" }));
        knob (1, 7, 281, P::hmfQ, "Q", green, marks ({ ".5|0", "1|0.43", "1.5|0.68", "2|0.86", "2.5|1" }));
        label (1, 53, 270, 30, "HMF");

        // column 2: LMF and LF, moved up by 350 design units
        b.section (X (2, 0), Y2 (359), 77 * S, 1).styled (KnobStyle::console);
        knobAt (X (2, 7 + 36), Y2 (361 + 36), P::lmfGain, "dB", teal, gain);
        knobAt (X (2, 85 + 36), Y2 (403 + 36), P::lmfFreq, "kHz", teal, marks ({ ".2|0", ".3|0.16", ".5|0.36", ".8|0.55", "1|0.64", "1.5|0.8", "2.5|1" }));
        knobAt (X (2, 7 + 36), Y2 (449 + 36), P::lmfQ, "Q", teal, marks ({ ".5|0", "1|0.43", "1.5|0.68", "2|0.86", "2.5|1" }));
        b.text ("LMF", X (2, 53), Y2 (433), 30 * S, 11, 0xff9ca9c1);
        b.section (X (2, 81), Y2 (486), 79 * S, 1).styled (KnobStyle::console);
        knobAt (X (2, 85 + 36), Y2 (493 + 36), P::lfFreq, "Hz", black, marks ({ "30|0", "50|0.19", "100|0.44", "200|0.7", "300|0.85", "450|1" }));
        b.section (X (2, 0), Y2 (527), 77 * S, 1).styled (KnobStyle::console);
        knobAt (X (2, 7 + 36), Y2 (535 + 36), P::lfGain, "dB", black, gain);
        b.text ("LF", X (2, 53), Y2 (525), 30 * S, 11, 0xff9ca9c1);
        b.buttons (P::lfBell, X (2, 98), Y2 (583), 53 * S, 21 * S, "", marks ({ "BELL" }), 0).styled (KnobStyle::console);

        // column 3: output fader and meter
        label (3, 3, 150, 80, "OUTPUT");
        label (3, 97, 150, 45, "METER");
        b.fader (P::output, X (3, 3), Y (169), 80 * S, 322 * S, "").styled (KnobStyle::console);
        b.s.controls.back().marks = marks ({ "+20", "+10", "0", "-10", "-20" });
        b.led (X (3, 97), Y (179), 45 * S, 326 * S, -1, {}, 1, "").styled (KnobStyle::console);
        m["ConsoleE"] = b.s;
    }
    { // British console compressor/limiter: grey-blue, red thresholds, VU
        using P = Bus33;
        B b ("LR BUS 33", "Limiter / compressor", 960, 270, 0xff6e7f90, 0xfff5f5f5, Finish::wrinkle);
        b.section (52, 60, 250, 198, "Limiter")
         .section (312, 60, 430, 198, "Compressor")
         .knob (P::limitThreshold, 115, 150, 52, "Level", KnobStyle::cap, marks ({ "-12", "-6", "0" }), 0xffb23a2e)
         .knob (P::limitRecovery, 235, 150, 48, "Recovery", KnobStyle::cap, {}, 0xff8d8d8d)
         .toggle (P::limitIn, 104, 212, 34, "", marks ({ "Out", "In" }))
         .knob (P::compThreshold, 380, 150, 52, "Threshold", KnobStyle::cap, marks ({ "-30", "-20", "-10", "0" }), 0xffb23a2e)
         .knob (P::compRatio, 495, 150, 48, "Ratio", KnobStyle::cap, {}, 0xff8d8d8d)
         .knob (P::compRecovery, 605, 150, 48, "Recovery", KnobStyle::cap, {}, 0xff8d8d8d)
         .toggle (P::compIn, 369, 212, 34, "", marks ({ "Out", "In" }))
         .knob (P::gain, 700, 150, 42, "Gain", KnobStyle::cap, marks ({ "0", "10", "20" }), 0xff8d8d8d)
         .vu (765, 70, 145, 110, -1, {}, 0, "Gain Reduction")
         .lamp (837, 228, 12, -1, 0xffe02a1a);
        m["Bus33"] = b.s;
    }
    { // tape machine: warm grey brushed, reels, VU, transport-style controls
        using P = Tape800;
        B b ("LR TAPE 800", "Two-track tape recorder", 1000, 400, 0xffc8c5be, 0xff202020, Finish::brushed);
        b.section (60, 56, 560, 196, "", 0xff2b2b2b)
         .reels (80, 62, 520, 184)
         .vu (668, 66, 248, 140, -1, {}, 1, "Output")
         .buttons (P::speed, 64, 306, 186, 32, "Speed (ips)", marks ({ "7.5", "15", "30" }), 0xffffcf5a)
         .knob (P::input, 330, 330, 58, "Input", KnobStyle::black, marks ({ "-12", "-6", "0", "+6", "+12", "+18" }))
         .knob (P::output, 455, 330, 58, "Output", KnobStyle::black, marks ({ "-18", "-12", "-6", "0", "+6", "+12" }))
         .toggle (P::bias, 545, 300, 56, "Bias", marks ({ "Under", "Nom", "Over" }))
         .toggle (P::tape, 655, 306, 40, "Tape", marks ({ "Vintage", "Modern" }))
         .knob (P::wowFlutter, 800, 330, 52, "Wow & Flutter", KnobStyle::black, range (0, 10, 5))
         .knob (P::hiss, 905, 330, 44, "Hiss", KnobStyle::black, range (0, 10, 5));
        m["Tape800"] = b.s;
    }
    { // studio plate: green-grey remote panel, a big decay control
        using P = Plate140;
        B b ("LR PLATE 140", "Reverberation plate", 960, 260, 0xff6c7a68, 0xfff4f1e6, Finish::wrinkle);
        b.knob (P::decay, 165, 160, 100, "Decay (s)", KnobStyle::big, marks ({ ".4|0", "1|0.34", "2|0.59", "4|0.85", "6|1" }))
         .knob (P::predelay, 335, 160, 56, "Pre-Delay (ms)", KnobStyle::black, marks ({ "0", "50", "100", "150", "200" }))
         .knob (P::damping, 455, 160, 56, "Damping", KnobStyle::black, marks ({ "2k|0", "4k|0.33", "8k|0.67", "16k|1" }))
         .knob (P::lowCut, 575, 160, 56, "Low Cut", KnobStyle::black, marks ({ "20|0", "100|0.47", "300|0.8", "600|1" }))
         .knob (P::width, 695, 160, 56, "Width", KnobStyle::black, marks ({ "0", "50", "100" }))
         .knob (P::mix, 830, 160, 66, "Mix", KnobStyle::black, marks ({ "0", "25", "50", "75", "100" }));
        m["Plate140"] = b.s;
    }
    { // tape echo: black, silver knobs, the big mode selector in the middle
        using P = SpaceEcho;
        B b ("LR SPACE TAPE ECHO", "Tape echo / spring reverb", 1040, 270, 0xff141414, 0xffe8e8e8, Finish::wrinkle);
        b.knob (P::inputVolume, 100, 160, 52, "Input", KnobStyle::silver, marks ({ "-12", "0", "+12" }))
         .knob (P::repeatRate, 195, 160, 52, "Repeat Rate", KnobStyle::silver, range (0, 10, 5))
         .knob (P::intensity, 290, 160, 52, "Intensity", KnobStyle::silver, range (0, 10, 5))
         .knob (P::echoVolume, 385, 160, 52, "Echo Volume", KnobStyle::silver, range (0, 10, 5))
         .knob (P::mode, 530, 160, 96, "Mode Selector", KnobStyle::big)
         .knob (P::reverbVolume, 670, 160, 52, "Reverb Volume", KnobStyle::silver, range (0, 10, 5))
         .knob (P::bass, 765, 160, 52, "Bass", KnobStyle::silver, marks ({ "-5", "0", "+5" }))
         .knob (P::treble, 860, 160, 52, "Treble", KnobStyle::silver, marks ({ "-5", "0", "+5" }))
         .knob (P::wow, 955, 160, 52, "Wow", KnobStyle::silver, range (0, 10, 5))
         .text ("ECHO  1-4   |   ECHO + REVERB  5-11   |   REVERB  12", 380, 240, 300, 9, 0xff9fd39a)
         .lamp (470, 34, 10, -1, 0xff4cff4c);
        m["SpaceEcho"] = b.s;
    }
    { // spring reverb: blonde tolex-cream panel, chicken heads, jewel lamp
        using P = SpringTank;
        B b ("LR SPRING TANK", "Spring reverberation", 900, 220, 0xffe2d4b2, 0xff3a2816, Finish::wrinkle);
        b.noEars().title (24, 12, 22)
         .knob (P::dwell, 140, 138, 58, "Dwell", KnobStyle::chicken, range (0, 10, 2))
         .knob (P::decay, 280, 138, 58, "Decay (s)", KnobStyle::chicken, marks ({ "1|0", "2|0.43", "3|0.68", "5|1" }))
         .knob (P::tone, 420, 138, 58, "Tone", KnobStyle::chicken, marks ({ "1.5k|0", "3k|0.41", "5k|0.72", "8k|1" }))
         .knob (P::lowCut, 560, 138, 58, "Low Cut", KnobStyle::chicken, marks ({ "50|0", "100|0.25", "300|0.65", "800|1" }))
         .knob (P::mix, 700, 138, 58, "Mix", KnobStyle::chicken, marks ({ "0", "50", "100" }))
         .lamp (820, 132, 18, -1, 0xffe02a1a, "On");
        m["SpringTank"] = b.s;
    }
    { // de-esser, 1U: grey, black knobs, LED meter
        using P = DeEss902;
        B b ("LR DE-ESS 902", "De-esser", 960, 170, 0xff8e9193, 0xff141414);
        b.title (52, 8, 18)
         .knob (P::threshold, 160, 112, 50, "Threshold", KnobStyle::black, marks ({ "-50", "-25", "0" }))
         .knob (P::frequency, 290, 112, 50, "Frequency (kHz)", KnobStyle::black, marks ({ ".8|0", "2|0.4", "5|0.8", "8|1" }))
         .knob (P::range, 420, 112, 50, "Range (dB)", KnobStyle::black, marks ({ "0", "10", "20" }))
         .buttons (P::mode, 500, 92, 170, 30, "Mode", marks ({ "HF Only", "Wideband" }), 0xffffb020)
         .buttons (P::listen, 690, 92, 90, 30, "", marks ({ "Off", "Listen" }), 0xffffb020)
         .led (798, 100, 114, 14, -1, {}, 0, "");
        m["DeEss902"] = b.s;
    }
    { // tube preamp: deep red, cream printing, chicken heads
        using P = TubePre;
        B b ("LR TUBE PRE", "Tube preamplifier / equalizer", 1000, 240, 0xff5b2421, 0xffefe3c6, Finish::wrinkle);
        b.knob (P::drive, 150, 148, 82, "Drive", KnobStyle::chicken, marks ({ "-10", "0", "+10", "+20", "+30" }))
         .knob (P::level, 300, 148, 70, "Level", KnobStyle::chicken, marks ({ "-30", "-20", "-10", "0", "+10" }))
         .toggle (P::lowFreq, 398, 118, 40, "Low", marks ({ "70", "100" }))
         .knob (P::lowGain, 530, 148, 56, "Low Gain", KnobStyle::chicken)
         .toggle (P::highFreq, 615, 112, 52, "High", marks ({ "4.5k", "7k", "10k" }))
         .knob (P::highGain, 745, 148, 56, "High Gain", KnobStyle::chicken)
         .toggle (P::impedance, 838, 76, 40, "Input Z", marks ({ "Low", "High" }))
         .toggle (P::polarity, 838, 160, 40, "Polarity", marks ({ "Norm", "Rev" }))
         .lamp (150, 222, 10, -1, 0xffe02a1a);
        m["TubePre"] = b.s;
    }

    { // LR Hall 480: the large-frame hall, run from a remote of sliders; program buttons and LED readouts
        using P = Hall480;
        B b ("LR HALL 480", "Digital effects system  -  random hall", 1120, 380, 0xff3a3d42, 0xffe8e8e8, Finish::brushed);
        b.display (P::program, 60, 82, 220, 40, "Program", 0xffff3b30).display (P::decay, 60, 152, 220, 40, "Decay", 0xffff3b30)
         .buttons (P::program, 60, 222, 220, 120, "", marks ({ "Random", "Concert", "Small", "Room", "Plate" }), 0xffff5b4f);
        static const char* caps[] = { "DECAY", "SIZE", "PRE", "DIFF", "BASS X", "XOVER", "TREBLE", "SPIN", "WANDER", "MIX" };
        const int ids[] = { P::decay, P::size, P::predelay, P::diffusion, P::bassMult, P::crossover, P::trebleDecay, P::spin, P::wander, P::mix };
        for (int i = 0; i < 10; ++i)
            b.fader (ids[i], 330.0f + (float) i * 72.0f, 70, 30, 260, caps[i], i == 9 ? 0xffff5b4f : 0xff3a3a3a);
        b.section (312, 58, 744, 304, "", 0x22000000);
        m["Hall480"] = b.s;
    }
    { // LR Vintage 224: the first-generation hall's slider remote, navy with green readouts
        using P = Vintage224;
        B b ("LR VINTAGE 224", "Digital reverberator  -  bass and mid decay", 1100, 380, 0xff1d2738, 0xffe2e8f0, Finish::painted);
        b.display (P::program, 60, 82, 220, 40, "Program", 0xff57ff6a).display (P::midDecay, 60, 152, 220, 40, "Mid Decay", 0xff57ff6a)
         .buttons (P::program, 60, 222, 220, 120, "", marks ({ "Concert", "Small", "Plate", "Chamber", "Room" }), 0xff57ff6a);
        static const char* caps[] = { "BASS", "MID", "XOVER", "TREBLE", "DEPTH", "PRE", "DIFF", "CHORUS", "MIX" };
        const int ids[] = { P::bassDecay, P::midDecay, P::crossover, P::trebleDecay, P::depth, P::predelay, P::diffusion, P::chorus, P::mix };
        for (int i = 0; i < 9; ++i)
            b.fader (ids[i], 340.0f + (float) i * 78.0f, 70, 30, 260, caps[i], i == 8 ? 0xff57ff6a : 0xfff0f0f0);
        m["Vintage224"] = b.s;
    }
    { // LR Digital 250: the tall studio unit of the coloured levers
        using P = Digital250;
        B b ("LR DIGITAL 250", "Electronic reverberator", 900, 400, 0xff6d7b86, 0xfff5f5f5, Finish::wrinkle);
        b.fader (P::reverbTime, 70, 104, 430, 46, "REVERB TIME", 0xffd23b2b)
         .fader (P::lowFactor, 70, 178, 430, 46, "LOW", 0xff2f6fd0)
         .fader (P::highFactor, 70, 252, 430, 46, "HIGH", 0xffe8d24a)
         .fader (P::predelay, 70, 326, 430, 46, "PRE-DELAY", 0xff3fa04a)
         .display (P::reverbTime, 560, 90, 260, 46, "Reverb Time", 0xffff3b30)
         .buttons (P::program, 560, 180, 260, 40, "Program", marks ({ "Reverb", "Space" }), 0xffffb020)
         .knob (P::mix, 690, 300, 70, "Mix", KnobStyle::black, marks ({ "0", "50", "100" }));
        m["Digital250"] = b.s;
    }
    { // LR NonLin 16: the black 80s rack, red LED readouts and program keys
        using P = NonLin16;
        B b ("LR NONLIN 16", "Digital reverberation system", 1040, 280, 0xff141414, 0xffd8d8d8, Finish::painted);
        b.display (P::program, 60, 70, 210, 40, "Program", 0xffff3b30).display (P::decay, 60, 140, 210, 40, "Decay", 0xffff3b30)
         .buttons (P::program, 300, 70, 420, 34, "Program", marks ({ "Ambience", "Room", "Hall", "NonLin", "Reverse" }), 0xffff4f3a)
         .knob (P::decay, 340, 190, 58, "Decay", KnobStyle::black, marks ({ ".1|0", "1|0.5", "10|1" }))
         .knob (P::predelay, 460, 190, 58, "Pre-Delay", KnobStyle::black, marks ({ "0", "150", "300" }))
         .knob (P::damping, 580, 190, 58, "HF Damping", KnobStyle::black, marks ({ "2k|0", "6k|0.53", "16k|1" }))
         .knob (P::width, 700, 190, 58, "Width", KnobStyle::black, marks ({ "0", "50", "100" }))
         .knob (P::mix, 860, 170, 76, "Mix", KnobStyle::silver, marks ({ "0", "25", "50", "75", "100" }));
        m["NonLin16"] = b.s;
    }
    { // LR Room 2016: the black effects processor with its blue legends
        using P = Room2016;
        B b ("LR ROOM 2016", "Stereo room reverb", 1080, 300, 0xff16181c, 0xff8fc4ff, Finish::brushed);
        b.display (P::program, 60, 70, 220, 40, "Program", 0xff4fb0ff).display (P::decay, 60, 140, 220, 40, "Decay", 0xff4fb0ff)
         .buttons (P::program, 60, 210, 220, 34, "", marks ({ "Stereo Rm", "Room", "Hi-D Plate" }), 0xff4fb0ff);
        const int ids[] = { P::size, P::decay, P::position, P::diffusion, P::hfCut, P::lowCut, P::predelay, P::mix };
        const char* caps[] = { "Size", "Decay", "Position", "Diffusion", "HF Cut", "Low Cut", "Pre-Delay", "Mix" };
        const StringArray mk[] = { marks ({ "S", "M", "L" }), marks ({ ".2|0", "1|0.41", "10|1" }), marks ({ "Front", "Rear" }), marks ({ "0", "100" }),
                                   marks ({ "1k|0", "5k|0.54", "20k|1" }), marks ({ "20|0", "100|0.5", "500|1" }), marks ({ "0", "100", "200" }), marks ({ "0", "50", "100" }) };
        for (int i = 0; i < 8; ++i)
            b.knob (ids[i], 345.0f + (float) i * 92.0f, 168, 54, caps[i], KnobStyle::black, mk[i]);
        m["Room2016"] = b.s;
    }
    { // LR Room Sim QR: the grey room simulator: the big room-size knob, levels and the Freeze key
        using P = RoomSimQR;
        B b ("LR ROOM SIM QR", "Room simulator", 1060, 320, 0xff8c9196, 0xff15181b, Finish::painted);
        b.knob (P::roomSize, 150, 180, 110, "Room Size", KnobStyle::big, marks ({ "10|0", "1k|0.4", "100k|0.8", "1M|1" }))
         .display (P::roomSize, 260, 70, 180, 36, "Volume", 0xffffb020)
         .knob (P::decay, 320, 190, 56, "Decay", KnobStyle::black, marks ({ ".1|0", "1|0.4", "30|1" }))
         .knob (P::lowRt, 425, 190, 50, "Low RT", KnobStyle::black, marks ({ ".5x|0", "1x|0.5", "2x|1" }))
         .knob (P::damping, 525, 190, 50, "High Damp", KnobStyle::black, marks ({ "1k|0", "4k|0.5", "16k|1" }))
         .knob (P::predelay, 625, 190, 50, "Pre-Delay", KnobStyle::black, marks ({ "0", "150", "300" }))
         .knob (P::earlyLevel, 725, 190, 50, "Early", KnobStyle::black, marks ({ "-30", "0", "+6" }))
         .knob (P::reverbLevel, 825, 190, 50, "Reverb", KnobStyle::black, marks ({ "-30", "0", "+6" }))
         .buttons (P::freeze, 890, 70, 120, 36, "Freeze", marks ({ "Off", "Freeze" }), 0xff4fb0ff)
         .knob (P::mix, 950, 200, 56, "Mix", KnobStyle::silver, marks ({ "0", "50", "100" }));
        m["RoomSimQR"] = b.s;
    }
    { // LR Rev 7: the champagne 80s digital reverb with its green LCD
        using P = Rev7;
        B b ("LR REV 7", "Digital reverberator", 1060, 300, 0xffbdb3a0, 0xff222222, Finish::brushed);
        b.display (P::program, 60, 70, 230, 42, "Program", 0).display (P::revTime, 60, 140, 230, 42, "Rev Time", 0);
        b.s.controls[b.s.controls.size() - 1].style = KnobStyle::silver;
        b.s.controls[b.s.controls.size() - 2].style = KnobStyle::silver;
        b.buttons (P::program, 60, 212, 230, 34, "", marks ({ "Hall", "Room", "Vocal", "Plate" }), 0xffe02a1a);
        const int ids[] = { P::revTime, P::highRatio, P::predelay, P::balance, P::diffusion, P::lpf, P::hpf, P::mix };
        const char* caps[] = { "Rev Time", "High Ratio", "Delay", "ER/Rev", "Diffusion", "LPF", "HPF", "Mix" };
        const StringArray mk[] = { marks ({ ".3|0", "3|0.5", "30|1" }), marks ({ ".1", "1" }), marks ({ "0", "100", "200" }), marks ({ "ER", "Rev" }),
                                   marks ({ "0", "10" }), marks ({ "1k|0", "4k|0.5", "16k|1" }), marks ({ "20|0", "140|0.5", "1k|1" }), marks ({ "0", "50", "100" }) };
        for (int i = 0; i < 8; ++i)
            b.knob (ids[i], 360.0f + (float) i * 88.0f, 170, 50, caps[i], KnobStyle::silver, mk[i]);
        m["Rev7"] = b.s;
    }
    { // LR Concert 7: the modern reference hall: black and brushed silver, one big knob, blue readouts
        using P = Concert7;
        B b ("LR CONCERT 7", "Stereo reverb processor", 1100, 320, 0xff1a1b1d, 0xffcfd6de, Finish::brushed);
        b.display (P::program, 60, 70, 230, 40, "Program", 0xff6fb6ff).display (P::decay, 60, 140, 230, 40, "Decay", 0xff6fb6ff)
         .buttons (P::program, 60, 210, 230, 70, "", marks ({ "L Hall", "M Hall", "S Hall", "Room", "Chamb.", "Plate" }), 0xff6fb6ff)
         .knob (P::decay, 400, 175, 110, "Decay", KnobStyle::silver, marks ({ ".2|0", "2|0.5", "20|1" }));
        const int ids[] = { P::size, P::predelay, P::lowRt, P::hfDamp, P::diffusion, P::earlyLevel, P::reverbLevel, P::mix };
        const char* caps[] = { "Size", "Pre-Delay", "Low RT", "HF Damp", "Diffusion", "Early", "Reverb", "Mix" };
        const StringArray mk[] = { marks ({ "0", "100" }), marks ({ "0", "250" }), marks ({ ".25x|0", "1x|0.67", "2x|1" }), marks ({ "2k|0", "6k|0.48", "20k|1" }),
                                   marks ({ "0", "100" }), marks ({ "-30", "+6" }), marks ({ "-30", "+6" }), marks ({ "0", "50", "100" }) };
        for (int i = 0; i < 8; ++i)
            b.knob (ids[i], 540.0f + (float) (i % 4) * 130.0f, i < 4 ? 110.0f : 236.0f, 48, caps[i], KnobStyle::silver, mk[i]);
        m["Concert7"] = b.s;
    }
    { // LR Studio 6000: the big-studio frame: dark grey with blue, room types and a row of knobs
        using P = Studio6000;
        B b ("LR STUDIO 6000", "Multi-engine reverb  -  room types", 1100, 300, 0xff2b2f35, 0xffd6e4f2, Finish::painted);
        b.display (P::type, 60, 70, 230, 40, "Type", 0xff4fb0ff).display (P::decay, 60, 140, 230, 40, "Decay", 0xff4fb0ff)
         .buttons (P::type, 60, 210, 230, 34, "", marks ({ "Hall", "Church", "Club", "Arena", "Studio" }), 0xff4fb0ff);
        const int ids[] = { P::decay, P::size, P::predelay, P::earlyLevel, P::reverbLevel, P::hiCut, P::loCut, P::modulation, P::mix };
        const char* caps[] = { "Decay", "Size", "Pre-Delay", "Early", "Reverb", "Hi Cut", "Lo Cut", "Mod", "Mix" };
        const StringArray mk[] = { marks ({ ".2|0", "2|0.5", "20|1" }), marks ({ "0", "100" }), marks ({ "0", "250" }), marks ({ "-30", "+6" }), marks ({ "-30", "+6" }),
                                   marks ({ "1k|0", "4k|0.46", "20k|1" }), marks ({ "20|0", "100|0.5", "500|1" }), marks ({ "0", "100" }), marks ({ "0", "50", "100" }) };
        for (int i = 0; i < 9; ++i)
            b.knob (ids[i], 345.0f + (float) i * 82.0f, 170, 48, caps[i], KnobStyle::cap, mk[i], i == 8 ? 0xff4fb0ff : 0xffbfc6cf);
        m["Studio6000"] = b.s;
    }
    { // LR Echo Chamber: the studio's basement chamber: a cream control box with chicken heads
        using P = EchoChamber;
        B b ("LR ECHO CHAMBER", "Reverberation chamber  -  speaker and microphones", 980, 260, 0xffe4dac2, 0xff3a2a18, Finish::wrinkle);
        b.buttons (P::chamber, 60, 90, 200, 36, "Chamber", marks ({ "Small", "Medium", "Large" }), 0xffe0a040)
         .lamp (160, 190, 16, -1, 0xffe02a1a, "Send")
         .knob (P::decay, 340, 150, 64, "Decay", KnobStyle::chicken, marks ({ ".5|0", "1.5|0.48", "5|1" }))
         .knob (P::distance, 460, 150, 64, "Mic Distance", KnobStyle::chicken, marks ({ "Near", "Far" }))
         .knob (P::lowCut, 580, 150, 56, "Low Cut", KnobStyle::chicken, marks ({ "40|0", "150|0.49", "600|1" }))
         .knob (P::highCut, 690, 150, 56, "High Cut", KnobStyle::chicken, marks ({ "2k|0", "7k|0.64", "14k|1" }))
         .knob (P::drive, 800, 150, 56, "Drive", KnobStyle::chicken, marks ({ "0", "5", "10" }))
         .knob (P::mix, 905, 150, 56, "Mix", KnobStyle::chicken, marks ({ "0", "50", "100" }));
        m["EchoChamber"] = b.s;
    }
    for (auto& [id, spec] : m)
        restyle (spec);
    // every analog emulation as a 500-series module, each with its faceplate
    struct Module { const char* id; ParamTable table; ModuleLook look; };
   #define LR_MODULE(T, ...) Module { #T, &T::table, ModuleLook { __VA_ARGS__ } }
    static const Module modules[] = {
        LR_MODULE (RiffComp, Surface::silver, true),  LR_MODULE (OptoLeveler, Surface::pale),       LR_MODULE (TubeLeveler100, Surface::teal),  LR_MODULE (Fet76, Surface::black),
        LR_MODULE (OverEasy160, Surface::red, true),  LR_MODULE (Distress, Surface::black),       LR_MODULE (BusG, Surface::silver),
        LR_MODULE (VariMu670, Surface::silver, true), LR_MODULE (VariMuMaster, Surface::navy),    LR_MODULE (DeEss902, Surface::purple),
        LR_MODULE (Bus33, Surface::sage),             LR_MODULE (ConsoleE, Surface::black),       LR_MODULE (British73, Surface::blue),
        LR_MODULE (Proportional550, Surface::black),  LR_MODULE (PassiveEq1A, Surface::ivory),    LR_MODULE (PassiveMid5, Surface::ivory),
        LR_MODULE (TubePre, Surface::ivory, true),    LR_MODULE (Tape800, Surface::sage),         LR_MODULE (SpaceEcho, Surface::navy),
        LR_MODULE (SpringTank, Surface::pale),        LR_MODULE (Plate140, Surface::silver),      LR_MODULE (EchoChamber, Surface::ivory),
        LR_MODULE (Hall480, Surface::black, false, true),          LR_MODULE (Vintage224, Surface::navy, false, true),      LR_MODULE (Digital250, Surface::silver, false, true),
        LR_MODULE (NonLin16, Surface::red, false, true),           LR_MODULE (Room2016, Surface::blue, false, true),        LR_MODULE (RoomSimQR, Surface::teal, false, true),
        LR_MODULE (Rev7, Surface::pale, false, true),              LR_MODULE (Concert7, Surface::purple, false, true),      LR_MODULE (Studio6000, Surface::navy, false, true),
    };
   #undef LR_MODULE
    struct Source { String id; Spec old; ModuleLook look; ParamTable table; };
    std::vector<Source> moduleSources;
    for (auto& mod : modules)
        if (auto it = m.find (mod.id); it != m.end())
        {
            moduleSources.push_back ({ mod.id, it->second, mod.look, mod.table });
            it->second = toModule (it->second, mod.look, mod.table);
        }
    // every panel adapts to the window: the analog ones wrap their control groups onto rows,
    // LiveRig's own are laid out afresh
    for (auto& [id, spec] : m)
    {
        const Spec base = spec;
        spec.layout = [base] (int w, int h) { return wrap (base, w, h); };
    }
    // the modules: laid out afresh for the window (a phone: bigger knobs to fill it)
    for (auto& src : moduleSources)
        m[src.id].layout = [old = src.old, look = src.look, table = src.table] (int w, int h)
        {
            const float z = zoomFor (w, h);
            return toModule (old, look, table, roundToInt ((float) w / z), roundToInt ((float) h / z));
        };
    auto own = [&] (const char* id, Spec (*make) (int, int))
    {
        m[id].layout = [make] (int w, int h)
        {
            const float z = zoomFor (w, h);
            auto s = make (roundToInt ((float) w / z), roundToInt ((float) h / z));
            restyle (s);
            return s;
        };
    };
    own ("EQ7", makeEq7);
    // EQ7 on a wide window: zoomed by the width (not the height), so the curve gets the window's height
    m["EQ7"].layout = [] (int w, int h)
    {
        const bool wideWindow = w > h * 1.5f;
        const float z = wideWindow ? jlimit (1.0f, 2.4f, jmin ((float) w / 900.0f, (float) h / 420.0f)) : zoomFor (w, h);
        auto s = makeEq7 (roundToInt ((float) w / z), roundToInt ((float) h / z));
        restyle (s);
        return s;
    };
    own ("GEQ31", makeGeq31);
    own ("Comp", makeComp);
    own ("Gate", makeGate);
    own ("DeFeedback", makeDefeedback);
    own ("Denoise", makeDenoise);
    return m;
}
}

static const std::map<String, Spec>& allSpecs()
{
    static const auto all = build();
    return all;
}

StringArray specIds()
{
    StringArray ids;
    for (auto& [id, s] : allSpecs()) ids.add (id);
    return ids;
}

const Spec* specFor (const String& id)
{
    const auto& all = allSpecs();
    const auto it = all.find (id);
    return it == all.end() ? nullptr : &it->second;
}
}
