// LiveRig EQ7 standalone: the device's input through the same 7-band EQ as the VST3 (Eq7Dsp.h) to
// its output, with a response curve you can drag and a knob for every parameter. Builds as an
// Android app (Eq7App.jucer) and for Windows (CMakeLists.txt). Settings are saved as they change,
// in the EQ's own state format (the same bytes the VST3 saves).
#include <juce_audio_utils/juce_audio_utils.h>
#include "../Eq7Dsp.h"

using namespace juce;

namespace colours
{
const Colour bg { 24, 25, 28 }, panel { 34, 36, 40 }, card { 50, 53, 59 }, text { 236, 236, 236 }, dim { 150, 154, 162 },
             grid { 58, 61, 68 }, blue { 47, 169, 224 }, amber { 240, 160, 48 }, dark { 18, 18, 20 };
const Colour band[eq7::numBands] = { Colour (0xffe5484d), Colour (0xfff76b15), Colour (0xffffb224), Colour (0xff46a758),
                                     Colour (0xff00a2c7), Colour (0xff3e63dd), Colour (0xff8e4ec6) };
}

static const char* bandName (int b)
{
    static const char* names[eq7::numBands] = { "Graves", "Banda 2", "Banda 3", "Banda 4", "Banda 5", "Banda 6", "Agudos" };
    return names[b];
}

//==============================================================================
// Parameters shared between the UI and the audio thread, normalised like the VST3's.
struct SharedParams
{
    std::array<std::atomic<float>, eq7::numParams> value;
    std::atomic<int> version { 0 };
    std::atomic<bool> bypass { false };

    SharedParams() { load (eq7::defaults()); }
    void load (const std::array<double, eq7::numParams>& p)
    {
        for (int i = 0; i < eq7::numParams; ++i) value[(size_t) i] = (float) p[(size_t) i];
        ++version;
    }
    void set (int id, double v) { value[(size_t) id] = (float) eq7::clamp01 (v); ++version; }
    double get (int id) const { return value[(size_t) id].load(); }
};

class EqAudio : public AudioIODeviceCallback
{
public:
    explicit EqAudio (SharedParams& p) : params (p) {}

    void audioDeviceAboutToStart (AudioIODevice* d) override
    {
        eq.prepare (d->getCurrentSampleRate());
        rate = d->getCurrentSampleRate();
        seen = -1;
        scratch.setSize (2, jmax (d->getCurrentBufferSizeSamples(), 4096));
    }
    void audioDeviceStopped() override {}

    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n,
                                           const AudioIODeviceCallbackContext&) override
    {
        if (const int v = params.version.load(); v != seen)
        {
            for (int i = 0; i < eq7::numParams; ++i) eq.setParam (i, params.get (i));
            seen = v;
        }
        n = jmin (n, scratch.getNumSamples());
        // a mono input feeds both sides
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* src = numIn > ch && in[ch] != nullptr ? in[ch] : (numIn > 0 ? in[0] : nullptr);
            if (src != nullptr) FloatVectorOperations::copy (scratch.getWritePointer (ch), src, n);
            else scratch.clear (ch, 0, n);
        }
        if (! params.bypass)
            eq.process (scratch.getArrayOfWritePointers(), 2, n);
        float peak = 0.0f;
        for (int ch = 0; ch < numOut; ++ch)
            if (out[ch] != nullptr)
            {
                FloatVectorOperations::copy (out[ch], scratch.getReadPointer (jmin (ch, 1)), n);
                peak = jmax (peak, FloatVectorOperations::findMaximum (out[ch], n), -FloatVectorOperations::findMinimum (out[ch], n));
            }
        if (peak > level.load()) level = peak;
    }

    std::atomic<float> level { 0.0f };
    double rate = 48000.0;

private:
    SharedParams& params;
    eq7::Processor eq;
    AudioBuffer<float> scratch;
    int seen = -1;
};

//==============================================================================
// The response curve: drag a band's point (frequency and gain), wheel on it for Q.
class CurveView : public Component
{
public:
    CurveView (SharedParams& p, std::function<void()> changed) : params (p), onChange (std::move (changed)) {}

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (colours::dark);
        g.fillRoundedRectangle (r, 8.0f);
        plot = r.reduced (34.0f, 14.0f);

        g.setFont (FontOptions (11.0f));
        for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
        {
            const float x = xOf (f);
            g.setColour (colours::grid);
            g.drawVerticalLine (roundToInt (x), plot.getY(), plot.getBottom());
            g.setColour (colours::dim);
            g.drawText (f >= 1000.0 ? String (f / 1000.0) + "k" : String ((int) f), Rectangle<float> (x - 20.0f, plot.getBottom(), 40.0f, 14.0f), Justification::centred);
        }
        for (double db : { -18.0, -12.0, -6.0, 0.0, 6.0, 12.0, 18.0 })
        {
            const float y = yOf (db);
            g.setColour (db == 0.0 ? colours::dim.withAlpha (0.6f) : colours::grid);
            g.drawHorizontalLine (roundToInt (y), plot.getX(), plot.getRight());
            g.setColour (colours::dim);
            g.drawText ((db > 0 ? "+" : "") + String ((int) db), Rectangle<float> (r.getX(), y - 7.0f, 30.0f, 14.0f), Justification::centredRight);
        }

        // the curve, from a processor holding the current settings
        eq7::Processor shape;
        shape.prepare (48000.0);
        for (int i = 0; i < eq7::numParams; ++i) shape.setParam (i, params.get (i));
        Path curve;
        for (float x = plot.getX(); x <= plot.getRight(); x += 2.0f)
        {
            const double f = eq7::minFreq * std::pow (eq7::maxFreq / eq7::minFreq, (x - plot.getX()) / plot.getWidth());
            const float y = yOf (jlimit (-20.0, 20.0, shape.responseDb (f)));
            if (x == plot.getX()) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
        }
        Path fill (curve);
        fill.lineTo (plot.getRight(), yOf (0.0));
        fill.lineTo (plot.getX(), yOf (0.0));
        fill.closeSubPath();
        g.setColour (colours::blue.withAlpha (params.bypass ? 0.05f : 0.15f));
        g.fillPath (fill);
        g.setColour (params.bypass ? colours::dim : colours::blue);
        g.strokePath (curve, PathStrokeType (2.5f));

        for (int b = 0; b < eq7::numBands; ++b)
        {
            const auto c = pointOf (b);
            g.setColour (colours::band[b].withAlpha (b == dragging || b == hover ? 1.0f : 0.85f));
            g.fillEllipse (Rectangle<float> (20.0f, 20.0f).withCentre (c));
            g.setColour (Colours::white);
            g.setFont (FontOptions (11.0f, Font::bold));
            g.drawText (String (b + 1), Rectangle<float> (20.0f, 20.0f).withCentre (c), Justification::centred);
        }
    }

    void mouseMove (const MouseEvent& e) override { const int h = bandAt (e.position); if (h != hover) { hover = h; repaint(); } }
    void mouseExit (const MouseEvent&) override { hover = -1; repaint(); }
    void mouseDown (const MouseEvent& e) override { dragging = bandAt (e.position); }
    void mouseUp (const MouseEvent&) override { dragging = -1; repaint(); }
    void mouseDrag (const MouseEvent& e) override
    {
        if (dragging < 0) return;
        const double f = eq7::minFreq * std::pow (eq7::maxFreq / eq7::minFreq, jlimit (0.0f, 1.0f, (e.position.x - plot.getX()) / plot.getWidth()));
        const double db = jlimit (-eq7::maxGain, eq7::maxGain, (double) jmap (e.position.y, plot.getBottom(), plot.getY(), -20.0f, 20.0f));
        params.set (eq7::freqParam (dragging), eq7::freqToNorm (f));
        params.set (eq7::gainParam (dragging), eq7::gainToNorm (db));
        onChange();
    }
    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (const int b = bandAt (e.position); b >= 0) { params.set (eq7::gainParam (b), eq7::gainToNorm (0.0)); onChange(); }
    }
    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        if (const int b = bandAt (e.position); b >= 0)
        {
            params.set (eq7::qParam (b), params.get (eq7::qParam (b)) + (w.deltaY > 0 ? 0.03 : -0.03));
            onChange();
        }
    }

private:
    float xOf (double f) const { return plot.getX() + plot.getWidth() * (float) (std::log (f / eq7::minFreq) / std::log (eq7::maxFreq / eq7::minFreq)); }
    float yOf (double db) const { return jmap ((float) db, -20.0f, 20.0f, plot.getBottom(), plot.getY()); }
    Point<float> pointOf (int b) const
    {
        return { xOf (eq7::freqFromNorm (params.get (eq7::freqParam (b)))), yOf (eq7::gainFromNorm (params.get (eq7::gainParam (b)))) };
    }
    int bandAt (Point<float> p) const
    {
        for (int b = eq7::numBands; --b >= 0;)
            if (pointOf (b).getDistanceFrom (p) < 16.0f) return b;
        return -1;
    }

    SharedParams& params;
    std::function<void()> onChange;
    Rectangle<float> plot;
    int hover = -1, dragging = -1;
};

//==============================================================================
class MainView : public Component, private Timer
{
public:
    MainView() : audio (params), curve (params, [this] { changed (true); })
    {
        stateFile = File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("LiveRig EQ7").getChildFile ("state.eq7");
        {
            MemoryBlock data;
            eq7::Processor p;
            if (stateFile.loadFileAsData (data) && p.load ((const uint8_t*) data.getData(), (int) data.getSize()))
                params.load (p.all());
        }

        addAndMakeVisible (curve);
        for (int b = 0; b < eq7::numBands; ++b)
            for (int k = 0; k < 3; ++k)
            {
                auto& s = knobs[b][k];
                s.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
                s.setTextBoxStyle (Slider::TextBoxBelow, false, 70, 18);
                s.setRange (0.0, 1.0);
                s.setColour (Slider::rotarySliderFillColourId, colours::band[b]);
                s.setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
                const int id = b * 3 + k;
                s.textFromValueFunction = [id] (double n) { return valueText (id, n); };
                s.valueFromTextFunction = [id] (const String& t) { return valueFromText (id, t); };
                s.onValueChange = [this, id, &s] { if (! updating) { params.set (id, s.getValue()); changed (false); } };
                s.setDoubleClickReturnValue (true, eq7::defaults()[(size_t) id]);
                addAndMakeVisible (s);
            }
        output.setSliderStyle (Slider::LinearVertical);
        output.setTextBoxStyle (Slider::TextBoxBelow, false, 70, 18);
        output.setRange (0.0, 1.0);
        output.setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        output.textFromValueFunction = [] (double n) { return valueText (eq7::outputParam, n); };
        output.valueFromTextFunction = [] (const String& t) { return valueFromText (eq7::outputParam, t); };
        output.onValueChange = [this] { if (! updating) { params.set (eq7::outputParam, output.getValue()); changed (false); } };
        output.setDoubleClickReturnValue (true, eq7::outToNorm (0.0));
        addAndMakeVisible (output);

        for (auto* b : { &audioBtn, &bypassBtn, &resetBtn })
            addAndMakeVisible (b);
        bypassBtn.setClickingTogglesState (true);
        bypassBtn.setColour (TextButton::buttonOnColourId, colours::amber.darker (0.3f));
        bypassBtn.onClick = [this] { params.bypass = bypassBtn.getToggleState(); curve.repaint(); };
        resetBtn.onClick = [this] { params.load (eq7::defaults()); changed (true); };
        audioBtn.onClick = [this] { showAudioSettings(); };

        syncKnobs();
        devices.initialiseWithDefaultDevices (2, 2);
        devices.addAudioCallback (&audio);
        startTimerHz (30);
    }

    ~MainView() override
    {
        save();
        devices.removeAudioCallback (&audio);
    }

    void save()
    {
        eq7::Processor p;
        for (int i = 0; i < eq7::numParams; ++i) p.setParam (i, params.get (i));
        uint8_t buf[eq7::Processor::stateSize];
        p.save (buf);
        stateFile.getParentDirectory().createDirectory();
        stateFile.replaceWithData (buf, sizeof (buf));
    }

    void reopenAudio() { devices.initialiseWithDefaultDevices (2, 2); }

    void loadDemo()
    {
        auto p = eq7::defaults();
        p[(size_t) eq7::gainParam (0)] = eq7::gainToNorm (3.0);
        p[(size_t) eq7::gainParam (2)] = eq7::gainToNorm (-4.5);
        p[(size_t) eq7::qParam (2)] = eq7::qToNorm (2.0);
        p[(size_t) eq7::gainParam (4)] = eq7::gainToNorm (5.0);
        p[(size_t) eq7::qParam (4)] = eq7::qToNorm (1.4);
        p[(size_t) eq7::gainParam (6)] = eq7::gainToNorm (4.0);
        params.load (p);
        changed (true);
    }

    void paint (Graphics& g) override
    {
        g.fillAll (colours::bg);
        g.setColour (colours::panel);
        g.fillRect (getLocalBounds().removeFromTop (52));
        g.setColour (colours::blue);
        g.setFont (FontOptions (22.0f, Font::bold));
        g.drawText ("LIVERIG", 16, 0, 120, 52, Justification::centredLeft);
        g.setColour (colours::text);
        g.drawText ("EQ7", 122, 0, 60, 52, Justification::centredLeft);
        g.setColour (colours::dim);
        g.setFont (FontOptions (12.0f));
        String device = "Sem áudio";
        if (auto* d = devices.getCurrentAudioDevice())
            device = d->getName() + "  |  " + String (d->getCurrentSampleRate() / 1000.0, 1) + " kHz  |  " + String (d->getCurrentBufferSizeSamples()) + " smp";
        g.drawText (device, 190, 0, getWidth() - 190 - 330, 52, Justification::centredLeft, true);

        for (int b = 0; b < eq7::numBands; ++b)
        {
            auto col = bandColumn (b);
            g.setColour (colours::card);
            g.fillRoundedRectangle (col.toFloat(), 8.0f);
            g.setColour (colours::band[b]);
            g.fillRoundedRectangle (col.removeFromTop (6).toFloat(), 3.0f);
            g.setColour (colours::text);
            g.setFont (FontOptions (14.0f, Font::bold));
            g.drawText (String::fromUTF8 (bandName (b)), col.removeFromTop (24), Justification::centred);
            g.setColour (colours::dim);
            g.setFont (FontOptions (11.0f));
            auto labels = col;
            const int h = labels.getHeight() / 3;
            for (const char* l : { "FREQ", eq7::kindOf (b) == eq7::Kind::peak ? "GANHO" : "GANHO", eq7::kindOf (b) == eq7::Kind::peak ? "Q" : "INCLINAÇÃO" })
                g.drawText (String::fromUTF8 (l), labels.removeFromTop (h).removeFromTop (14), Justification::centred);
        }
        auto o = outputColumn();
        g.setColour (colours::card);
        g.fillRoundedRectangle (o.toFloat(), 8.0f);
        g.setColour (colours::text);
        g.setFont (FontOptions (14.0f, Font::bold));
        g.drawText (String::fromUTF8 ("Saída"), o.removeFromTop (30), Justification::centred);

        // output meter beside the fader
        auto m = outputColumn().withTrimmedTop (36).withTrimmedBottom (30).removeFromRight (14).reduced (2, 0);
        g.setColour (colours::dark);
        g.fillRect (m);
        const float lvl = jlimit (0.0f, 1.0f, (Decibels::gainToDecibels (meter, -60.0f) + 60.0f) / 60.0f);
        g.setColour (meter >= 0.99f ? Colour (0xffff3b30) : colours::blue);
        g.fillRect (m.withTop (m.getBottom() - roundToInt (lvl * (float) m.getHeight())));
    }

    void resized() override
    {
        auto top = getLocalBounds().removeFromTop (52).reduced (12, 10);
        audioBtn.setBounds (top.removeFromRight (90));
        top.removeFromRight (8);
        resetBtn.setBounds (top.removeFromRight (90));
        top.removeFromRight (8);
        bypassBtn.setBounds (top.removeFromRight (100));

        auto r = getLocalBounds().withTrimmedTop (52).reduced (12);
        curve.setBounds (r.removeFromTop (jmax (180, r.getHeight() * 42 / 100)));
        r.removeFromTop (12);
        controls = r;
        for (int b = 0; b < eq7::numBands; ++b)
        {
            auto col = bandColumn (b).withTrimmedTop (30).reduced (4);
            const int h = col.getHeight() / 3;
            for (int k = 0; k < 3; ++k)
                knobs[b][k].setBounds (col.removeFromTop (h).withTrimmedTop (14));
        }
        output.setBounds (outputColumn().withTrimmedTop (30).reduced (8, 6).withTrimmedRight (14));
    }

private:
    static String valueText (int id, double n)
    {
        const int kind = id % 3;
        if (id == eq7::outputParam) return String (eq7::outFromNorm (n), 1) + " dB";
        if (kind == 0) { const double hz = eq7::freqFromNorm (n); return hz >= 1000.0 ? String (hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " kHz" : String (roundToInt (hz)) + " Hz"; }
        if (kind == 1) { const double db = eq7::gainFromNorm (n); return (db > 0.05 ? "+" : "") + String (db, 1) + " dB"; }
        return String (eq7::qFromNorm (n), 2);
    }
    static double valueFromText (int id, const String& t)
    {
        const double v = t.retainCharacters ("0123456789.,-+").replace (",", ".").getDoubleValue();
        const int kind = id % 3;
        if (id == eq7::outputParam) return eq7::clamp01 (eq7::outToNorm (v));
        if (kind == 0) return eq7::clamp01 (eq7::freqToNorm (t.containsIgnoreCase ("k") ? v * 1000.0 : v));
        if (kind == 1) return eq7::clamp01 (eq7::gainToNorm (v));
        return eq7::clamp01 (eq7::qToNorm (v));
    }

    Rectangle<int> bandColumn (int b) const
    {
        const int w = (controls.getWidth() - 110 - 8 * eq7::numBands) / eq7::numBands;
        return { controls.getX() + b * (w + 8), controls.getY(), w, controls.getHeight() };
    }
    Rectangle<int> outputColumn() const { return controls.withLeft (controls.getRight() - 110); }

    void syncKnobs()
    {
        updating = true;
        for (int b = 0; b < eq7::numBands; ++b)
            for (int k = 0; k < 3; ++k)
                knobs[b][k].setValue (params.get (b * 3 + k), dontSendNotification);
        output.setValue (params.get (eq7::outputParam), dontSendNotification);
        updating = false;
    }

    void changed (bool fromCurve)
    {
        if (fromCurve) syncKnobs();
        curve.repaint();
        dirty = true;
    }

    void timerCallback() override
    {
        const float l = audio.level.exchange (0.0f);
        meter = jmax (l, meter * 0.85f);
        repaint (outputColumn());
        if (dirty && ++saveCountdown > 30)   // save about a second after the last change
        {
            save();
            dirty = false;
            saveCountdown = 0;
        }
    }

    void showAudioSettings()
    {
        auto* selector = new AudioDeviceSelectorComponent (devices, 0, 2, 0, 2, false, false, true, false);
        selector->setSize (520, 420);
        DialogWindow::LaunchOptions o;
        o.content.setOwned (selector);
        o.dialogTitle = String::fromUTF8 ("Áudio");
        o.dialogBackgroundColour = colours::panel;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.launchAsync();
    }

    SharedParams params;
    AudioDeviceManager devices;
    EqAudio audio;
    CurveView curve;
    Slider knobs[eq7::numBands][3];
    Slider output;
    TextButton audioBtn { String::fromUTF8 ("Áudio") }, bypassBtn { "Bypass" }, resetBtn { "Zerar" };
    Rectangle<int> controls;
    File stateFile;
    float meter = 0.0f;
    bool updating = false, dirty = false;
    int saveCountdown = 0;
};

//==============================================================================
class Eq7Application : public JUCEApplication
{
public:
    const String getApplicationName() override { return "LiveRig EQ7"; }
    const String getApplicationVersion() override { return "1.0.0"; }

    void initialise (const String& commandLine) override
    {
        auto& lf = LookAndFeel::getDefaultLookAndFeel();
        lf.setColour (ResizableWindow::backgroundColourId, colours::bg);
        lf.setColour (TextButton::buttonColourId, Colour (74, 78, 86));
        lf.setColour (Slider::textBoxTextColourId, colours::text);
        lf.setColour (Slider::rotarySliderOutlineColourId, colours::dark);
        lf.setColour (Slider::trackColourId, colours::blue);
        Font::setDefaultMinimumHorizontalScaleFactor (1.0f);

        window = std::make_unique<Window>();
        // --shot <png>: render the window to a picture and quit (documentation, checks)
        if (const auto args = StringArray::fromTokens (commandLine, true); args.contains ("--shot"))
        {
            const File out (args[args.indexOf ("--shot") + 1].unquoted());
            if (args.contains ("--demo"))   // an example curve for pictures
                window->view->loadDemo();
            Timer::callAfterDelay (1500, [this, out]
            {
                auto img = window->view->createComponentSnapshot (window->view->getLocalBounds(), true, 1.0f);
                out.deleteFile();
                if (auto stream = out.createOutputStream()) PNGImageFormat().writeImageToStream (img, *stream);
                systemRequestedQuit();
            });
        }
       #if JUCE_ANDROID
        RuntimePermissions::request (RuntimePermissions::recordAudio, [this] (bool granted)
        {
            if (granted && window != nullptr) window->view->reopenAudio();
        });
       #endif
    }

    void suspended() override { if (window != nullptr) window->view->save(); }
    void shutdown() override { window.reset(); }
    void systemRequestedQuit() override { quit(); }

private:
    struct Window : public DocumentWindow
    {
        Window() : DocumentWindow ("LiveRig EQ7", colours::bg, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            view = new MainView();
            setContentOwned (view, false);
            setResizable (true, false);
            centreWithSize (1180, 720);
           #if JUCE_ANDROID
            setFullScreen (true);
           #endif
            setVisible (true);
        }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
        MainView* view = nullptr;
    };
    std::unique_ptr<Window> window;
};

START_JUCE_APPLICATION (Eq7Application)
