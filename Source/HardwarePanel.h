#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace lr { struct Meters; }

// Front panels for LiveRig's analog-style plugins, drawn from scratch with vectors: a faceplate (painted,
// brushed or wrinkle finish, rack ears), knobs of several period styles with printed scales, bat-handle
// toggles, push-button rows, VU and LED meters, jewel lamps and tape reels. Each plugin's panel is a
// declarative Spec (see HardwareSpecs.cpp); the editor binds every control to a plugin parameter.
namespace hw
{
// The app's global control style (the same palette as the main UI): every built-in plugin draws its knobs,
// keys, switches and faders with it, whatever its faceplate looks like.
namespace ui
{
    inline const juce::Colour accent   { 0xff2fa9e0 };   // Palette::blue
    inline const juce::Colour accentDim{ 0xff1d7fa8 };
    inline const juce::Colour text     { 0xffececec };   // Palette::text
    inline const juce::Colour dim      { 0xff969aa2 };   // Palette::dim
    inline const juce::Colour surface  { 0xff32353a };
    inline const juce::Colour surface2 { 0xff3e4148 };
    inline const juce::Colour well     { 0xff111214 };
    inline const juce::Colour border   { 0xff141518 };   // Palette::border
    constexpr float radius = 5.0f;
    constexpr float captionSize = 10.0f;
}
// knob families (the LiveRig knob designs): black = knurled, skirt = black with silver skirt, silver = machined,
// big = with chrome ring, cap = console cap; marconi, studio and liverig caps take the control's colour
// the hardware sets: console = the console strip's caps (colour picks silver, red, green, teal or black), opto and
// chrome = the opto leveler, fet / fetSmall = the FET limiter's dials, limiter / handle = the 670, bar = the mastering
// vari-mu. The same names pick those sets' switches, keys, meters and lamps (Control::style)
// module = the 500-series rack module set (every analog emulation): a striped tick ring, a dark cap (light = silver,
// colour = a coloured cap), cream-lit keys, a bezelled VU (light = the round one)
enum class KnobStyle { black, skirt, silver, cap, chicken, big, bakelite, marconi, studio, liverig,
                       console, opto, chrome, fet, fetSmall, limiter, handle, bar, module };
// lines: fine horizontal stripes of face and face2 (brushed metal, black); grain: near-vertical ones (ivory)
enum class Finish { painted, brushed, wrinkle, lines, grain };

struct Control
{
    // rta: a spectrum of the plugin's output (curve with light: one behind the response); grplot: gain reduction over time
    enum Kind { knob, toggle, buttons, vu, led, lamp, text, section, reels, fader, curve, pages, display, rta, grplot, runAction } kind = knob;
    int param = -1;
    float x = 0, y = 0, w = 0, h = 0;      // knob: centre and diameter (w); everything else: top-left and size
    juce::String caption;                   // printed above a knob or switch, or the text of a text item, or an action button's label
    juce::String action;                    // action: the id passed to Spec::onAction when clicked
    std::vector<float> fixedDotX;           // curve: 0..1 positions for dots whose frequency is fixed (x param -1)
    KnobStyle style = KnobStyle::black;
    juce::Colour colour { 0 };              // cap, lamp, lit button or text colour (0 = the panel's ink)
    juce::Colour colour2 { 0 };             // fader: a second cap line colour (lines alternate)
    bool light = false;                     // knob: a light cap, so the pointer is dark; fet keys: labels on the left;
                                            // console key: the fast-attack bar
    juce::StringArray marks;                // knob scale labels, switch/button labels, or a meter's mode per choice
    int meter = 0;                          // vu/led without a param: 0 gain reduction, 1 output, 2 input
    float textSize = 12.0f;
    float range = 18.0f;                                // curve: +- dB shown
    std::vector<std::pair<int, int>> dots;              // curve: (frequency param, gain param) per band, draggable
    std::vector<int> dotQs;                             // curve: optional Q param per band (wheel / Shift-drag)
    // one set of controls for many bands: per page (see Kind::pages), the param (-1 = hidden), scale and caption
    std::vector<int> pageParams;
    std::vector<juce::StringArray> pageMarks;
    juce::StringArray pageCaptions;
    // on a page whose pageSwitch param is on, these instead (-1 = hidden): EQ15's band 1 / 7 as a high- / low-pass
    std::vector<int> pageSwitch, pageAlt;
    std::vector<juce::StringArray> pageAltMarks;
    juce::StringArray pageAltCaptions;
    bool hidden = false;
    // grplot: the threshold drawn on the input's scale (from plotFloor dB to 0), and a second setting: the knee as a band
    // round it (Comp), or the range as a depth on the reduction's scale (Gate, plotRange); their values from the texts
    int plotThreshold = -1, plotExtra = -1;
    bool plotRange = false;
    float plotFloor = -60.0f;
    double hz = 0.0;                        // fader: its band's centre frequency -- the spectrum is drawn behind the
                                            // faders, and the loudest band's fader glows red (ringing out a system)
};

// a frequency response for a curve: the plugin's normalised parameters and frequencies in, dB out
using Response = std::function<void (const std::vector<float>& params, const std::vector<double>& hz, std::vector<double>& db)>;

struct Spec
{
    juce::String model, subtitle;
    int w = 900, h = 240;
    juce::Colour face, ink;
    Finish finish = Finish::painted;
    bool ears = true;                       // 19" rack ears with screws
    juce::Point<float> title { 0, 0 };      // where the model name goes (0,0 = top left)
    float titleSize = 22.0f;
    juce::Colour titleInk { 0 };            // the model name's colour (0 = ink)
    juce::Colour face2 { 0 };               // a diagonal gradient from face to face2 (0 = face shaded top to bottom)
    juce::Colour lip { 0 };                 // a lip along the top edge
    bool handles = false;                   // white rack handles at the sides
    std::vector<juce::Point<float>> screws; // chrome screws on the face
    juce::Colour face3 { 0 };               // with face2: a gradient across, face -> face2 (middle) -> face3
    bool moduleFrame = false;               // a 500-series module: the dark frame round the face, "x" screws
    std::vector<Control> controls;
    Response response;
    // a button that does something in the plugin's own UI (the action control's id, and the processor)
    std::function<void (juce::AudioProcessor&, const juce::String&)> onAction;
    bool bare = false;                      // just the controls on a transparent background (the control catalog)
    // a panel that lays itself out for the window's shape and size (LiveRig's own plugins): given the editor's size,
    // the spec to draw. Without it, the fixed design is fitted into the window
    std::function<Spec (int width, int height)> layout;
};

// the panel of a built-in plugin ("OptoLeveler", "Fet76"...), or nullptr
const Spec* specFor (const juce::String& id);

juce::AudioProcessorEditor* createEditor (juce::AudioProcessor&, const Spec&, const lr::Meters*);

// every spec's id ("OptoLeveler", "EQ15"...)
juce::StringArray specIds();

// the control catalog: every control alone in its states (PNG, 4x) and catalog.json (--render-controls)
void exportCatalog (const juce::File& folder);

// the panel at a width, for the plugin cards and the picker preview
juce::Image render (juce::AudioProcessor&, const Spec&, const lr::Meters*, int width);
}
