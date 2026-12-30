#include "BuiltinPlugins.h"
#include "../plugins/eq7/Eq7Plugin.h"
#include "../plugins/geq31/Geq31Dsp.h"
#include "../plugins/comp/CompDsp.h"
#include "../plugins/gate/GateDsp.h"
#include "../plugins/defeedback/DefeedbackDsp.h"
#include "../plugins/denoise/DenoiseDsp.h"
#include "../plugins/magicmaster/MagicMasterDsp.h"
#include "../plugins/magicdrums/MagicDrumsDsp.h"
#include "HardwarePanel.h"

using namespace juce;

namespace
{
// what a DSP class may offer: meters for its panel, a fixed latency
template <class T, class = void> struct HasMeters : std::false_type {};
template <class T> struct HasMeters<T, std::void_t<decltype (std::declval<T&>().meters)>> : std::true_type {};
template <class T, class = void> struct HasLatency : std::false_type {};
template <class T> struct HasLatency<T, std::void_t<decltype (std::declval<const T&>().latencySamples())>> : std::true_type {};
template <class T, class = void> struct HasAutoGain : std::false_type {};
template <class T> struct HasAutoGain<T, std::void_t<decltype (std::declval<T&>().onAutoGain)>> : std::true_type {};
template <class T, class = void> struct HasAutoFreq : std::false_type {};
template <class T> struct HasAutoFreq<T, std::void_t<decltype (std::declval<T&>().onAutoFreq)>> : std::true_type {};

// One plugin parameter, described and shown by the DSP class itself.
template <class Dsp>
class BuiltinParameter : public AudioPluginInstance::HostedParameter
{
public:
    BuiltinParameter (int paramId, std::atomic<int>& changed) : id (paramId), info (Dsp::info (paramId)), version (changed)
    {
        value = (float) info.defaultValue;
    }

    float getValue() const override { return value; }
    void setValue (float v) override
    {
        value = jlimit (0.0f, 1.0f, v);
        ++version;
    }
    float getDefaultValue() const override { return (float) info.defaultValue; }
    String getName (int maximumLength) const override { return String (info.name).substring (0, maximumLength); }
    String getLabel() const override { return info.units; }
    int getNumSteps() const override { return info.steps > 0 ? info.steps + 1 : AudioProcessor::getDefaultNumParameterSteps(); }
    bool isDiscrete() const override { return info.steps > 0; }
    String getText (float v, int) const override { return String (Dsp::toText (id, v)); }
    float getValueForText (const String& text) const override
    {
        // choices by their text ("Interno", "On"...), anything else by its number
        if (info.steps > 0)
            for (int i = 0; i <= info.steps; ++i)
                if (text.trim().equalsIgnoreCase (String (Dsp::toText (id, (double) i / info.steps))))
                    return (float) i / (float) info.steps;
        return (float) Dsp::fromText (id, text.retainCharacters ("0123456789.,-+").replace (",", ".").getDoubleValue());
    }
    String getParameterID() const override { return String (id); }

private:
    int id;
    lr::ParamInfo info;
    std::atomic<int>& version;
    std::atomic<float> value { 0.0f };
};

struct HasBuiltinMeters { virtual ~HasBuiltinMeters() = default; virtual const lr::Meters* meters() const = 0; };

template <class Dsp>
class BuiltinInstance : public AudioPluginInstance, public HasBuiltinMeters
{
public:
    BuiltinInstance (const PluginDescription& d, const hw::Spec* panel = nullptr) : AudioPluginInstance (buses()), desc (d), spec (panel)
    {
        for (int i = 0; i < Dsp::numParams; ++i)
        {
            auto p = std::make_unique<BuiltinParameter<Dsp>> (i, version);
            params[(size_t) i] = p.get();
            addHostedParameter (std::move (p));
        }
        if constexpr (HasAutoGain<Dsp>::value)
            dsp.onAutoGain = [this, alive = alive] (int id, float value)
            {
                MessageManager::callAsync ([this, alive, id, value]
                {
                    if (*alive && id >= 0 && id < Dsp::numParams)
                        params[(size_t) id]->setValueNotifyingHost (value);
                });
            };
        if constexpr (HasAutoFreq<Dsp>::value)
            dsp.onAutoFreq = [this, alive = alive] (float value)
            {
                MessageManager::callAsync ([this, alive, value]
                {
                    if (*alive) params[(size_t) Dsp::freq]->setValueNotifyingHost (value);
                });
            };
    }

    static BusesProperties buses()
    {
        auto b = BusesProperties().withInput ("Input", AudioChannelSet::stereo(), true).withOutput ("Output", AudioChannelSet::stereo(), true);
        if (Dsp::hasSidechain)
            b = b.withInput ("Sidechain", AudioChannelSet::stereo(), false);
        return b;
    }

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto main = l.getMainInputChannelSet();
        if (main != l.getMainOutputChannelSet() || (main != AudioChannelSet::mono() && main != AudioChannelSet::stereo()))
            return false;
        if (l.inputBuses.size() > 1)
        {
            const auto side = l.inputBuses[1];
            return side.isDisabled() || side == AudioChannelSet::mono() || side == AudioChannelSet::stereo();
        }
        return true;
    }

    void prepareToPlay (double rate, int block) override
    {
        dsp.prepare (rate, block);
        applyAll();
        if constexpr (HasLatency<Dsp>::value)
            setLatencySamples (dsp.latencySamples());
    }
    void releaseResources() override {}
    void reset() override { dsp.reset(); }
    ~BuiltinInstance() override { *alive = false; }

    void processBlock (AudioBuffer<float>& buffer, MidiBuffer&) override
    {
        if (const int v = version.load(); v != seen)
        {
            applyAll (v);
            // a setting that moves the latency (Denoise's retro grace): the host hears of it from the message thread
            if constexpr (HasLatency<Dsp>::value)
                if (const int l = dsp.latencySamples(); l != getLatencySamples() && l != latencyPosted)
                {
                    latencyPosted = l;
                    MessageManager::callAsync ([this, alive = alive, l] { if (*alive) setLatencySamples (l); });
                }
        }
        const int main = getMainBusNumInputChannels();
        const int side = getTotalNumInputChannels() - main;
        float* io[2] = { buffer.getWritePointer (0), main > 1 ? buffer.getWritePointer (1) : nullptr };
        const float* key[2] = { side > 0 ? buffer.getReadPointer (main) : nullptr, side > 1 ? buffer.getReadPointer (main + 1) : nullptr };
        dsp.process (io, main, side > 0 ? key : nullptr, side, buffer.getNumSamples());
    }

    // the same state format as the VST3 build: tag, version 1, the parameters as floats
    void getStateInformation (MemoryBlock& out) override
    {
        MemoryOutputStream m (out, false);
        m.write (Dsp::stateTag, 4);
        m.writeInt ((int) lr::StateVersion<Dsp>::value);
        for (auto* p : params) m.writeFloat (p->getValue());
    }
    void setStateInformation (const void* data, int size) override
    {
        MemoryInputStream m (data, (size_t) size, false);
        char tag[4] {};
        if (size < 8 || m.read (tag, 4) != 4 || std::memcmp (tag, Dsp::stateTag, 4) != 0)
            return;
        const auto from = (uint32_t) m.readInt();
        for (int i = 0; i < Dsp::numParams && ! m.isExhausted(); ++i)
            params[(size_t) i]->setValue ((float) lr::loadedValue<Dsp> (i, m.readFloat(), from));
    }

    void fillInPluginDescription (PluginDescription& d) const override { d = desc; }
    const String getName() const override { return desc.name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    // the analog-style units have their own panel; the others use LiveRig's generic controls
    bool hasEditor() const override { return spec != nullptr; }
    AudioProcessorEditor* createEditor() override { return spec != nullptr ? hw::createEditor (*this, *spec, meters()) : nullptr; }
    const lr::Meters* meters() const override
    {
        if constexpr (HasMeters<Dsp>::value) return &dsp.meters;
        else return nullptr;
    }
    const hw::Spec* panel() const { return spec; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const String getProgramName (int) override { return {}; }
    void changeProgramName (int, const String&) override {}

private:
    void applyAll (int v = -1)
    {
        seen = v < 0 ? version.load() : v;
        for (int i = 0; i < Dsp::numParams; ++i)
            dsp.setParam (i, params[(size_t) i]->getValue());
    }

    PluginDescription desc;
    const hw::Spec* spec = nullptr;
    Dsp dsp;
    std::array<BuiltinParameter<Dsp>*, Dsp::numParams> params {};
    std::atomic<int> version { 0 };
    int seen = -1, latencyPosted = -1;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);   // for the latency posted to the message thread
};

struct Entry
{
    const char* id; const char* name; const char* category;
    std::function<std::unique_ptr<AudioPluginInstance> (const PluginDescription&)> make;
    std::function<Image (int width)> still = nullptr;   // the panel, for units that have one
};

// a built-in plugin with a drawn panel: its DSP, its panel (by id) and a still of that panel
template <class Dsp>
Entry analog (const char* id, const char* name, const char* category)
{
    return { id, name, category,
             [id] (const PluginDescription& d) { return std::make_unique<BuiltinInstance<Dsp>> (d, hw::specFor (id)); },
             [id] (int width)
             {
                 const auto* spec = hw::specFor (id);
                 if (spec == nullptr) return Image();
                 if (width <= 0) width = spec->h > spec->w ? 420 : 720;   // sharp on a phone's card, not a memory hog
                 BuiltinInstance<Dsp> p (PluginDescription {}, spec);
                 return hw::render (p, *spec, nullptr, width);
             } };
}

const std::vector<Entry>& entries()
{
    static const std::vector<Entry> list = {
        // LiveRig's own four, now with their panels too
        analog<Eq15Vst> ("EQ7", "LiveRig EQ15", "EQ"),
        analog<Geq31> ("GEQ31", "LiveRig GEQ31", "EQ"),
        analog<Comp> ("Comp", "LiveRig Comp", "Dynamics"),
        analog<Gate> ("Gate", "LiveRig Gate", "Dynamics"),
        analog<Defeedback> ("DeFeedback", "LiveRig DeFeedback", "Dynamics"),
        analog<Denoise> ("Denoise", "LiveRig Denoise", "Fx|Restoration"),
        analog<MagicMaster> ("MagicMaster", "Magic Master", "EQ"),
        analog<MagicDrums> ("MagicDrums", "Magic Drums", "Dynamics"),
    };
    return list;
}

PluginDescription describe (const Entry& e)
{
    PluginDescription d;
    d.name = e.name;
    d.descriptiveName = e.name;
    d.pluginFormatName = LiveRigPluginFormat::formatName;
    d.category = e.category;
    d.manufacturerName = "LiveRig";
    d.version = "1.1.0";
    d.fileOrIdentifier = String (LiveRigPluginFormat::formatName) + ":" + e.id;
    d.uniqueId = d.deprecatedUid = d.fileOrIdentifier.hashCode();
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    d.isInstrument = false;
    return d;
}
}

void LiveRigPluginFormat::addTypes (KnownPluginList& list)
{
    StringArray keep;
    for (const auto& e : entries())
    {
        const auto d = describe (e);
        keep.add (d.fileOrIdentifier);
        for (const auto& old : list.getTypes())   // keep one entry each, up to date
            if (old.fileOrIdentifier == d.fileOrIdentifier)
                list.removeType (old);
        list.addType (d);
    }
    // a type this build no longer has (an analog emulation removed, say) must not linger in plugins.xml
    for (const auto& old : list.getTypes())
        if (old.pluginFormatName == formatName && ! keep.contains (old.fileOrIdentifier))
            list.removeType (old);
}

void LiveRigPluginFormat::findAllTypesForFile (OwnedArray<PluginDescription>& results, const String& identifier)
{
    for (const auto& e : entries())
        if (describe (e).fileOrIdentifier == identifier)
            results.add (new PluginDescription (describe (e)));
}

void LiveRigPluginFormat::createPluginInstance (const PluginDescription& d, double rate, int block, PluginCreationCallback callback)
{
    for (const auto& e : entries())
        if (describe (e).fileOrIdentifier == d.fileOrIdentifier)
        {
            auto p = e.make (describe (e));
            p->setRateAndBufferSizeDetails (rate, block);
            callback (std::move (p), {});
            return;
        }
    callback (nullptr, "LiveRig plugin not found: " + d.fileOrIdentifier);
}

Image LiveRigPluginFormat::still (const PluginDescription& d, int width)
{
    for (const auto& e : entries())
        if (describe (e).fileOrIdentifier == d.fileOrIdentifier)
            return e.still != nullptr ? e.still (width) : Image();
    return {};
}


// DeFeedback's behaviour, as the original's tests check it: a growing howl over music is cut while the music stays put,
// a harmonic-rich tone gets no notch, and a closed mic-to-speaker loop that runs away without it stays bounded with it
void testDefeedback (const std::function<void (bool, const String&)>& check, String& report)
{
    static constexpr double fs = 48000.0;
    static constexpr int block = 64;
    auto goertzelDb = [] (const std::vector<float>& x, size_t from, double hz)
    {
        const double w = 2.0 * MathConstants<double>::pi * hz / fs, c = 2.0 * std::cos (w);
        double s1 = 0.0, s2 = 0.0;
        for (size_t i = from; i < x.size(); ++i) { const double s0 = x[i] + c * s1 - s2; s2 = s1; s1 = s0; }
        const double n = (double) (x.size() - from);
        return 10.0 * std::log10 ((s1 * s1 + s2 * s2 - c * s1 * s2) / (n * n) + 1e-30);
    };
    auto run = [&] (Defeedback& d, std::vector<float>& x)
    {
        for (size_t i = 0; i + block <= x.size(); i += block)
        {
            float* io[1] = { x.data() + i };
            d.process (io, 1, nullptr, 0, block);
        }
    };
    auto chord = [] (size_t i)
    {
        double v = 0.0;
        for (double f0 : { 196.0, 246.94, 293.66 })
            for (int k = 1; k <= 4; ++k)
                v += 0.05 / k * std::sin (2.0 * MathConstants<double>::pi * f0 * k * (double) i / fs);
        return v;
    };

    { // 1. a howl at 2.5 kHz growing 6 dB a second from -40 dBFS, over a chord with harmonics
        const size_t n = (size_t) (fs * 5.0);
        std::vector<float> in (n), out (n);
        for (size_t i = 0; i < n; ++i)
        {
            const double t = (double) i / fs, howl = 0.01 * std::pow (10.0, jmin (t * 6.0, 30.0) / 20.0);
            in[i] = (float) (chord (i) + howl * std::sin (2.0 * MathConstants<double>::pi * 2500.0 * t));
        }
        out = in;
        Defeedback d;
        d.prepare (fs, block);
        run (d, out);
        const size_t tail = n - (size_t) (fs * 0.5);
        const double cut = goertzelDb (in, tail, 2500.0) - goertzelDb (out, tail, 2500.0);
        double worst = 0.0;
        for (double f : { 196.0, 246.94, 293.66, 392.0, 587.32 })
            worst = jmax (worst, std::abs (goertzelDb (in, tail, f) - goertzelDb (out, tail, f)));
        check (cut >= 12.0 && worst <= 1.0, "DeFeedback: howl over music cut " + String (cut, 1) + " dB (>= 12), music within "
                                              + String (worst, 2) + " dB (<= 1), " + String (d.activeNotches()) + " notch(es)");
    }
    { // 2. a harmonic-rich tone (sawtooth, 220 Hz) alone: music, so no notch
        const size_t n = (size_t) (fs * 4.0);
        std::vector<float> x (n);
        for (size_t i = 0; i < n; ++i)
        {
            double v = 0.0;
            for (int k = 1; k <= 12; ++k) v += 0.3 / k * std::sin (2.0 * MathConstants<double>::pi * 220.0 * k * (double) i / fs);
            x[i] = (float) v;
        }
        Defeedback d;
        d.prepare (fs, block);
        run (d, x);
        check (d.activeNotches() == 0, "DeFeedback: harmonic-rich tone, " + String (d.activeNotches()) + " notches (0)");
    }
    { // 3. a closed loop: mic = voice + room (10 ms, resonant at 1.8 kHz, loop gain 1.3) of what the speaker plays
        auto loop = [&] (bool suppress)
        {
            const size_t n = (size_t) (fs * 8.0);
            const int delay = 480;
            std::vector<float> speaker (n + (size_t) delay, 0.0f), mic (block);
            const double w0 = 2.0 * MathConstants<double>::pi * 1800.0 / fs, alpha = std::sin (w0) / (2.0 * 8.0), a0 = 1.0 + alpha;
            const double b0 = alpha / a0, b2 = -alpha / a0, a1 = -2.0 * std::cos (w0) / a0, a2 = (1.0 - alpha) / a0;
            double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            Defeedback d;
            d.prepare (fs, block);
            Random noise (7);
            double tailPower = 0.0;
            for (size_t i = 0; i + block <= n; i += block)
            {
                for (int j = 0; j < block; ++j)
                {
                    const double back = speaker[i + (size_t) j];   // what the speaker played 10 ms ago, through the room
                    const double y = b0 * back + b2 * x2 - a1 * y1 - a2 * y2;
                    x2 = x1; x1 = back; y2 = y1; y1 = y;
                    mic[(size_t) j] = (float) std::tanh (1.3 * y + (noise.nextFloat() * 2.0f - 1.0f) * 0.003);
                }
                float* io[1] = { mic.data() };
                if (suppress) d.process (io, 1, nullptr, 0, block);
                for (int j = 0; j < block; ++j)
                {
                    speaker[i + (size_t) j + (size_t) delay] = mic[(size_t) j];
                    if (i + (size_t) j >= n - (size_t) fs) tailPower += (double) mic[(size_t) j] * mic[(size_t) j];
                }
            }
            return std::make_pair (10.0 * std::log10 (tailPower / fs + 1e-30), d.activeNotches());
        };
        const auto [open, none] = loop (false);
        const auto [closed, used] = loop (true);
        ignoreUnused (none);
        check (open > -12.0 && closed < open - 20.0, "DeFeedback: closed loop (gain 1.3) " + String (open, 1) + " dBFS without, "
                                                     + String (closed, 1) + " dBFS with it, " + String (used) + " notch(es)");
    }
}

int LiveRigPluginFormat::selfTest (const File& folder)
{
    folder.createDirectory();
    String report;
    int failures = 0;
    auto check = [&] (bool ok, const String& what)
    {
        report << (ok ? "  ok    " : "  FAIL  ") << what << newLine;
        if (! ok) ++failures;
    };
    LiveRigPluginFormat format;
    Random rng (42);
    for (const auto& e : entries())
    {
        const auto d = describe (e);
        report << d.name << "  (" << d.fileOrIdentifier << ", " << d.category << ")" << newLine;
        std::unique_ptr<AudioPluginInstance> p, q;
        format.createPluginInstance (d, 48000.0, 256, [&] (std::unique_ptr<AudioPluginInstance> i, const String&) { p = std::move (i); });
        format.createPluginInstance (d, 48000.0, 256, [&] (std::unique_ptr<AudioPluginInstance> i, const String&) { q = std::move (i); });
        check (p != nullptr && q != nullptr, "created through the format");
        if (p == nullptr || q == nullptr) continue;

        // audio, stereo and mono
        for (const int channels : { 2, 1 })
        {
            AudioProcessor::BusesLayout layout;
            const auto set = channels == 2 ? AudioChannelSet::stereo() : AudioChannelSet::mono();
            layout.inputBuses.add (set);
            layout.outputBuses.add (set);
            if (p->getBusCount (true) > 1) layout.inputBuses.add (AudioChannelSet::disabled());
            const bool layoutOk = p->setBusesLayout (layout);
            p->prepareToPlay (48000.0, 256);
            AudioBuffer<float> buf (jmax (channels, p->getTotalNumInputChannels()), 256);
            MidiBuffer midi;
            bool finite = true;
            float peak = 0.0f;
            for (int block = 0; block < 188; ++block)
            {
                buf.clear();
                for (int ch = 0; ch < channels; ++ch)
                    for (int i = 0; i < 256; ++i)
                        buf.setSample (ch, i, (rng.nextFloat() * 2.0f - 1.0f) * 0.25f);
                p->processBlock (buf, midi);
                for (int ch = 0; ch < channels; ++ch)
                    for (int i = 0; i < 256; ++i)
                    {
                        const float v = buf.getSample (ch, i);
                        if (! std::isfinite (v)) finite = false;
                        peak = jmax (peak, std::abs (v));
                    }
            }
            p->releaseResources();
            check (layoutOk && finite && peak < 8.0f, String (channels == 2 ? "stereo" : "mono") + ": 1 s of noise, finite, peak "
                                                          + String (Decibels::gainToDecibels (peak), 1) + " dBFS");
        }

        // parameters: names, texts and choices read back
        auto& ps = p->getParameters();
        bool texts = true;
        String bad;
        for (auto* prm : ps)
        {
            if (prm->getName (64).isEmpty()) { texts = false; bad = "a parameter without a name"; }
            if (prm->isDiscrete())
                for (int i = 0; i < prm->getNumSteps(); ++i)
                {
                    const float v = (float) i / (float) jmax (1, prm->getNumSteps() - 1);
                    if (std::abs (prm->getValueForText (prm->getText (v, 64)) - v) > 1e-4f) { texts = false; bad = prm->getName (64) + " \"" + prm->getText (v, 64) + "\""; }
                }
        }
        check (texts, String (ps.size()) + " parameters with names; every choice reads back from its text" + (texts ? String() : " (" + bad + ")"));

        // editor (at the default settings) and still
        if (p->hasEditor())
        {
            const double t0 = Time::getMillisecondCounterHiRes();
            std::unique_ptr<AudioProcessorEditor> ed (p->createEditorIfNeeded());
            check (ed != nullptr && ed->getWidth() > 200 && ed->getHeight() > 100, "panel " + String (ed ? ed->getWidth() : 0) + " x " + String (ed ? ed->getHeight() : 0));
            if (ed != nullptr)
            {
                const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
                report << "  info  opened and drawn in " << String (Time::getMillisecondCounterHiRes() - t0, 1) << " ms" << newLine;
                // a repaint at a phone's size and density, once the faceplate is cached (what a knob turn costs)
                {
                    ed->setSize (1005, 600);
                    ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);   // builds the cached faceplate
                    const double r0 = Time::getMillisecondCounterHiRes();
                    for (int i = 0; i < 20; ++i) ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
                    report << "  info  repaint at tablet size, 2x: " << String ((Time::getMillisecondCounterHiRes() - r0) / 20.0, 1) << " ms" << newLine;
                }
                // touch screens: the panel lays itself out again and fills the window
                for (auto [w, h, shape] : { std::tuple<int, int, const char*> { 873, 349, "phone" }, { 1005, 600, "tablet" } })
                {
                    ed->setSize (w, h);
                    const auto shot = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
                    const auto f = folder.getChildFile (String (e.id) + "_" + shape + ".png");
                    f.deleteFile();
                    if (auto out = f.createOutputStream()) PNGImageFormat().writeImageToStream (shot, *out);
                    check (ed->getWidth() == w && ed->getHeight() == h, String ("fills a touch screen (") + shape + ")");
                }
                ed->setSize (img.getWidth(), img.getHeight());
                const auto file = folder.getChildFile (String (e.id) + ".png");
                file.deleteFile();
                if (auto out = file.createOutputStream()) PNGImageFormat().writeImageToStream (img, *out);
                // and at 2x pixel density (a high-density screen): the printing must stay sharp
                const auto img2 = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
                check (img2.getWidth() == ed->getWidth() * 2, "panel at 2x density " + String (img2.getWidth()) + " x " + String (img2.getHeight()));
                const auto file2 = folder.getChildFile (String (e.id) + "@2x.png");
                file2.deleteFile();
                if (auto out = file2.createOutputStream()) PNGImageFormat().writeImageToStream (img2, *out);
                ed->setSize (ed->getWidth() / 2, ed->getHeight() / 2);   // the phone: half size keeps working
                check (ed->getWidth() > 0, "resizes to half (" + String (ed->getWidth()) + " x " + String (ed->getHeight()) + ")");
            }
            // closed and opened again: the plugin forgot the old editor and makes its panel again
            ed.reset();
            const bool forgot = p->getActiveEditor() == nullptr;
            std::unique_ptr<AudioProcessorEditor> again (p->createEditorIfNeeded());
            check (forgot && again != nullptr && dynamic_cast<GenericAudioProcessorEditor*> (again.get()) == nullptr && again->getWidth() > 200,
                   "reopens with its panel (not the slider view)");
            again.reset();
            const auto still = LiveRigPluginFormat::still (d);
            check (still.isValid() && (still.getHeight() > still.getWidth() ? still.getWidth() == 420 : still.getWidth() == 720), "card still (whole panel, 420 tall / 720 wide) " + String (still.getWidth()) + " x " + String (still.getHeight()));
        }
        // state: random settings survive a save and load into another instance
        for (auto* prm : ps)
            prm->setValue (prm->isDiscrete() ? (float) rng.nextInt (prm->getNumSteps()) / (float) jmax (1, prm->getNumSteps() - 1) : rng.nextFloat());
        MemoryBlock state;
        p->getStateInformation (state);
        q->setStateInformation (state.getData(), (int) state.getSize());
        bool same = true;
        for (int i = 0; i < ps.size(); ++i)
            if (std::abs (ps[i]->getValue() - q->getParameters()[i]->getValue()) > 1e-6f) same = false;
        check (same, "state round trip (" + String ((int) state.getSize()) + " bytes)");

        report << newLine;
    }
    report << (failures == 0 ? "PASS" : "FAIL") << ": " << failures << " failure(s)" << newLine;
    // GEQ31 went from +-12 to +-30 dB: a session saved before (state version 1) keeps each band's value in dB
    {
        report << "LiveRig GEQ31 old sessions" << newLine;
        PluginDescription d;
        for (const auto& e : entries()) if (String (e.id) == "GEQ31") d = describe (e);
        std::unique_ptr<AudioPluginInstance> g;
        format.createPluginInstance (d, 48000.0, 256, [&] (std::unique_ptr<AudioPluginInstance> i, const String&) { g = std::move (i); });
        if (g != nullptr)
        {
            MemoryBlock old;
            {
                MemoryOutputStream m (old, false);
                m.write ("GQ31", 4);
                m.writeInt (1);
                m.writeFloat (0.75f);   // band 1 at +6 dB on the old +-12 scale
                m.writeFloat (0.0f);    // band 2 at -12 dB
            }
            g->setStateInformation (old.getData(), (int) old.getSize());
            const auto t1 = g->getParameters()[0]->getText (g->getParameters()[0]->getValue(), 32);
            const auto t2 = g->getParameters()[1]->getText (g->getParameters()[1]->getValue(), 32);
            check (t1 == "+6.0 dB" && t2 == "-12.0 dB", "a version 1 session reads back as " + t1 + " and " + t2 + " (+6.0 / -12.0 dB)");
            MemoryBlock now;
            g->getStateInformation (now);
            g->setStateInformation (now.getData(), (int) now.getSize());
            check (g->getParameters()[0]->getText (g->getParameters()[0]->getValue(), 32) == "+6.0 dB", "saved again as version 2, unchanged");
        }
        else check (false, "GEQ31 created");
    }
    // EQ15: band 1 as a high-pass and band 15 as a low-pass, at their own frequencies and slopes
    {
        report << "LiveRig EQ15 cut bands" << newLine;
        eq15::Processor q;
        q.prepare (48000.0);
        q.setParam (eq15::lowTypeParam, 1.0);
        q.setParam (eq15::freqParam (0), eq15::freqToNorm (200.0));
        q.setParam (eq15::lowCutSlopeParam, 1.0 / 3.0);   // 24 dB/oct
        q.setParam (eq15::highTypeParam, 1.0);
        q.setParam (eq15::freqParam (eq15::numBands - 1), eq15::freqToNorm (2000.0));
        q.setParam (eq15::highCutSlopeParam, 1.0);        // 48 dB/oct
        const double at200 = q.responseDb (200.0), at50 = q.responseDb (50.0), at630 = q.responseDb (632.0), at8k = q.responseDb (8000.0);
        check (std::abs (at200 + 3.0) < 0.6 && std::abs (at50 + 48.0) < 3.0 && std::abs (at630) < 1.0 && at8k < -90.0,
               "HPF 200 Hz 24 dB/oct: " + String (at200, 1) + " dB at 200 Hz, " + String (at50, 1) + " at 50 Hz; LPF 2 kHz 48 dB/oct: "
               + String (at8k, 1) + " at 8 kHz; " + String (at630, 2) + " dB between");
        // and the audio path follows the curve: a 50 Hz tone through it comes out about 48 dB down
        std::vector<float> tone (256 * 188);   // whole blocks
        for (size_t i = 0; i < tone.size(); ++i) tone[i] = (float) std::sin (2.0 * MathConstants<double>::pi * 50.0 * (double) i / 48000.0);
        for (size_t i = 0; i + 256 <= tone.size(); i += 256) { float* io[1] = { tone.data() + i }; q.process (io, 1, 256); }
        float peak = 0.0f;
        for (size_t i = tone.size() / 2; i < tone.size(); ++i) peak = jmax (peak, std::abs (tone[i]));
        check (std::abs (Decibels::gainToDecibels (peak) + 48.0f) < 3.0f, "a 50 Hz tone through it: " + String (Decibels::gainToDecibels (peak), 1) + " dB");
    }
    // LiveRig Denoise: the dry path comes out exactly at the reported latency (48 and 44.1 kHz), noise loses a lot with
    // the gate off, and the gate silences what isn't voice
    {
        report << "LiveRig Denoise behaviour" << newLine;
        for (const double fs : { 48000.0, 44100.0 })
        {
            Denoise d;
            d.prepare (fs, 256);
            d.setParam (Denoise::threshold, 0.0);   // no gate
            d.setParam (Denoise::mix, 0.0);         // dry only
            std::vector<float> x (256 * 40, 0.0f);
            x[1000] = 1.0f;
            for (size_t i = 0; i + 256 <= x.size(); i += 256) { float* io[1] = { x.data() + i }; d.process (io, 1, nullptr, 0, 256); }
            size_t peakAt = 0;
            for (size_t i = 0; i < x.size(); ++i) if (std::abs (x[i]) > std::abs (x[peakAt])) peakAt = i;
            const int delay = (int) peakAt - 1000, reported = d.latencySamples();
            check (std::abs (delay - reported) <= 2 && std::abs (x[peakAt]) > 0.5f,
                   "at " + String (fs / 1000.0, 1) + " kHz the dry path is delayed " + String (delay) + " samples, reported " + String (reported));
        }
        auto noiseThrough = [] (double thresholdPct)
        {
            Denoise d;
            d.prepare (48000.0, 256);
            d.setParam (Denoise::threshold, thresholdPct / 99.0);
            Random rng (3);
            double inPow = 0.0, outPow = 0.0;
            std::vector<float> x (256);
            for (int b = 0; b < 375; ++b)   // 2 s
            {
                for (auto& v : x) v = (rng.nextFloat() * 2.0f - 1.0f) * 0.1f;
                const bool tail = b >= 188;   // the second second, once it has settled
                if (tail) for (auto v : x) inPow += (double) v * v;
                float* io[1] = { x.data() };
                d.process (io, 1, nullptr, 0, 256);
                if (tail) for (auto v : x) outPow += (double) v * v;
            }
            return 10.0 * std::log10 ((outPow + 1e-20) / (inPow + 1e-20));
        };
        const double noGate = noiseThrough (0.0), gated = noiseThrough (50.0);
        check (noGate < -10.0, "white noise, gate off: " + String (noGate, 1) + " dB (<= -10)");
        check (gated < -50.0, "white noise, VAD threshold 50 %: " + String (gated, 1) + " dB (silenced, <= -50)");
    }
    report << "LiveRig DeFeedback behaviour" << newLine;
    testDefeedback (check, report);
    folder.getChildFile ("report.txt").replaceWithText (report);
    return failures;
}

StringArray LiveRigPluginFormat::identifiers()
{
    StringArray ids;
    for (const auto& e : entries())
        ids.add (describe (e).fileOrIdentifier);
    return ids;
}

lr::Meters* builtinMeters (AudioProcessor* p)
{
    if (auto* m = dynamic_cast<HasBuiltinMeters*> (p)) return const_cast<lr::Meters*> (m->meters());
    return nullptr;
}
