// Loads LiveRig's plugins through JUCE's VST3 host (the code LiveRig uses) and checks what each one
// does: EQ7 (band boost, high-pass at 24 and 48 dB/oct, state), GEQ31 (one band), Comp (gain
// reduction at a known level) and Gate (closed, open, keyed by its sidechain).
//   usage: Eq7HostTest <folder with the .vst3 bundles>
//          Eq7HostTest <bundle.vst3> --xml        prints the plugin-list entry
#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>
#include <cstdio>

using namespace juce;

static int failures = 0;
static void check (bool ok, const String& what)
{
    std::printf ("%s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    failures += ok ? 0 : 1;
}

static VST3PluginFormat format;

static std::unique_ptr<AudioPluginInstance> load (const File& bundle, int mainChannels, bool withSidechain, PluginDescription* descOut = nullptr)
{
    OwnedArray<PluginDescription> found;
    format.findAllTypesForFile (found, bundle.getFullPathName());
    if (found.isEmpty())
        return nullptr;
    if (descOut != nullptr) *descOut = *found[0];
    String err;
    auto p = format.createInstanceFromDescription (*found[0], 48000.0, 512, err);
    if (p == nullptr)
        return nullptr;
    const auto set = mainChannels == 1 ? AudioChannelSet::mono() : AudioChannelSet::stereo();
    AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (set);
    if (p->getBusCount (true) > 1)
        layout.inputBuses.add (withSidechain ? AudioChannelSet::stereo() : AudioChannelSet::disabled());
    layout.outputBuses.add (set);
    if (! p->setBusesLayout (layout))
        return nullptr;
    p->prepareToPlay (48000.0, 512);
    return p;
}

static AudioProcessorParameter* param (AudioPluginInstance& p, const String& name)
{
    for (auto* prm : p.getParameters())
        if (prm->getName (64) == name) return prm;
    std::printf ("      (no parameter \"%s\")\n", name.toRawUTF8());
    return nullptr;
}

static void set (AudioPluginInstance& p, const String& name, double normalised)
{
    if (auto* prm = param (p, name)) prm->setValueNotifyingHost ((float) normalised);
}

// output RMS in dBFS of a sine (amplitude in dBFS) on the main input and, optionally, another on the sidechain
static double run (AudioPluginInstance& p, double freq, double mainDb, double sideDb = -999.0)
{
    const int main = p.getMainBusNumInputChannels(), total = p.getTotalNumInputChannels();
    const int block = 512, blocks = 60;
    AudioBuffer<float> buf (jmax (total, p.getTotalNumOutputChannels()), block);
    MidiBuffer midi;
    double sum = 0;
    int count = 0;
    p.reset();
    for (int b = 0; b < blocks; ++b)
    {
        buf.clear();
        for (int i = 0; i < block; ++i)
        {
            const float s = (float) std::sin (2.0 * MathConstants<double>::pi * freq * (b * block + i) / 48000.0);
            for (int ch = 0; ch < main; ++ch) buf.setSample (ch, i, s * (float) Decibels::decibelsToGain (mainDb, -998.0));
            for (int ch = main; ch < total; ++ch) buf.setSample (ch, i, s * (float) Decibels::decibelsToGain (sideDb, -998.0));
        }
        p.processBlock (buf, midi);
        if (b >= blocks / 2)
            for (int i = 0; i < block; ++i, ++count) sum += buf.getSample (0, i) * buf.getSample (0, i);
    }
    return 10.0 * std::log10 (sum / count + 1e-30);
}

// gain in dB of the plugin at a frequency (a -12 dBFS sine)
static double gainAt (AudioPluginInstance& p, double freq) { return run (p, freq, -12.0) - (-12.0 - 3.0103); }

static void testEq7 (const File& b)
{
    std::printf ("-- LiveRig EQ7\n");
    for (int channels : { 2, 1 })
    {
        auto p = load (b, channels, false);
        check (p != nullptr, "loads (" + String (channels) + " ch)");
        if (p == nullptr) return;
        check (p->getParameters().size() == 28, "28 parameters (" + String (p->getParameters().size()) + ")");
        check (std::abs (gainAt (*p, 1000.0)) < 0.1, "flat by default");
        set (*p, "B4 Gain", (12.0 + 18.0) / 36.0);
        check (std::abs (gainAt (*p, 1000.0) - 12.0) < 0.3, "+12 dB band at 1 kHz: " + String (gainAt (*p, 1000.0), 2));
        set (*p, "B4 Gain", 0.5);
        set (*p, "HPF On", 1.0);
        set (*p, "HPF Freq", std::log (1000.0 / 20.0) / std::log (100.0));
        set (*p, "HPF Slope", 1.0 / 3.0);
        const double at100_24 = gainAt (*p, 125.0), at10k = gainAt (*p, 10000.0), atCut = gainAt (*p, 1000.0);
        check (std::abs (at10k) < 0.5, "HPF 1 kHz: flat at 10 kHz (" + String (at10k, 2) + ")");
        check (std::abs (atCut + 3.0) < 0.6, "HPF 1 kHz: -3 dB at the cutoff (" + String (atCut, 2) + ")");
        check (std::abs (at100_24 + 72.0) < 4.0, "HPF 24 dB/oct: about -72 dB three octaves down (" + String (at100_24, 1) + ")");
        set (*p, "HPF Slope", 1.0);
        const double at250_48 = gainAt (*p, 250.0);
        check (std::abs (at250_48 + 96.0) < 5.0, "HPF 48 dB/oct: about -96 dB two octaves down (" + String (at250_48, 1) + ")");
        MemoryBlock state;
        p->getStateInformation (state);
        auto q = load (b, channels, false);
        q->setStateInformation (state.getData(), (int) state.getSize());
        check (std::abs (gainAt (*q, 250.0) - at250_48) < 1.0, "state restores the filter");
    }
}

static void testGeq (const File& b)
{
    std::printf ("-- LiveRig GEQ31\n");
    auto p = load (b, 2, false);
    check (p != nullptr, "loads");
    if (p == nullptr) return;
    check (p->getParameters().size() == 33, "33 parameters (" + String (p->getParameters().size()) + ")");
    check (std::abs (gainAt (*p, 1000.0)) < 0.1, "flat by default");
    set (*p, "1kHz", (6.0 + 12.0) / 24.0);
    check (std::abs (gainAt (*p, 1000.0) - 6.0) < 0.4, "1 kHz band +6 dB: " + String (gainAt (*p, 1000.0), 2));
    check (std::abs (gainAt (*p, 250.0)) < 0.3, "other bands flat at 250 Hz: " + String (gainAt (*p, 250.0), 2));
}

static void testComp (const File& b)
{
    std::printf ("-- LiveRig Comp\n");
    auto p = load (b, 2, false);
    check (p != nullptr, "loads");
    if (p == nullptr) return;
    check (p->getParameters().size() == 9, "9 parameters");
    set (*p, "Threshold", (-20.0 + 60.0) / 60.0);
    set (*p, "Ratio", std::log (4.0) / std::log (20.0));
    set (*p, "Knee", 0.0);
    set (*p, "Attack", std::log (1.0 / 0.1) / std::log (1000.0));
    set (*p, "Release", std::log (50.0 / 10.0) / std::log (200.0));
    const double below = gainAt (*p, 1000.0);   // -12 dBFS sine peaks at -12: 8 dB over -20 -> 6 dB reduction
    check (std::abs (below + 6.0) < 1.0, "-12 dBFS at -20 dB / 4:1: about -6 dB (" + String (below, 2) + ")");
    const double quiet = run (*p, 1000.0, -30.0) - (-30.0 - 3.0103);
    check (std::abs (quiet) < 0.2, "below threshold untouched (" + String (quiet, 2) + ")");
    auto s = load (b, 2, true);
    set (*s, "Threshold", (-20.0 + 60.0) / 60.0);
    set (*s, "Ratio", std::log (4.0) / std::log (20.0));
    set (*s, "Knee", 0.0);
    set (*s, "Sidechain", 1.0);
    const double keyed = run (*s, 1000.0, -30.0, -12.0) - (-30.0 - 3.0103);
    check (keyed < -4.0, "a loud sidechain compresses a quiet input (" + String (keyed, 2) + ")");
}

static void testGate (const File& b)
{
    std::printf ("-- LiveRig Gate\n");
    auto p = load (b, 2, true);
    check (p != nullptr, "loads with a sidechain");
    if (p == nullptr) return;
    check (p->getParameters().size() == 9, "9 parameters");
    const double closed = run (*p, 1000.0, -60.0);
    check (closed < -100.0, "-60 dBFS under a -40 dB threshold: closed (" + String (closed, 1) + " dBFS)");
    const double open = run (*p, 1000.0, -10.0) - (-10.0 - 3.0103);
    check (std::abs (open) < 0.3, "-10 dBFS: open (" + String (open, 2) + " dB)");
    set (*p, "Key Source", 1.0);
    const double keyed = run (*p, 1000.0, -60.0, -10.0) - (-60.0 - 3.0103);
    check (std::abs (keyed) < 0.5, "external key opens it for a quiet input (" + String (keyed, 2) + " dB)");
    const double unkeyed = run (*p, 1000.0, -10.0, -999.0);
    check (unkeyed < -100.0, "external key silent: closed even for a loud input (" + String (unkeyed, 1) + " dBFS)");
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI init;
    if (argc < 2)
    {
        std::printf ("usage: Eq7HostTest <folder with the .vst3 bundles> | <bundle.vst3> --xml\n");
        return 2;
    }
    const File target (String::fromUTF8 (argv[1]));
    if (argc > 2 && String (argv[2]) == "--xml")   // the plugin-list entry, for scripted sessions
    {
        PluginDescription d;
        if (load (target, 2, false, &d) == nullptr) return 1;
        std::printf ("%s\n", d.createXml()->toString (XmlElement::TextFormat().singleLine().withoutHeader()).toRawUTF8());
        return 0;
    }
    testEq7 (target.getChildFile ("LiveRig EQ7.vst3"));
    testGeq (target.getChildFile ("LiveRig GEQ31.vst3"));
    testComp (target.getChildFile ("LiveRig Comp.vst3"));
    testGate (target.getChildFile ("LiveRig Gate.vst3"));
    std::printf ("%s\n", failures == 0 ? "ALL PASSED" : "FAILED");
    return failures == 0 ? 0 : 1;
}
