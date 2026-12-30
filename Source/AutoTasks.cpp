// Command-line automation, run on the message thread step by step:
//   --stress <config>      staged load test on a given audio device, CSV report
//   --capture-stills       open every plugin once so its still is captured
#include "Rack.h"
#include "RemoteLink.h"
#include "Overlay.h"
#include <set>

using namespace juce;

double processMemoryMB();     // ScreenGrab.cpp
double processCpuSeconds();

static constexpr int stressSlots = 10;   // plugins per track in the stress test (it measures 10 x N)

static double now() { return Time::getMillisecondCounterHiRes() / 1000.0; }

//==============================================================================
// Config file, one key=value per line:
//   type=ASIO  device=Realtek ASIO  buffer=128  rate=48000
//   stages=8,16,32,64,128  seconds=20  plugins=CLA-2A Mono;C6 Mono;...  out=C:\...\report.csv
void MainComponent::runStress (const File& configFile)
{
    struct State
    {
        StringPairArray cfg;
        Array<int> stages;
        Array<PluginDescription> chain;
        File out, log;
        int stage = 0, phase = 0, seconds = 20, ins = 0, outs = 0, fails = 0, samples = 0, xrun0 = 0;
        int slots = stressSlots;   // plugins per track (config slots=N, 1..stressSlots)
        double stageStart = 0, loadSecs = 0, cpu0 = 0, wall0 = 0, dspSum = 0, dspMax = 0;
        bool stageStarted = false;
    };
    auto st = std::make_shared<State>();
    for (auto line : StringArray::fromLines (configFile.loadFileAsString()))
        if (line.contains ("="))
            st->cfg.set (line.upToFirstOccurrenceOf ("=", false, false).trim(), line.fromFirstOccurrenceOf ("=", false, false).trim());
    for (auto s : StringArray::fromTokens (st->cfg["stages"], ",", {}))
        st->stages.add (jlimit (1, kChannelCapacity, s.getIntValue()));
    st->seconds = jmax (3, st->cfg["seconds"].getIntValue());
    if (st->cfg["slots"].isNotEmpty())
        st->slots = jlimit (1, stressSlots, st->cfg["slots"].getIntValue());
    st->out = File (st->cfg["out"]);
    st->log = st->out.withFileExtension ("log");
    st->out.deleteFile();
    st->log.deleteFile();
    skipAutosave = true;

    auto log = [st] (const String& s) { st->log.appendText (Time::getCurrentTime().toString (false, true, true, true) + "  " + s + "\n"); };

    runner.start ([this, st, log]() -> int
    {
        auto* dev = engine.deviceManager.getCurrentAudioDevice();
        auto finish = [this, log] (const String& why)
        {
            log ("finished: " + why);
            JUCEApplication::getInstance()->systemRequestedQuit();
            return -1;
        };

        if (st->phase == 0)   // device + empty session + plugin list
        {
            engine.deviceManager.setCurrentAudioDeviceType (st->cfg["type"], true);
            AudioDeviceManager::AudioDeviceSetup s;
            engine.deviceManager.getAudioDeviceSetup (s);
            s.inputDeviceName = s.outputDeviceName = st->cfg["device"];
            s.bufferSize = st->cfg["buffer"].getIntValue();
            s.sampleRate = st->cfg["rate"].getDoubleValue();
            s.useDefaultInputChannels = s.useDefaultOutputChannels = true;
            const auto err = engine.deviceManager.setAudioDeviceSetup (s, true);
            dev = engine.deviceManager.getCurrentAudioDevice();
            if (dev == nullptr)
                return finish ("could not open " + st->cfg["device"] + ": " + err);
            st->ins = dev->getActiveInputChannels().countNumberOfSetBits();
            st->outs = dev->getActiveOutputChannels().countNumberOfSetBits();
            log ("device: " + dev->getTypeName() + " / " + dev->getName() + "  " + String (dev->getCurrentSampleRate()) + " Hz, buffer "
                 + String (dev->getCurrentBufferSizeSamples()) + ", in " + String (st->ins) + ", out " + String (st->outs)
                 + ", latency in/out " + String (dev->getInputLatencyInSamples()) + "/" + String (dev->getOutputLatencyInSamples())
                 + (err.isNotEmpty() ? "  (" + err + ")" : String()));

            for (auto name : StringArray::fromTokens (st->cfg["plugins"], ";", {}))
            {
                bool found = false;
                for (auto& d : engine.knownPlugins.getTypes())
                    if (d.name == name.trim()) { st->chain.add (d); found = true; break; }
                log ((found ? "chain: " : "MISSING: ") + name);
            }
            // plugins=none measures the host alone: tracks routed, no plugins
            if ((st->chain.isEmpty() && st->cfg["plugins"] != "none") || st->ins == 0 || st->outs == 0)
                return finish ("nothing to run");

            rack.closeAllEditors();
            StringArray errors;
            engine.loadRig (XmlElement ("LIVERIG"), errors);
            tracksChanged();
            st->out.replaceWithText ("tracks,plugins,load_failures,load_seconds,dsp_avg_pct,dsp_max_pct,xruns,process_cpu_pct_of_machine,"
                                     "process_cpu_cores,private_mem_mb,buffer,sample_rate\n");
            st->phase = 1;
            return 2000;
        }

        if (st->phase == 1)   // grow to the stage's track count, one track (10 plugins) per step
        {
            const int target = st->stages[st->stage];
            if (! st->stageStarted)
            {
                st->stageStarted = true;
                st->stageStart = now();
                log ("stage " + String (st->stage + 1) + ": loading up to " + String (target) + " tracks");
            }
            if (engine.visibleChannels < target)
            {
                const int ch = engine.addTrack();
                const int row = engine.visibleChannels - 1;
                engine.setIO (ch, row % st->ins, -1, row % st->outs, -1);
                for (int s = 0; s < st->slots && ! st->chain.isEmpty(); ++s)
                {
                    String err;
                    if (! engine.loadPlugin (ch, s, st->chain[(row + s) % st->chain.size()], err))
                    {
                        ++st->fails;
                        log ("load failed: track " + String (row + 1) + " slot " + String (s + 1) + ": " + err);
                    }
                }
                rack.updateSize();
                viewport.setViewPosition (0, rack.getHeight());
                return 0;
            }
            st->loadSecs = now() - st->stageStart;
            st->phase = 2;
            return 3000;   // let the plugins settle
        }

        if (st->phase == 2)   // start measuring
        {
            st->samples = 0;
            st->dspSum = st->dspMax = 0;
            st->cpu0 = processCpuSeconds();
            st->wall0 = now();
            st->xrun0 = dev != nullptr ? dev->getXRunCount() : -1;
            st->phase = 3;
            return 100;
        }

        // phase 3: sample the DSP load until the stage's time is up
        const double dsp = engine.deviceManager.getCpuUsage() * 100.0;
        st->dspSum += dsp;
        st->dspMax = jmax (st->dspMax, dsp);
        ++st->samples;
        const double wall = now() - st->wall0;
        if (wall < st->seconds)
            return 100;

        const int tracks = engine.visibleChannels;
        const double cores = (processCpuSeconds() - st->cpu0) / wall;
        const double machinePct = cores / SystemStats::getNumCpus() * 100.0;
        const int xr = dev != nullptr && st->xrun0 >= 0 ? dev->getXRunCount() - st->xrun0 : -1;
        const double dspAvg = st->dspSum / jmax (1, st->samples);
        const String row = String (tracks) + "," + String (st->chain.isEmpty() ? 0 : tracks * st->slots - st->fails) + "," + String (st->fails) + ","
                         + String (st->loadSecs, 1) + "," + String (dspAvg, 1) + "," + String (st->dspMax, 1) + "," + String (xr) + ","
                         + String (machinePct, 1) + "," + String (cores, 2) + "," + String (roundToInt (processMemoryMB())) + ","
                         + String (dev != nullptr ? dev->getCurrentBufferSizeSamples() : 0) + ","
                         + String (roundToInt (dev != nullptr ? dev->getCurrentSampleRate() : 0.0)) + "\n";
        st->out.appendText (row);
        log ("result: " + row.trim());

        if (dspAvg > 98.0)
            return finish ("DSP limit reached at " + String (tracks) + " tracks");
        if (++st->stage >= st->stages.size())
            return finish ("all stages done");
        st->stageStarted = false;
        st->phase = 1;
        return 0;
    });
}

//==============================================================================
void MainComponent::captureStills (bool quitWhenDone)
{
    struct State { std::vector<std::pair<int, int>> todo; size_t i = 0; int phase = 0; double t0 = 0; };
    auto st = std::make_shared<State>();
    StringArray seen;
    for (int row = 0; row < engine.visibleChannels; ++row)
    {
        const int ch = engine.order[row];
        for (int s = 0; s < engine.channel (ch).slots.size(); ++s)
        {
            auto& slot = engine.channel (ch).slots[s];
            if (slot.plugin == nullptr || thumbs.has (slot.desc) || seen.contains (slot.desc.createIdentifierString()))
                continue;
            seen.add (slot.desc.createIdentifierString());
            st->todo.push_back ({ ch, s });
        }
    }

    runner.start ([this, st, quitWhenDone]() -> int
    {
        if (st->phase == 0)
        {
            if (st->i >= st->todo.size())
            {
                rack.repaint();
                if (quitWhenDone)
                    JUCEApplication::getInstance()->systemRequestedQuit();
                return -1;
            }
            rack.openEditor (st->todo[st->i].first, st->todo[st->i].second);
            st->t0 = now();
            st->phase = 1;
            return 800;
        }
        const auto [ch, s] = st->todo[st->i];
        if (thumbs.has (engine.channel (ch).slots[s].desc) || now() - st->t0 > 12.0)
        {
            rack.closeEditor (ch, s);
            ++st->i;
            st->phase = 0;
            return 300;
        }
        return 300;
    });
}

//==============================================================================
// Dims the rig while plugins are being captured; between two editors it's what the user sees,
// so a click anywhere or Esc stops the run.
class CaptureShield : public Component
{
public:
    explicit CaptureShield (std::function<void()> stop) : onStop (std::move (stop))
    {
        setWantsKeyboardFocus (true);
        setInterceptsMouseClicks (true, false);
    }
    void paint (Graphics& g) override
    {
        g.fillAll (Colours::black.withAlpha (0.55f));
        g.setColour (Palette::text);
        g.setFont (FontOptions (16.0f, Font::bold));
        g.drawText (text, getLocalBounds().removeFromBottom (60), Justification::centred, false);
    }
    void mouseDown (const MouseEvent&) override { if (onStop) onStop(); }
    bool keyPressed (const KeyPress& k) override
    {
        if (k != KeyPress::escapeKey) return false;
        if (onStop) onStop();
        return true;
    }
    String text { "Capturando stills e latência  -  clique ou Esc para parar"_t };

private:
    std::function<void()> onStop;
};

//==============================================================================
// Plugins one at a time on a temporary, unrouted track at the end of the rig: load, open, wait
// for the still, close, remove; the rest of the rig keeps running. everything = all plugins
// (stills taken again), else only those missing a still or a latency. The plugin being worked
// on is noted in stills-current.txt; if it crashes the app, the next run adds it to
// stills-skip.txt and carries on. Cancelling the editor (Esc / click outside) stops the run.
void MainComponent::captureLibrary (bool everything, const File& logFile, bool quitWhenDone)
{
    if (capturing)
        return;
    struct State { Array<PluginDescription> todo; std::set<String> stillsDone; bool everything = false; int i = 0, phase = 0, ch = -1, ok = 0, failed = 0, captured0 = 0; double t0 = 0; bool stop = false; };
    auto st = std::make_shared<State>();

    const auto current = engine.dataDir.getChildFile ("stills-current.txt");
    const auto skipFile = engine.dataDir.getChildFile ("stills-skip.txt");
    StringArray skip;
    skip.addLines (skipFile.loadFileAsString());
    if (current.existsAsFile())
    {
        skip.add (current.loadFileAsString().trim());   // crashed last time
        skipFile.replaceWithText (skip.joinIntoString ("\n"));
        current.deleteFile();
    }
    skip.removeEmptyStrings();

    st->everything = everything;
    for (auto& d : engine.knownPlugins.getTypes())
        if ((everything || ! thumbs.has (d) || ! engine.latencies->has (d)) && ! skip.contains (d.createIdentifierString()))
            st->todo.add (d);

    auto log = [logFile] (const String& s)
    {
        if (logFile != File())
            logFile.appendText (Time::getCurrentTime().toString (false, true, true, true) + "  " + s + "\n");
    };
    log ("to capture: " + String (st->todo.size()) + " (skipped after crashes: " + String (skip.size()) + ")");
    if (st->todo.isEmpty())
    {
        if (quitWhenDone) JUCEApplication::getInstance()->systemRequestedQuit();
        else Overlay::message ("Capturar stills e latência"_t, "Todos os plugins já têm still e latência."_t);
        return;
    }

    rack.closeAllEditors();
    st->ch = engine.addTrack();
    if (st->ch < 0)
    {
        Overlay::message ("Capturar stills e latência"_t, "Os 128 canais estão em uso: exclua um canal para usar como canal temporário."_t);
        return;
    }
    engine.setIO (st->ch, -1, -1, -1, -1);   // silent: nothing in, nothing out
    engine.channel (st->ch).name = "Captura"_t;
    tracksChanged();
    capturing = true;
    rack.forceStills = everything;
    rack.onEditorCancelled = [st] { st->stop = true; };
    if (! quitWhenDone)
    {
        auto shield = std::make_unique<CaptureShield> ([this, st]
        {
            st->stop = true;
            if (auto* sh = dynamic_cast<CaptureShield*> (captureShield.get()))
            {
                sh->text = "Parando..."_t;
                sh->repaint();
            }
        });
        addAndMakeVisible (*shield);
        shield->setBounds (getLocalBounds());
        shield->grabKeyboardFocus();
        captureShield = std::move (shield);
    }

    runner.start ([this, st, log, current, quitWhenDone]() -> int
    {
        const auto progress = String (st->i + 1) + "/" + String (st->todo.size());
        auto finish = [&]
        {
            current.deleteFile();
            log ("done: " + String (st->ok) + " captured, " + String (st->failed) + " without a still");
            rack.closeAllEditors();
            rack.forceStills = false;
            rack.onEditorCancelled = nullptr;
            rack.editorHint = {};
            engine.deleteTrack (rack.rowOf (st->ch));
            capturing = false;
            captureShield.reset();
            tracksChanged();
            rack.changed();
            if (quitWhenDone)
                JUCEApplication::getInstance()->systemRequestedQuit();
            else
                Overlay::message ("Capturar stills e latência"_t,
                                  (st->stop ? "Interrompido. "_t : String()) + String (st->ok) + " stills capturados, "_t + String (st->failed)
                                      + " sem still, de "_t + String (st->todo.size()) + " plugins.");
            return -1;
        };

        if (st->phase == 0)
        {
            if (st->stop || st->i >= st->todo.size())
                return finish();
            const auto& d = st->todo.getReference (st->i);
            // mono and stereo share a still: once one version's was taken this run, the other only needs its latency
            const auto group = ThumbStore::stillKey (d);
            const bool stillDone = st->stillsDone.count (group) > 0;
            if (stillDone && engine.latencies->has (d))
            {
                log (progress + "  " + d.name + ": still shared with its other version, latency known - skipped");
                ++st->i;
                return 0;
            }
            rack.forceStills = st->everything && ! stillDone;
            current.replaceWithText (d.createIdentifierString());
            captureStatus = "Capturando "_t + progress + ": " + d.name;
            repaint (0, 0, getWidth(), 46);
            String err;
            if (! engine.loadPlugin (st->ch, 0, d, err))
            {
                log (progress + "  " + d.name + ": load failed - " + err);
                ++st->failed;
                ++st->i;
                return 50;
            }
            rack.changed();
            if (! rack.forceStills && thumbs.has (d))   // only the latency was missing: recorded by the load
            {
                log (progress + "  " + d.name + ": latency only");
                engine.removePlugin (st->ch, 0);
                ++st->i;
                return 100;
            }
            st->stillsDone.insert (group);
            rack.editorHint = "Capturando "_t + progress + "  -  X para parar";
            st->captured0 = rack.stillsCaptured;
            rack.openEditor (st->ch, 0);
            st->t0 = now();
            st->phase = 1;
            return 1000;
        }

        const auto& d = st->todo.getReference (st->i);
        const bool got = rack.stillsCaptured > st->captured0;
        if (! got && ! st->stop && now() - st->t0 < 15.0)
            return 300;
        if (! st->stop || got)
        {
            log (progress + "  " + d.name + (got ? ": ok" : ": no still (timeout)"));
            (got ? st->ok : st->failed) += 1;
        }
        if (auto& sl = engine.channel (st->ch).slots[0]; sl.plugin != nullptr)   // latency once the plugin has settled
            engine.latencies->set (d, sl.plugin->getLatencySamples() * 1000.0 / engine.sampleRate());
        rack.closeEditor (st->ch, 0);
        if (captureShield != nullptr) captureShield->grabKeyboardFocus();   // Esc keeps working between plugins
        engine.removePlugin (st->ch, 0);
        ++st->i;
        st->phase = 0;
        return 300;
    });
}


//==============================================================================
// The Stress test while it runs: a card over the dimmed rig -- the plugin count, the device and buffer, a live DSP
// bar (average filled, peak marked, the 70 % safe line), a chart of the load at every step, what it's doing, Stop
class StressPanel : public Component, private Timer
{
public:
    struct Point { int plugins; float avg, peak; };
    explicit StressPanel (std::function<void()> stop) : onStop (std::move (stop))
    {
        setWantsKeyboardFocus (true);
        stopBtn.setColour (TextButton::buttonColourId, Palette::red.darker (0.25f));
        stopBtn.onClick = [this] { pressStop(); };
        addAndMakeVisible (stopBtn);
        startTimerHz (20);   // the bar eases toward the readings
    }
    String device, status { "Preparando..." };
    int plugins = 0;
    float avg = 0.0f, peak = 0.0f;
    std::vector<Point> points;
    void set (int n, float a, float p, const String& what) { plugins = n; avg = a; peak = p; status = what; repaint(); }

    void resized() override
    {
        const auto c = cardArea();
        stopBtn.setBounds (c.withTrimmedTop (c.getHeight() - 58).reduced (20, 12).withSizeKeepingCentre (jmin (220, c.getWidth() - 40), 34));
    }
    void paint (Graphics& g) override
    {
        g.fillAll (Colours::black.withAlpha (0.62f));
        const auto c = cardArea().toFloat();
        g.setColour (Colours::black.withAlpha (0.5f));
        g.fillRoundedRectangle (c.translated (0, 6).expanded (2), 14.0f);
        g.setColour (Palette::card);
        g.fillRoundedRectangle (c, 12.0f);
        g.setColour (Colours::white.withAlpha (0.07f));
        g.drawRoundedRectangle (c.reduced (0.5f), 12.0f, 1.0f);

        auto r = c.reduced (20.0f, 16.0f);
        // title, device
        g.setColour (Palette::text);
        g.setFont (FontOptions (19.0f, Font::bold));
        g.drawText ("Teste de carga"_t, r.removeFromTop (24.0f), Justification::centredLeft, false);
        g.setColour (Palette::dim);
        g.setFont (FontOptions (12.5f));
        g.drawText (device, r.removeFromTop (18.0f), Justification::centredLeft, true);
        r.removeFromTop (14.0f);

        // the count, big, and the live load next to it
        auto top = r.removeFromTop (62.0f);
        auto countBox = top.removeFromLeft (jmin (170.0f, top.getWidth() * 0.42f));
        g.setColour (Palette::text);
        g.setFont (FontOptions (46.0f, Font::bold));
        g.drawText (String (plugins), countBox.removeFromTop (46.0f), Justification::centredLeft, false);
        g.setColour (Palette::dim);
        g.setFont (FontOptions (12.0f, Font::bold));
        g.drawText ("PLUGINS", countBox, Justification::centredLeft, false);
        top.removeFromLeft (12.0f);
        {
            auto bar = top.withTrimmedTop (16.0f).withHeight (18.0f);
            g.setColour (Palette::dim);
            g.setFont (FontOptions (12.0f, Font::bold));
            g.drawText ("DSP " + String (roundToInt (shown)) + "%   pico "_t + String (roundToInt (peak)) + "%", top.removeFromTop (15.0f), Justification::centredLeft, false);
            g.setColour (Colours::black.withAlpha (0.45f));
            g.fillRoundedRectangle (bar, 4.0f);
            const auto fillW = bar.getWidth() * jlimit (0.0f, 1.0f, shown / 100.0f);
            g.setColour (loadColour (shown));
            g.fillRoundedRectangle (bar.withWidth (jmax (2.0f, fillW)), 4.0f);
            const float px = bar.getX() + bar.getWidth() * jlimit (0.0f, 1.0f, peak / 100.0f);
            g.setColour (Colours::white.withAlpha (0.9f));
            g.fillRect (px - 1.0f, bar.getY() - 3.0f, 2.0f, bar.getHeight() + 6.0f);
            const float sx = bar.getX() + bar.getWidth() * 0.7f;   // the safe line
            g.setColour (Palette::amber.withAlpha (0.8f));
            for (float y = bar.getY() - 4.0f; y < bar.getBottom() + 4.0f; y += 4.0f) g.fillRect (sx - 0.5f, y, 1.0f, 2.0f);
        }
        r.removeFromTop (14.0f);

        // the chart: the load at every step, the safe (70 %) and stop (90 %) lines
        auto chart = r.removeFromTop (jmax (90.0f, r.getHeight() - 92.0f));
        g.setColour (Colours::black.withAlpha (0.35f));
        g.fillRoundedRectangle (chart, 6.0f);
        auto plot = chart.reduced (10.0f, 10.0f).withTrimmedLeft (26.0f).withTrimmedBottom (12.0f);
        const int maxN = jmax (100, points.empty() ? 100 : ((points.back().plugins + 99) / 100) * 100);
        auto xOf = [&] (float n) { return plot.getX() + plot.getWidth() * n / (float) maxN; };
        auto yOf = [&] (float pct) { return plot.getBottom() - plot.getHeight() * jlimit (0.0f, 100.0f, pct) / 100.0f; };
        g.setFont (FontOptions (10.0f));
        for (int pct : { 0, 50, 70, 90, 100 })
        {
            if (pct == 50) continue;
            const float y = yOf ((float) pct);
            g.setColour (pct == 70 ? Palette::amber.withAlpha (0.55f) : pct == 90 ? Palette::red.withAlpha (0.55f) : Colours::white.withAlpha (0.08f));
            g.drawHorizontalLine ((int) y, plot.getX(), plot.getRight());
            g.setColour (Palette::dim);
            g.drawText (String (pct) + "%", Rectangle<float> (chart.getX() + 4.0f, y - 6.0f, 30.0f, 12.0f), Justification::centredLeft, false);
        }
        g.setColour (Palette::dim);
        g.drawText ("0", Rectangle<float> (plot.getX() - 4.0f, plot.getBottom() + 1.0f, 30.0f, 11.0f), Justification::centredLeft, false);
        g.drawText (String (maxN), Rectangle<float> (plot.getRight() - 40.0f, plot.getBottom() + 1.0f, 40.0f, 11.0f), Justification::centredRight, false);
        if (! points.empty())
        {
            Path avgLine, avgFill, peakLine;
            avgFill.startNewSubPath (xOf (0), yOf (0));
            for (size_t i = 0; i < points.size(); ++i)
            {
                const float x = xOf ((float) points[i].plugins);
                if (i == 0) { avgLine.startNewSubPath (x, yOf (points[i].avg)); peakLine.startNewSubPath (x, yOf (points[i].peak)); }
                else { avgLine.lineTo (x, yOf (points[i].avg)); peakLine.lineTo (x, yOf (points[i].peak)); }
                avgFill.lineTo (x, yOf (points[i].avg));
            }
            avgFill.lineTo (xOf ((float) points.back().plugins), yOf (0));
            avgFill.closeSubPath();
            g.setGradientFill (ColourGradient (Palette::blue.withAlpha (0.35f), 0, plot.getY(), Palette::blue.withAlpha (0.04f), 0, plot.getBottom(), false));
            g.fillPath (avgFill);
            g.setColour (Colours::white.withAlpha (0.35f));
            g.strokePath (peakLine, PathStrokeType (1.0f));
            g.setColour (Palette::blue);
            g.strokePath (avgLine, PathStrokeType (2.0f));
            for (auto& pt : points)
            {
                g.setColour (loadColour (pt.avg));
                g.fillEllipse (Rectangle<float> (5.0f, 5.0f).withCentre ({ xOf ((float) pt.plugins), yOf (pt.avg) }));
            }
        }
        r.removeFromTop (10.0f);
        // what it's doing
        g.setColour (Palette::text.withAlpha (0.85f));
        g.setFont (FontOptions (13.0f));
        g.drawText (status, r.removeFromTop (20.0f), Justification::centred, true);
    }
    bool keyPressed (const KeyPress& k) override
    {
        if (k != KeyPress::escapeKey) return false;
        pressStop();
        return true;
    }

private:
    Rectangle<int> cardArea() const
    {
        const int w = jmin (560, getWidth() - 32), h = jmin (430, getHeight() - 32);
        return Rectangle<int> (w, h).withCentre (getLocalBounds().getCentre());
    }
    static Colour loadColour (float pct)
    {
        return pct < 50.0f ? Colour (0xff22c55e) : pct < 70.0f ? Colour (0xffeab308) : pct < 90.0f ? Colour (0xfff97316) : Colour (0xffef4444);
    }
    void pressStop()
    {
        stopBtn.setEnabled (false);
        stopBtn.setButtonText ("Parando..."_t);
        if (onStop) onStop();
    }
    void timerCallback() override
    {
        const float next = shown + (avg - shown) * 0.35f;
        if (std::abs (next - shown) > 0.05f) { shown = next; repaint(); }
    }
    float shown = 0.0f;
    TextButton stopBtn { "Parar"_t };
    std::function<void()> onStop;
};

//==============================================================================
// The Stress button: how many plugins this device runs with the current buffer. The session is set aside, then
// tracks of 10 LiveRig plugins are added (four at a time while the load is under 30 %, two under 50 %, then one;
// real input in, no output: nothing is heard); after each step, 1 s to settle and 1.5 s of measuring the DSP load
// (the audio callback's share of the buffer's time) and the dropouts. It stops at 90 % average, a 99 % peak, any dropout, 1000 plugins or a tap / Esc, puts the session back
// and reports: the safe limit (the most plugins with the peak at or under 70 % and no dropouts), the most it ran,
// and a score -- the plugins it would carry at 100 % average load, from the heaviest point it measured.
void MainComponent::stressButton()
{
    if (stressing || capturing) return;
    auto* dev = engine.deviceManager.getCurrentAudioDevice();
    if (dev == nullptr || ! dev->isPlaying())
    {
        Overlay::message ("Teste de carga"_t, "Nenhum dispositivo de áudio aberto. Abra um em Áudio e tente de novo."_t);
        return;
    }
    if (recordingStatus().isNotEmpty())
    {
        Overlay::message ("Teste de carga"_t, "Pare a gravação antes do teste de carga."_t);
        return;
    }
    // chainFile: one of the user's chains, loaded on every test track as it was saved (its plugins and settings: their
    // own scenario); none: 10 of LiveRig's plugins a track
    auto start = [this] (File chainFile)
    {
        // controlling another device: the test runs there, with its plugins and its buffer
        if (link != nullptr && link->isControlling())
        {
            link->sendStress (chainFile);
            auto note = std::make_unique<Label> (String(), "O teste de carga está rodando em "_t + link->remoteName
                                                 + " (de 1 a 3 minutos). O resultado aparece aqui."_t);
            note->setJustificationType (Justification::centred);
            note->setFont (FontOptions (ModalMetrics::fontSize));
            if (auto* o = Overlay::panel ("Teste de carga"_t, std::move (note), 520, 200))
            {
                o->addButton ("Parar o teste"_t, true, [this] { if (link != nullptr) link->sendStressStop(); });
                stressWaiting = o;
            }
            return;
        }
        struct Step { int plugins; double avg, peak; int xruns; };
        struct State
        {
            std::unique_ptr<XmlElement> saved;
            Array<PluginDescription> chain;
            std::vector<Step> steps;
            int phase = 0, ins = 0, plugins = 0, xrun0 = 0, samples = 0, safe = 0;
            double t0 = 0, sum = 0, peak = 0;
            bool stop = false, prevSkip = false, capped = false;   // capped: the test's own ceiling, not the device's
            String why;
            File chainFile;
            int perTrack = 10;   // plugins a track (the chain's, once its first track loaded)
        };
        auto st = std::make_shared<State>();
        st->chainFile = chainFile;
        stressStop = [st] { st->stop = true; };
        // the plugins: a channel's worth of LiveRig's own (EQ, dynamics, colour, a reverb), so any device has them
        for (auto name : { "LiveRig EQ15", "LiveRig Comp", "LR British 73", "LR FET 76", "LiveRig Gate", "LR Opto Leveler",
                           "LR Bus G", "LR Passive EQ 1A", "LR Tape 800", "LR Plate 140" })
            for (auto& d : engine.knownPlugins.getTypes())
                if (d.name == name) { st->chain.add (d); break; }
        if (st->chain.isEmpty())
            for (auto& d : engine.knownPlugins.getTypes())
                if (d.pluginFormatName == "LiveRig" && st->chain.size() < 10) st->chain.add (d);
        if (st->chain.isEmpty() && ! chainFile.existsAsFile())
        {
            Overlay::message ("Teste de carga"_t, "Os plugins do LiveRig não estão na lista. Abra Plugins e procure de novo."_t);
            return;
        }

        stressing = true;
        rack.closeAllEditors();
        st->saved = engine.saveRig();
        st->prevSkip = skipAutosave;
        skipAutosave = true;   // the empty test rig is never saved over the user's
        {
            StringArray errors;
            engine.loadRig (XmlElement ("LIVERIG"), errors);
        }
        tracksChanged();
        if (auto* d = engine.deviceManager.getCurrentAudioDevice())
            st->ins = d->getActiveInputChannels().countNumberOfSetBits();

        auto shield = std::make_unique<StressPanel> ([st] { st->stop = true; });
        if (auto* d = engine.deviceManager.getCurrentAudioDevice())
            shield->device = d->getName() + "   |   " + String (d->getCurrentSampleRate() / 1000.0, 1) + " kHz, buffer "
                             + String (d->getCurrentBufferSizeSamples()) + " (" + String (1000.0 * d->getCurrentBufferSizeSamples() / jmax (1.0, d->getCurrentSampleRate()), 1) + " ms)";
        addAndMakeVisible (*shield);
        shield->setBounds (getLocalBounds());
        shield->grabKeyboardFocus();
        captureShield = std::move (shield);
        if (link != nullptr && link->isControlled()) captureShield->setVisible (false);   // nothing drawn here: the controller shows it

        runner.start ([this, st]() -> int
        {
            auto* dev = engine.deviceManager.getCurrentAudioDevice();
            auto panel = [this]() -> StressPanel* { return dynamic_cast<StressPanel*> (captureShield.get()); };
            auto finish = [this, st, dev]
            {
                stressStop = nullptr;
                // the session back as it was
                rack.closeAllEditors();
                StringArray errors;
                engine.loadRig (*st->saved, errors);
                tracksChanged();
                skipAutosave = st->prevSkip;
                // LIVERIG_STRESS_SHOT=<png>: the panel as it last looked (checking its design; the app's own rendering)
                if (const auto shotPath = SystemStats::getEnvironmentVariable ("LIVERIG_STRESS_SHOT", {}); shotPath.isNotEmpty() && captureShield != nullptr)
                    if (auto outStream = File (shotPath).createOutputStream()) { outStream->setPosition (0); outStream->truncate(); PNGImageFormat().writeImageToStream (captureShield->createComponentSnapshot (captureShield->getLocalBounds(), true, 2.0f), *outStream); }
                captureShield.reset();
                stressing = false;
                rack.changed();

                const int bs = dev != nullptr ? dev->getCurrentBufferSizeSamples() : 0;
                const double sr = dev != nullptr ? dev->getCurrentSampleRate() : 0.0;
                if (st->steps.empty())
                {
                    if (stressReport) stressReport ("interrupted before the first measurement");
                    else Overlay::message ("Teste de carga"_t, "Interrompido antes da primeira medição."_t);
                    return;
                }
                // the score: the plugins it would carry at 100 % average load, from the heaviest point measured (the load
                // grows faster than the count once the cores fill up, so an early, light point would promise too much)
                double score = st->steps.back().plugins;
                for (auto& s2 : st->steps)
                    if (s2.avg >= 1.0) score = s2.plugins * 100.0 / s2.avg;
                const auto& last = st->steps.back();
                String t;
                t << (dev != nullptr ? dev->getName() : String()) << "\n"
                  << String (sr / 1000.0, 1) << " kHz, buffer " << bs << " (" << String (1000.0 * bs / jmax (1.0, sr), 1) << " ms)\n\n"
                  << "Limite seguro: "_t << st->safe << (st->capped && st->safe >= last.plugins ? "+" : "") << " plugins"_t << "\n"
                  << "   (o pico de DSP fica em até 70% e sem falhas de áudio)\n\n"_t
                  << "Máximo testado: "_t << last.plugins << " plugins - DSP médio "_t << roundToInt (last.avg) << "%, pico "_t
                  << roundToInt (last.peak) << "%" << (last.xruns > 0 ? ", "_t + String (last.xruns) + " falhas"_t : String()) << "\n"
                  << "Parou: "_t << st->why << "\n\n"
                  << "Pontuação: "_t << roundToInt (score) << "\n"
                  << "   (plugins que o aparelho levaria a 100% de DSP médio, pelo ponto mais pesado medido)\n\n"_t
                  << (st->chainFile.existsAsFile()
                          ? "Medido com a chain \""_t + st->chainFile.getFileNameWithoutExtension() + "\", "_t + String (st->perTrack) + " plugins por canal. "_t
                          : "Medido com plugins do LiveRig (EQ, dinâmica, cor e um plate), 10 por canal. Plugins de terceiros pesam diferente. "_t)
                  << "Um buffer maior aguenta mais plugins, com mais latência. Outros programas usando o processador baixam o resultado."_t;
                if (stressReport)
                {
                    int loaded = 0;   // every plugin instance in every channel, the hidden ones too: nothing of the test may be left
                    for (int ch = 0; ch < engine.numChannels(); ++ch) for (auto& sl : engine.channel (ch).slots) loaded += sl.plugin != nullptr ? 1 : 0;
                    stressReport (t + "\n\n[test: " + String (engine.visibleChannels) + " tracks restored, " + String (loaded) + " plugins loaded in all channels]");
                }
                else Overlay::message ("Teste de carga - resultado"_t, t);
            };
            if (dev == nullptr) { st->why = "o dispositivo de áudio fechou"_t; finish(); return -1; }
            if (st->stop && st->phase != 3) { st->why = "interrompido"_t; finish(); return -1; }

            if (st->phase == 0 || st->phase == 1)   // one more track of 10 plugins
            {
                if (st->plugins >= 1000) { st->why = "1000 plugins (o teste para aqui)"_t; st->capped = true; finish(); return -1; }
                // while the load is light, several tracks at a time
                const double lastAvg = st->steps.empty() ? 0.0 : st->steps.back().avg;
                // (about 40, 20 or 10 plugins a step, whatever a track holds)
                const int add = jmax (1, ((lastAvg < 30.0 ? 4 : lastAvg < 50.0 ? 2 : 1) * 10 + st->perTrack - 1) / st->perTrack);
                for (int t = 0; t < add && st->plugins < 1000; ++t)
                {
                    const int ch = engine.addTrack();
                    if (ch < 0) { st->why = "todos os canais em uso"_t; st->capped = true; finish(); return -1; }
                    const int row = engine.visibleChannels - 1;
                    if (st->chainFile.existsAsFile())
                    {
                        StringArray errors;
                        engine.loadChain (ch, st->chainFile, errors);
                        int n = 0;
                        for (auto& sl : engine.channel (ch).slots) n += sl.plugin != nullptr ? 1 : 0;
                        if (n == 0) { st->why = "a chain não carregou nenhum plugin"_t; finish(); return -1; }
                        st->perTrack = n;
                        st->plugins += n;
                    }
                    else
                        for (int s = 0; s < 10; ++s)
                        {
                            String err;
                            if (engine.loadPlugin (ch, s, st->chain[(row + s) % st->chain.size()], err)) ++st->plugins;
                        }
                    engine.setIO (ch, st->ins > 0 ? row % st->ins : -1, -1, -1, -1);   // real input in, no output
                    engine.channel (ch).name = "Stress " + String (row + 1);
                }
                rack.updateSize();
                if (auto* p = panel()) p->set (st->plugins, p->avg, p->peak, "Carregando e estabilizando..."_t);
                st->phase = 2;
                return 1000;
            }
            if (st->phase == 2)   // start measuring
            {
                st->samples = 0;
                st->sum = st->peak = 0.0;
                st->xrun0 = dev->getXRunCount();
                st->t0 = Time::getMillisecondCounterHiRes();
                st->phase = 3;
                return 50;
            }
            // phase 3: 2 s of the load
            const double dsp = engine.deviceManager.getCpuUsage() * 100.0;
            st->sum += dsp;
            st->peak = jmax (st->peak, dsp);
            ++st->samples;
            if (Time::getMillisecondCounterHiRes() - st->t0 < 1500.0)
            {
                if (st->samples % 4 == 0)
                    if (auto* p = panel()) p->set (st->plugins, (float) (st->sum / st->samples), (float) st->peak, "Medindo a carga..."_t);
                return 50;
            }
            const int xr = st->xrun0 >= 0 ? jmax (0, dev->getXRunCount() - st->xrun0) : 0;
            const Step step { st->plugins, st->sum / jmax (1, st->samples), st->peak, xr };
            st->steps.push_back (step);
            if (auto* p = panel())
            {
                p->points.push_back ({ step.plugins, (float) step.avg, (float) step.peak });
                p->set (step.plugins, (float) step.avg, (float) step.peak, "Próximo passo..."_t);
            }
            if (step.peak <= 70.0 && step.xruns == 0) st->safe = step.plugins;
            if (st->stop) { st->why = "interrompido"_t; finish(); return -1; }
            if (step.xruns > 0) { st->why = "falhas de áudio (o áudio não deu conta)"_t; finish(); return -1; }
            if (step.avg > 90.0) { st->why = "DSP médio acima de 90%"_t; finish(); return -1; }
            if (step.peak >= 99.0) { st->why = "pico de DSP em 100%"_t; finish(); return -1; }
            st->phase = 1;
            return 0;
        });
    };
    if (stressReport)   // --test-stress: no questions (LIVERIG_STRESS_CHAIN=<.lrchain>: that chain on every track)
    {
        start (stressChain.existsAsFile() ? stressChain : File (SystemStats::getEnvironmentVariable ("LIVERIG_STRESS_CHAIN", {})));
        return;
    }
    auto chains = engine.chainFolder().findChildFiles (File::findFiles, false, "*.lrchain");
    chains.sort();
    Overlay::confirm ("Teste de carga"_t,
                      "Mede quantos plugins este aparelho aguenta com o buffer atual ("_t + String (dev->getCurrentBufferSizeSamples())
                          + " amostras a "_t + String (dev->getCurrentSampleRate() / 1000.0, 1) + " kHz).\n\n"
                          + "A sessão atual é guardada e volta igual no fim. Durante o teste são adicionados canais (sem saída: nada é "_t
                          + "ouvido) até o áudio não dar mais conta: com 10 plugins do LiveRig cada, ou com uma chain sua, para testar "_t
                          + "os seus plugins. Leva de 1 a 3 minutos; toque na tela ou Esc para parar."_t,
                      { "Plugins do LiveRig"_t, "Escolher chain..."_t, "Cancelar"_t },
                      [this, start, chains] (int r)
                      {
                          if (r == 0) { start (File()); return; }
                          if (r != 1) return;
                          if (chains.isEmpty())
                          {
                              Overlay::message ("Teste de carga"_t, "Nenhuma chain salva ainda. Monte um canal com os seus plugins e use "_t
                                                                    "\"Salvar chain...\" no menu do canal."_t);
                              return;
                          }
                          PopupMenu m;
                          m.addSectionHeader ("Chain para o teste de carga"_t);
                          for (int i = 0; i < chains.size(); ++i)
                              m.addItem (i + 1, chains[i].getFileNameWithoutExtension());
                          m.showMenuAsync (RackView::menuOptions(), [start, chains] (int pick)
                          {
                              if (pick > 0 && pick <= chains.size()) start (chains[pick - 1]);
                          });
                      });
}
