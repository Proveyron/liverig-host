// The control catalog: every knob style and colour, switch, button, fader, meter, lamp, readout and the other
// drawn parts of LiveRig's plugin panels, rendered alone (transparent, 4x) in each of their states, with which
// panels use them. "LiveRig Host.exe --render-controls <folder>" writes the PNGs and catalog.json.
#include "HardwarePanel.h"
#include "../plugins/analog/AnalogKit.h"

using namespace juce;

namespace hw
{
namespace
{
// parameters to put the controls in their states
struct CatalogProcessor : public AudioProcessor
{
    enum { value, two, three, five, text, dot0 };
    CatalogProcessor()
    {
        addParameter (new AudioParameterFloat (ParameterID { "v", 1 }, "Value", 0.0f, 1.0f, 0.5f));
        addParameter (new AudioParameterChoice (ParameterID { "c2", 1 }, "Two", StringArray { "Off", "On" }, 0));
        addParameter (new AudioParameterChoice (ParameterID { "c3", 1 }, "Three", StringArray { "Low", "Mid", "High" }, 0));
        addParameter (new AudioParameterChoice (ParameterID { "c5", 1 }, "Five", StringArray { "A", "B", "C", "D", "E" }, 0));
        addParameter (new AudioParameterChoice (ParameterID { "t", 1 }, "Text", StringArray { "RANDOM HALL", "2.40 S" }, 0));
        for (int i = 0; i < 14; ++i)
            addParameter (new AudioParameterFloat (ParameterID { "d" + String (i), 1 }, "Dot " + String (i), 0.0f, 1.0f, 0.5f));
    }
    void set (int id, float v) { getParameters()[id]->setValueNotifyingHost (v); }
    const String getName() const override { return "Catalog"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (AudioBuffer<float>&, MidiBuffer&) override {}
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const String getProgramName (int) override { return {}; }
    void changeProgramName (int, const String&) override {}
    void getStateInformation (MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
};

String hex (Colour c) { return c.isTransparent() ? String ("default") : c.toDisplayString (false).toLowerCase(); }
String styleName (KnobStyle s)
{
    switch (s)
    {
        case KnobStyle::black:    return "black";
        case KnobStyle::skirt:    return "skirt";
        case KnobStyle::silver:   return "silver";
        case KnobStyle::cap:      return "cap";
        case KnobStyle::chicken:  return "chicken";
        case KnobStyle::big:      return "big";
        case KnobStyle::bakelite: return "bakelite";
        case KnobStyle::marconi:  return "marconi";
        case KnobStyle::studio:   return "studio";
        case KnobStyle::liverig:  return "liverig";
    }
    return "black";
}

struct Catalog
{
    File folder;
    Array<var> items;

    // one control alone, in one state, at 4x
    String render (const String& file, const Control& control, int w, int h,
                   std::function<void (CatalogProcessor&, lr::Meters&)> setup = nullptr, bool bare = true, Finish finish = Finish::painted,
                   Colour face = Colour (0xff3a3d42), Colour ink = Colour (0xffe8e8e8))
    {
        Spec s;
        s.w = w; s.h = h; s.bare = bare; s.finish = finish; s.face = face; s.ink = ink;
        s.model = bare ? String() : String ("FACEPLATE");
        s.subtitle = bare ? String() : String ("Finish sample");
        s.controls.push_back (control);
        CatalogProcessor p;
        lr::Meters m;
        if (setup) setup (p, m);
        std::unique_ptr<AudioProcessorEditor> ed (createEditor (p, s, &m));
        ed->setSize (w, h);
        const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 4.0f);
        const auto f = folder.getChildFile (file + ".png");
        f.deleteFile();
        if (auto out = f.createOutputStream()) PNGImageFormat().writeImageToStream (img, *out);
        return f.getFileName();
    }

    void add (const String& group, const String& title, const String& sizeNote, const StringArray& usedBy, const Array<var>& images, const String& notes = {})
    {
        auto* o = new DynamicObject();
        o->setProperty ("group", group);
        o->setProperty ("title", title);
        o->setProperty ("size", sizeNote);
        Array<var> used;
        for (auto& u : usedBy) used.add (u);
        o->setProperty ("usedBy", used);
        o->setProperty ("images", images);
        o->setProperty ("notes", notes);
        items.add (var (o));
    }

    static var image (const String& file, const String& state)
    {
        auto* o = new DynamicObject();
        o->setProperty ("file", file);
        o->setProperty ("state", state);
        return var (o);
    }
};
}

// "where is each kind of control used": key -> panel names (and the sizes they're drawn at)
struct Usage { StringArray panels; SortedSet<int> sizes; };

void exportCatalog (const File& folder)
{
    folder.createDirectory();
    Catalog cat { folder, {} };
    std::map<String, Usage> knobs, toggles, buttonsLit, faders, vus, lamps, displays, finishes;
    bool anyLed = false, anyReels = false, anyCurve = false, anyPages = false;
    StringArray ledUse, reelsUse, curveUse, pagesUse;
    for (auto& id : specIds())
    {
        const auto* s = specFor (id);
        if (s == nullptr) continue;
        const auto model = s->model;
        auto note = [&] (std::map<String, Usage>& m, const String& key, int size)
        {
            auto& u = m[key];
            u.panels.addIfNotAlreadyThere (model);
            if (size > 0) u.sizes.add (size);
        };
        note (finishes, String ((int) s->finish), 0);
        for (auto& c : s->controls)
            switch (c.kind)
            {
                case Control::knob:    note (knobs, styleName (c.style) + "|" + hex (c.colour), (int) c.w); break;
                case Control::toggle:  note (toggles, String ((int) c.h >= 50 ? 3 : 2), (int) c.h); break;
                case Control::buttons: note (buttonsLit, hex (c.colour), (int) c.h); break;
                case Control::fader:   note (faders, hex (c.colour), (int) c.h); break;
                case Control::vu:      note (vus, hex (c.colour), (int) c.w); break;
                case Control::lamp:    note (lamps, hex (c.colour), (int) c.w); break;
                case Control::display: note (displays, c.style == KnobStyle::silver ? String ("lcd") : hex (c.colour), (int) c.h); break;
                case Control::led:     anyLed = true; ledUse.addIfNotAlreadyThere (model); break;
                case Control::reels:   anyReels = true; reelsUse.addIfNotAlreadyThere (model); break;
                case Control::curve:   anyCurve = true; curveUse.addIfNotAlreadyThere (model); break;
                case Control::pages:   anyPages = true; pagesUse.addIfNotAlreadyThere (model); break;
                default: break;
            }
    }
    auto sizes = [] (const Usage& u, const String& what)
    {
        StringArray s;
        for (int v : u.sizes) s.add (String (v));
        return what + " " + s.joinIntoString (", ") + " (design px)";
    };

    // knobs: every style and cap colour, at 0, 50 and 100 %
    for (auto& [key, u] : knobs)
    {
        const auto style = key.upToFirstOccurrenceOf ("|", false, false), col = key.fromFirstOccurrenceOf ("|", false, false);
        Control c;
        c.kind = Control::knob; c.param = CatalogProcessor::value; c.x = 40; c.y = 40; c.w = 64;
        for (auto st : { KnobStyle::black, KnobStyle::skirt, KnobStyle::silver, KnobStyle::cap, KnobStyle::chicken, KnobStyle::big, KnobStyle::bakelite,
                         KnobStyle::marconi, KnobStyle::studio, KnobStyle::liverig })
            if (styleName (st) == style) c.style = st;
        c.colour = col == "default" ? Colour (0) : Colour::fromString ("ff" + col);
        Array<var> imgs;
        for (float v : { 0.0f, 0.5f, 1.0f })
        {
            const auto name = "knob_" + style + (col == "default" ? String() : "_" + col) + "_" + String (roundToInt (v * 100));
            imgs.add (Catalog::image (cat.render (name, c, 80, 80, [v] (CatalogProcessor& p, lr::Meters&) { p.set (CatalogProcessor::value, v); }),
                                      v == 0.0f ? "min (-140 deg)" : v == 0.5f ? "middle (0 deg)" : "max (+140 deg)"));
        }
        cat.add ("Knobs", "Knob - " + style + (col == "default" ? String() : " - cap " + col), sizes (u, "diameters"), u.panels, imgs,
                 "Rotates through 280 degrees (-140 to +140, 0 = pointing up); stepped controls snap inside that sweep. Rendered here at 64 px design diameter.");
    }

    // toggles: 2 and 3 positions
    for (auto& [key, u] : toggles)
    {
        const int n = key.getIntValue();
        Control c;
        c.kind = Control::toggle; c.param = n == 3 ? CatalogProcessor::three : CatalogProcessor::two;
        c.x = 9; c.y = 8; c.w = 22; c.h = n == 3 ? 56.0f : 40.0f;
        Array<var> imgs;
        for (int i = 0; i < n; ++i)
            imgs.add (Catalog::image (cat.render ("toggle_" + String (n) + "pos_" + String (i), c, 40, (int) c.h + 16,
                                                  [n, i] (CatalogProcessor& p, lr::Meters&) { p.set (n == 3 ? CatalogProcessor::three : CatalogProcessor::two, (float) i / (float) (n - 1)); }),
                                      i == 0 ? "down" : (i == n - 1 ? "up" : "middle")));
        cat.add ("Switches", "Bat-handle toggle - " + String (n) + " positions", sizes (u, "heights"), u.panels, imgs,
                 "Lever down = first choice, up = last. The labels beside it are printed by the panel.");
    }

    // buttons: a row of 3, the first lit, for each lit colour
    for (auto& [col, u] : buttonsLit)
    {
        Control c;
        c.kind = Control::buttons; c.param = CatalogProcessor::three; c.x = 6; c.y = 6; c.w = 180; c.h = 34;
        c.marks = StringArray { "LIT", "OFF", "OFF" };
        c.colour = col == "default" ? Colour (0) : Colour::fromString ("ff" + col);
        Array<var> imgs;
        imgs.add (Catalog::image (cat.render ("buttons_" + (col == "default" ? String ("default") : col), c, 192, 46), "first lit, others off"));
        cat.add ("Buttons", "Push buttons - lit " + col, sizes (u, "heights"), u.panels, imgs,
                 "Rows (or columns) of push buttons, one per choice; the chosen one is lit. Labels are drawn by the app.");
    }

    // faders: cap colours, at bottom, middle, top
    for (auto& [col, u] : faders)
    {
        Control c;
        c.kind = Control::fader; c.param = CatalogProcessor::value; c.x = 10; c.y = 8; c.w = 30; c.h = 200;
        c.colour = col == "default" ? Colour (0) : Colour::fromString ("ff" + col);
        Array<var> imgs;
        for (float v : { 0.0f, 0.5f, 1.0f })
            imgs.add (Catalog::image (cat.render ("fader_" + (col == "default" ? String ("default") : col) + "_" + String (roundToInt (v * 100)), c, 50, 216,
                                                  [v] (CatalogProcessor& p, lr::Meters&) { p.set (CatalogProcessor::value, v); }),
                                      v == 0.0f ? "bottom" : v == 0.5f ? "middle (0 dB line)" : "top"));
        cat.add ("Faders", "Fader - cap line " + col, sizes (u, "lengths"), u.panels, imgs, "Slot, centre line and cap (16 px tall); the cap's coloured line is the panel's colour.");
    }

    // VU meters: needle at -20, 0 and +3 VU
    for (auto& [col, u] : vus)
    {
        Control c;
        c.kind = Control::vu; c.meter = 1; c.x = 10; c.y = 10; c.w = 200; c.h = 130;
        c.colour = col == "default" ? Colour (0) : Colour::fromString ("ff" + col);
        Array<var> imgs;
        for (float db : { -38.0f, -18.0f, -15.0f })
            imgs.add (Catalog::image (cat.render ("vu_" + (col == "default" ? String ("cream") : col) + "_" + String (roundToInt (db + 18)), c, 220, 150,
                                                  [db] (CatalogProcessor&, lr::Meters& m) { m.out = db; }),
                                      db < -30 ? "-20 VU (rest)" : db < -16 ? "0 VU" : "+3 VU"));
        cat.add ("Meters", "VU meter - paper " + (col == "default" ? String ("cream") : col), sizes (u, "widths"), u.panels, imgs,
                 "Face (paper, scale, red zone, VU) and needle are drawn separately: the needle pivots below the face, -42 to +42 degrees.");
    }
    if (anyLed)
    {
        Control c;
        c.kind = Control::led; c.meter = 0; c.x = 6; c.y = 20; c.w = 150; c.h = 14; c.caption = " ";
        Array<var> imgs;
        for (float gr : { 0.0f, 10.0f, 20.0f })
            imgs.add (Catalog::image (cat.render ("led_" + String ((int) gr), c, 162, 40, [gr] (CatalogProcessor&, lr::Meters& m) { m.gr = gr; }),
                                      gr == 0 ? "off" : gr < 15 ? "half" : "full"));
        cat.add ("Meters", "LED meter (16 segments)", "150 x 14 (design px)", ledUse, imgs, "Amber for gain reduction; green/yellow/red for level.");
    }

    // lamps: each colour, on and off
    for (auto& [col, u] : lamps)
    {
        Control c;
        c.kind = Control::lamp; c.x = 20; c.y = 20; c.w = 16;
        c.colour = col == "default" ? Colour (0) : Colour::fromString ("ff" + col);
        Array<var> imgs;
        c.param = -1;
        imgs.add (Catalog::image (cat.render ("lamp_" + (col == "default" ? String ("red") : col) + "_on", c, 40, 40), "on"));
        c.param = CatalogProcessor::two;
        imgs.add (Catalog::image (cat.render ("lamp_" + (col == "default" ? String ("red") : col) + "_off", c, 40, 40), "off"));
        cat.add ("Lamps", "Jewel lamp - " + (col == "default" ? String ("red") : col), sizes (u, "diameters"), u.panels, imgs);
    }

    // readouts
    for (auto& [col, u] : displays)
    {
        Control c;
        c.kind = Control::display; c.param = CatalogProcessor::text; c.x = 6; c.y = 6; c.w = 220; c.h = 40;
        if (col == "lcd") c.style = KnobStyle::silver;
        else c.colour = col == "default" ? Colour (0) : Colour::fromString ("ff" + col);
        Array<var> imgs;
        imgs.add (Catalog::image (cat.render ("display_" + (col == "lcd" ? String ("lcd") : col == "default" ? String ("red") : col), c, 232, 52), "with text (drawn by the app)"));
        cat.add ("Readouts", col == "lcd" ? String ("LCD readout (backlit green)") : "LED readout - " + col, sizes (u, "heights"), u.panels, imgs,
                 "Only the glass/background needs art; the text is the parameter's value, drawn by the app.");
    }

    // the rest: band buttons, curve, reels
    if (anyPages)
    {
        Control c;
        c.kind = Control::pages; c.x = 6; c.y = 6; c.w = 520; c.h = 40;
        c.marks = StringArray { "Low", "2", "3", "4", "5", "6", "High", "HPF", "LPF" };
        Array<var> imgs;
        imgs.add (Catalog::image (cat.render ("pages", c, 532, 52), "first page selected"));
        cat.add ("Buttons", "Band selector (EQ15)", "520 x 40 (design px)", pagesUse, imgs, "Each band's colour as a strip; the selected band lights up in its colour.");
    }
    if (anyCurve)
    {
        Control c;
        c.kind = Control::curve; c.x = 10; c.y = 10; c.w = 600; c.h = 200; c.range = 18.0f;
        for (int i = 0; i < 7; ++i) c.dots.push_back ({ CatalogProcessor::dot0 + i * 2, CatalogProcessor::dot0 + i * 2 + 1 });
        Array<var> imgs;
        imgs.add (Catalog::image (cat.render ("curve", c, 620, 220, [] (CatalogProcessor& p, lr::Meters&)
        {
            static const float g[] = { 0.7f, 0.4f, 0.55f, 0.5f, 0.62f, 0.3f, 0.6f };
            for (int i = 0; i < 7; ++i) { p.set (CatalogProcessor::dot0 + i * 2, 0.08f + 0.14f * (float) i); p.set (CatalogProcessor::dot0 + i * 2 + 1, g[i]); }
        }), "dots spread (no response line here)"));
        cat.add ("Displays", "EQ curve with band dots", "1056 x 196 on EQ15 (design px)", curveUse, imgs, "Grid, filled response and a numbered dot per band (the selected one ringed).");
    }
    if (anyReels)
    {
        Control c;
        c.kind = Control::reels; c.x = 6; c.y = 6; c.w = 520; c.h = 184;
        Array<var> imgs;
        imgs.add (Catalog::image (cat.render ("reels", c, 532, 196), "still (they turn while open)"));
        cat.add ("Displays", "Tape reels", "520 x 184 (design px)", reelsUse, imgs);
    }

    // faceplate finishes, with rack ears and screws
    static const char* finishNames[] = { "painted", "brushed", "wrinkle" };
    for (auto& [key, u] : finishes)
    {
        const int f = key.getIntValue();
        Control none;
        none.kind = Control::text; none.caption = " ";
        Array<var> imgs;
        imgs.add (Catalog::image (cat.render (String ("faceplate_") + finishNames[f], none, 420, 140, nullptr, false, (Finish) f), "with rack ears and screws"));
        cat.add ("Faceplates", String ("Faceplate finish - ") + finishNames[f], "any size (the panel's colour)", u.panels, imgs,
                 "The panel colour comes from each plugin; the finish adds texture (brushed lines or wrinkle dots).");
    }

    auto* root = new DynamicObject();
    root->setProperty ("items", cat.items);
    folder.getChildFile ("catalog.json").replaceWithText (JSON::toString (var (root), false));
}
}
