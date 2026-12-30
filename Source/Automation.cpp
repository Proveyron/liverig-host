#include "Automation.h"
#include "Rack.h"
#include "BuiltinPlugins.h"
#include "Ui24R.h"
#include "ConsoleCatalog.h"
#include "Overlay.h"
#include "Picker.h"
#include "ChainBrowser.h"

using namespace juce;

namespace
{
    DynamicObject* asObject (const var& v) { return v.getDynamicObject(); }

    var fail (const String& why)
    {
        auto* o = new DynamicObject();
        o->setProperty ("ok", false);
        o->setProperty ("error", why);
        return var (o);
    }

    var done()
    {
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        return var (o);
    }

    String kindOf (Engine& engine, int ch)
    {
        if (engine.isMaster (ch)) return "master";
        if (engine.isBus (ch)) return "bus";
        if (engine.isAux (ch)) return "aux";
        if (engine.isMatrix (ch)) return "matrix";
        return "track";
    }

    var channelState (Engine& engine, RackView& rack, int ch)
    {
        auto& c = engine.channel (ch);
        auto* o = new DynamicObject();
        o->setProperty ("index", ch);
        o->setProperty ("name", c.name);
        o->setProperty ("kind", kindOf (engine, ch));
        o->setProperty ("colour", c.colour);
        if (c.colour >= 0 && c.colour < Palette::numChannelColours)
            o->setProperty ("colourHex", Palette::channelColours[c.colour].toDisplayString (true));
        o->setProperty ("stereo", c.stereo.load());
        o->setProperty ("dualOut", c.dualOut);
        o->setProperty ("gain", c.gain.load());
        o->setProperty ("gainDb", Decibels::gainToDecibels (c.gain.load(), -100.0f));
        o->setProperty ("pan", c.pan.load());
        o->setProperty ("mute", c.mute.load());
        o->setProperty ("pafl", engine.isPafl (ch));
        o->setProperty ("active", c.active.load());
        o->setProperty ("selected", rack.isSelected (ch));
        o->setProperty ("peakInL", c.peakL.load());
        o->setProperty ("peakInR", c.peakR.load());
        o->setProperty ("peakInDb", Decibels::gainToDecibels (jmax (c.peakL.load(), c.peakR.load()), -100.0f));
        o->setProperty ("peakOutL", c.outPeakL.load());
        o->setProperty ("peakOutR", c.outPeakR.load());
        o->setProperty ("peakOutDb", Decibels::gainToDecibels (jmax (c.outPeakL.load(), c.outPeakR.load()), -100.0f));
        o->setProperty ("inL", c.inL.load());
        o->setProperty ("inR", c.inR.load());
        o->setProperty ("outL", c.outL.load());
        o->setProperty ("outR", c.outR.load());
        if (engine.isBus (ch)) o->setProperty ("bus", engine.busSlotForChannel (ch));
        if (engine.isAux (ch)) o->setProperty ("aux", engine.auxSlotForChannel (ch));
        if (engine.isMatrix (ch)) o->setProperty ("matrix", engine.matrixSlotForChannel (ch));

        Array<var> slots;
        for (int s = 0; s < c.slots.size(); ++s)
        {
            auto& sl = c.slots[s];
            auto* so = new DynamicObject();
            so->setProperty ("index", s);
            so->setProperty ("name", sl.name);
            so->setProperty ("loaded", sl.plugin != nullptr);
            so->setProperty ("offline", sl.plugin == nullptr && sl.offline != nullptr);
            so->setProperty ("bypass", sl.bypass.load());
            so->setProperty ("mix", sl.mix.load());
            so->setProperty ("preset", sl.preset);
            so->setProperty ("sidechain", sl.sidechain);
            slots.add (var (so));
        }
        o->setProperty ("slots", slots);

        Array<var> sends;
        for (int b = 0; b < engine.numBuses(); ++b)
        {
            auto* so = new DynamicObject();
            so->setProperty ("bus", b);
            so->setProperty ("db", Decibels::gainToDecibels (c.sends[(size_t) b].load(), -100.0f));
            so->setProperty ("pre", c.sendPre[(size_t) b].load());
            sends.add (var (so));
        }
        o->setProperty ("sends", sends);

        Array<var> auxSends;
        for (int a = 0; a < engine.numAux(); ++a)
        {
            auto* ao = new DynamicObject();
            ao->setProperty ("aux", a);
            ao->setProperty ("on", c.auxSendOn[(size_t) a].load());
            ao->setProperty ("mute", c.auxSendMute[(size_t) a].load());
            ao->setProperty ("pre", c.auxSendPre[(size_t) a].load());
            ao->setProperty ("db", Decibels::gainToDecibels (c.auxSends[(size_t) a].load(), -100.0f));
            auxSends.add (var (ao));
        }
        o->setProperty ("auxSends", auxSends);

        Array<var> matrixSends;
        for (int m = 0; m < engine.numMatrices(); ++m)
        {
            auto* mo = new DynamicObject();
            mo->setProperty ("matrix", m);
            mo->setProperty ("db", Decibels::gainToDecibels (c.matrixSends[(size_t) m].load(), -100.0f));
            mo->setProperty ("pre", c.matrixSendPre[(size_t) m].load());
            matrixSends.add (var (mo));
        }
        o->setProperty ("matrixSends", matrixSends);
        return var (o);
    }

    bool has (DynamicObject& o, const char* name) { return o.hasProperty (name); }
    int intProp (DynamicObject& o, const char* name, int def) { return has (o, name) ? (int) o.getProperty (name) : def; }
    float floatProp (DynamicObject& o, const char* name, float def) { return has (o, name) ? (float) (double) o.getProperty (name) : def; }
    bool boolProp (DynamicObject& o, const char* name, bool def) { return has (o, name) ? (bool) o.getProperty (name) : def; }
    String stringProp (DynamicObject& o, const char* name, const String& def = {})
    {
        return has (o, name) ? o.getProperty (name).toString() : def;
    }
    float dbToGain (float db) { return db <= -100.0f ? 0.0f : Decibels::decibelsToGain (db); }

    StringArray commandTokens (const String& line)
    {
        StringArray out;
        String cur;
        bool quoted = false;
        for (auto c : line)
        {
            if (c == '"') { quoted = ! quoted; continue; }
            if (! quoted && CharacterFunctions::isWhitespace (c))
            {
                if (cur.isNotEmpty()) { out.add (cur); cur.clear(); }
            }
            else
                cur += c;
        }
        if (cur.isNotEmpty()) out.add (cur);
        return out;
    }

    StringArray commandLines (const String& script)
    {
        StringArray out;
        String cur;
        bool quoted = false;
        for (auto c : script)
        {
            if (c == '"') quoted = ! quoted;
            if (! quoted && (c == ';' || c == '\n' || c == '\r'))
            {
                if (cur.trim().isNotEmpty()) out.add (cur.trim());
                cur.clear();
            }
            else
                cur += c;
        }
        if (cur.trim().isNotEmpty()) out.add (cur.trim());
        return out;
    }

    String gainText (float gain)
    {
        return gain <= 0.0f ? String ("-inf") : String (Decibels::gainToDecibels (gain, -100.0f), 1);
    }

    String commandHelp()
    {
        return "Commands (one per line or ; separated):\n"
               "read overview|channels|channel|groups|mute|console|overlays|profiles|recorder|plugins|vsts [filter] [limit]\n"
               "ls [track|bus|aux|matrix|master] [limit]\n"
               "sel <name|#id> [add|range|none]\n"
               "gain <target> <db> | pan <target> <-1..1> | mute <target> <0|1>\n"
               "pafl <target> <0|1> | clrpafl | paflmult <0|1> | paflout <outL> <outR>\n"
               "stereo <target> <0|1> | dualout <target> <0|1> | clear|reset <target> | move <target> <row>\n"
               "duplicate | selectall | clearsel\n"
               "send <target> <bus 1-based> <db> [pre|post]\n"
               "auxsend <target> <aux 1-based> <db> [pre|post]\n"
               "mtxsend <target> <matrix 1-based> <db> [pre|post]\n"
               "bus add|rm <n>|stereo|pre <n> <0|1>\n"
               "aux add|rm <n> | mtx add|rm <n>\n"
               "group add [name]|rm <n>|rename <n> <name>|member <g> <target>|db <g> <db>\n"
               "mutegroup add|rm <n>|member <g> <target>|active <g> <0|1>|rename <g> <name>\n"
               "view add <name>|rm <n>|use <n>|item <n> <kind> <index>\n"
               "sof main|bus <n>|mtx <n> | showmixer <0|1>\n"
               "add track [name]|bus [name]|aux [name]|matrix [name] | rm <target> | ren <target> <name>\n"
               "colour <target> <index> | io <target> <inL> <inR> <outL> <outR>\n"
               "plugin load <target> <slot 1-based> <plugin name> | plugin rm <target> <slot> | plugin mv|cp <from> <slot> <to> <slot>\n"
               "plugin params <target> <slot> [filter|limit] [limit] | plugin set <target> <slot> <param> <text|@normalized>\n"
               "plugin programs <target> <slot> [filter] | plugin program <target> <slot> <index|name> | plugin presets <target> <slot>\n"
               "plugin bypass|mix|sidechain <target> <slot> <value> | plugin editor|close <target> <slot>\n"
               "plugin preset save <target> <slot> <name> | plugin preset load <target> <slot> <path>\n"
               "inserts <target> | close | gainmode <0|1>\n"
               "chain save|load <target> <name> | audio list|set <type> <in> <out> [rate] [buffer]\n"
               "recorder start <folder> <input...>|stop|status\n"
               "console connect <ip> | console off | console show\n"
               "gainhw <input 1-22> <integer db>\n"
               "save <path> | load <path> | shot <path> | help\n"
               "do <action> <json params> (full automation API escape hatch)\n"
               "targets: #channel-id, exact/partial channel name, input N, bus N, aux N, mtx N, master\n"
               "group/view/mutegroup/bus/aux/mtx/slot numbers are 1-based";
    }
}

//==============================================================================
bool AutomationServer::start (int port)
{
    if (running.load()) return true;
    if (port < 1 || port > 65535) return false;
    if (! listener.createListener (port, "127.0.0.1")) return false;
    portNumber = port;
    alive->store (true);
    running = true;
    startThread (Thread::Priority::normal);
    return true;
}

void AutomationServer::stop()
{
    if (! running.exchange (false)) return;
    alive->store (false);
    listener.close();   // wakes waitForNextConnection()
    signalThreadShouldExit();
    stopThread (2000);
}

void AutomationServer::run()
{
    while (running.load() && ! threadShouldExit())
    {
        std::unique_ptr<StreamingSocket> conn (listener.waitForNextConnection());
        if (conn == nullptr) break;
        serve (*conn);
    }
}

void AutomationServer::serve (StreamingSocket& conn)
{
    String line;
    char buf[4096];
    for (;;)
    {
        if (threadShouldExit()) return;
        const int ready = conn.waitUntilReady (true, 200);
        if (ready < 0) return;
        if (ready == 0) continue;
        const int n = conn.read (buf, (int) sizeof (buf), false);
        if (n <= 0) return;
        line += String::fromUTF8 (buf, n);
        if (line.containsChar ('\n') || line.length() > 1024 * 1024) break;
    }
    line = line.upToFirstOccurrenceOf ("\n", false, false);
    if (line.trim().isEmpty()) return;

    const var request = JSON::parse (line);
    auto* ro = asObject (request);
    if (ro == nullptr)
    {
        writeResponse (conn, fail ("malformed JSON request"));
        return;
    }
    writeResponse (conn, handle (request));
}

void AutomationServer::writeResponse (StreamingSocket& conn, const var& response)
{
    const String text = JSON::toString (response, true) + "\n";
    const char* p = text.toRawUTF8();
    int left = text.getNumBytesAsUTF8();
    while (left > 0)
    {
        if (threadShouldExit()) return;
        if (conn.waitUntilReady (false, 1000) <= 0) return;
        const int wrote = conn.write (p, left);
        if (wrote <= 0) return;
        p += wrote;
        left -= wrote;
    }
}

var AutomationServer::handle (const var& request)
{
    auto* ro = asObject (request);
    const int id = ro != nullptr ? (int) ro->getProperty ("id") : 0;
    const String method = ro != nullptr ? ro->getProperty ("method").toString() : String();

    auto* reply = new DynamicObject();
    reply->setProperty ("id", id);
    reply->setProperty ("jsonrpc", "2.0");

    if (method == "ping")
    {
        reply->setProperty ("result", "pong");
        return var (reply);
    }
    if (method != "state" && method != "action")
    {
        reply->setProperty ("error", fail ("unknown method: " + method));
        return var (reply);
    }

    // everything that touches the UI/engine runs on the message thread; the socket thread only waits
    struct Pending
    {
        WaitableEvent done;
        var value;
    };
    auto pending = std::make_shared<Pending>();
    auto* ownerPtr = &owner;
    auto aliveCopy = alive;
    const var requestCopy (request);
    MessageManager::callAsync ([pending, ownerPtr, aliveCopy, requestCopy, method]
    {
        if (aliveCopy->load())
            pending->value = method == "state" ? ownerPtr->automationState()
                                               : ownerPtr->automationAction (requestCopy);
        else
            pending->value = fail ("the application is shutting down");
        pending->done.signal();
    });
    while (! pending->done.wait (50))
        if (threadShouldExit()) return fail ("automation stopped");

    if (auto* result = asObject (pending->value))
    {
        if (result->hasProperty ("ok"))
        {
            reply->setProperty ("result", pending->value);
            return var (reply);
        }
    }
    reply->setProperty ("result", pending->value);
    return var (reply);
}

//==============================================================================
bool MainComponent::startAutomation (int port)
{
    if (automation != nullptr && automation->isRunning()) return true;
    automation = std::make_unique<AutomationServer> (*this);
    if (! automation->start (port))
    {
        automation.reset();
        return false;
    }
    return true;
}

void MainComponent::stopAutomation()
{
    automation.reset();
}

var MainComponent::automationState()
{
    auto* root = new DynamicObject();
    root->setProperty ("app", "LiveRig Host");
    root->setProperty ("touch", touchUi());
    root->setProperty ("session", sessionFile.getFullPathName());
    root->setProperty ("sessionName", sessionFile.getFileNameWithoutExtension());
    root->setProperty ("dataDir", engine.dataDir.getFullPathName());
    root->setProperty ("window", [] (Component& c)
    {
        auto* o = new DynamicObject();
        o->setProperty ("width", c.getWidth());
        o->setProperty ("height", c.getHeight());
        return var (o);
    } (*this));
    root->setProperty ("mixerVisible", mixerShown);
    root->setProperty ("gainMode", gainMode);
    root->setProperty ("status", status);
    root->setProperty ("recording", engine.recorder.isRecording());
    root->setProperty ("recordingStatus", recordingStatus());
    root->setProperty ("selectedCount", rack.selectedCount());
    root->setProperty ("dspPct", engine.deviceManager.getCpuUsage() * 100.0);
    root->setProperty ("sofBus", mixer.sofBus);
    root->setProperty ("sofMatrix", mixer.sofMatrix);
    root->setProperty ("matrixSofBar", mixer.matrixSofBar);
    root->setProperty ("pluginEditorKey", rack.editorKey);

    if (auto* d = engine.deviceManager.getCurrentAudioDevice())
    {
        auto* a = new DynamicObject();
        a->setProperty ("device", d->getName());
        a->setProperty ("type", d->getTypeName());
        a->setProperty ("rate", d->getCurrentSampleRate());
        a->setProperty ("block", d->getCurrentBufferSizeSamples());
        a->setProperty ("inputLatency", d->getInputLatencyInSamples());
        a->setProperty ("outputLatency", d->getOutputLatencyInSamples());
        a->setProperty ("inputs", d->getActiveInputChannels().countNumberOfSetBits());
        a->setProperty ("outputs", d->getActiveOutputChannels().countNumberOfSetBits());
        Array<var> inNames, outNames;
        for (auto& n : d->getInputChannelNames()) inNames.add (n);
        for (auto& n : d->getOutputChannelNames()) outNames.add (n);
        a->setProperty ("inputNames", inNames);
        a->setProperty ("outputNames", outNames);
        root->setProperty ("audio", var (a));
    }

    Array<var> channels;
    for (int ch = 0; ch < engine.numChannels(); ++ch)
    {
        auto& c = engine.channel (ch);
        const bool used = engine.isMaster (ch) || engine.isBus (ch) || engine.isAux (ch) || engine.isMatrix (ch)
                          || c.active.load() || rack.isSelected (ch);
        bool trackRow = false;
        for (int r = 0; r < engine.visibleChannels && ! trackRow; ++r)
            trackRow = engine.order[(size_t) r] == ch;
        if (! used && ! trackRow) continue;
        channels.add (channelState (engine, rack, ch));
    }
    root->setProperty ("channels", channels);

    Array<var> buses;
    for (int b = 0; b < engine.numBuses(); ++b)
        if (const int ch = engine.busChannel (b); ch >= 0)
        {
            auto* o = new DynamicObject();
            o->setProperty ("slot", b);
            o->setProperty ("channel", ch);
            o->setProperty ("name", engine.channel (ch).name);
            buses.add (var (o));
        }
    root->setProperty ("buses", buses);

    Array<var> auxes;
    for (int a = 0; a < engine.numAux(); ++a)
        if (const int ch = engine.auxChannel (a); ch >= 0)
        {
            auto* o = new DynamicObject();
            o->setProperty ("slot", a);
            o->setProperty ("channel", ch);
            o->setProperty ("name", engine.channel (ch).name);
            auxes.add (var (o));
        }
    root->setProperty ("auxes", auxes);

    Array<var> matrices;
    for (int m = 0; m < engine.numMatrices(); ++m)
        if (const int ch = engine.matrixChannel (m); ch >= 0)
        {
            auto* o = new DynamicObject();
            o->setProperty ("slot", m);
            o->setProperty ("channel", ch);
            o->setProperty ("name", engine.channel (ch).name);
            matrices.add (var (o));
        }
    root->setProperty ("matrices", matrices);

    Array<var> groups;
    for (int g = 0; g < engine.numGroups(); ++g)
    {
        auto& grp = engine.group (g);
        auto* o = new DynamicObject();
        o->setProperty ("index", g);
        o->setProperty ("name", grp.name);
        o->setProperty ("db", grp.db);
        Array<var> members;
        for (int m : grp.members) members.add (var (m));
        o->setProperty ("members", members);
        groups.add (var (o));
    }
    root->setProperty ("groups", groups);

    Array<var> muteGroups;
    for (int g = 0; g < engine.numMuteGroups(); ++g)
    {
        auto& grp = engine.muteGroup (g);
        auto* o = new DynamicObject();
        o->setProperty ("index", g);
        o->setProperty ("name", grp.name);
        o->setProperty ("active", grp.active);
        Array<var> members;
        for (int m : grp.members) members.add (var (m));
        o->setProperty ("members", members);
        muteGroups.add (var (o));
    }
    root->setProperty ("muteGroups", muteGroups);

    Array<var> views;
    for (int v = 0; v < engine.numViews(); ++v)
    {
        auto& view = engine.view (v);
        auto* o = new DynamicObject();
        o->setProperty ("index", v);
        o->setProperty ("name", view.name);
        o->setProperty ("items", (int) view.items.size());
        views.add (var (o));
    }
    root->setProperty ("views", views);

    Array<var> overlays;
    for (int i = 0; i < getNumChildComponents(); ++i)
    {
        auto* child = getChildComponent (i);
        if (child == nullptr || ! child->isVisible()) continue;
        if (auto* o = dynamic_cast<Overlay*> (child))
        {
            auto* d = new DynamicObject();
            d->setProperty ("type", "overlay");
            d->setProperty ("title", o->titleText());
            d->setProperty ("width", o->getWidth());
            d->setProperty ("height", o->getHeight());
            d->setProperty ("panel", o->panelBounds().toString());
            overlays.add (var (d));
        }
        else if (rack.picker != nullptr && child == rack.picker.get())
        {
            auto* d = new DynamicObject();
            d->setProperty ("type", "pluginPicker");
            overlays.add (var (d));
        }
        else if (rack.chains != nullptr && child == rack.chains.get())
        {
            auto* d = new DynamicObject();
            d->setProperty ("type", "chainBrowser");
            overlays.add (var (d));
        }
    }
    root->setProperty ("overlays", overlays);
    root->setProperty ("pluginPicker", rack.picker != nullptr);
    root->setProperty ("chainBrowser", rack.chains != nullptr);
    root->setProperty ("consoleProfiles", (int) ConsoleCatalog::all().size());
    if (ui24r != nullptr)
    {
        auto* u = new DynamicObject();
        u->setProperty ("connected", ui24r->isConnected());
        u->setProperty ("ip", ui24r->currentIp());
        u->setProperty ("savedIp", ui24r->savedIp());
        u->setProperty ("status", ui24r->status());
        Array<var> hw;
        for (int i = 1; i <= 22; ++i)
        {
            auto* h = new DynamicObject();
            h->setProperty ("input", i);
            h->setProperty ("usb", i + 10);
            if (ui24r->hasGain (i)) h->setProperty ("db", ui24r->gainDb (i));
            h->setProperty ("known", ui24r->hasGain (i));
            hw.add (var (h));
        }
        u->setProperty ("inputs", hw);
        root->setProperty ("ui24r", var (u));
    }
    return var (root);
}

var MainComponent::automationAction (const var& request)
{
    auto* ro = asObject (request);
    if (ro == nullptr) return fail ("action request must be a JSON object");
    const String action = stringProp (*ro, "action");
    var paramsVar = ro->getProperty ("params");
    auto* po = asObject (paramsVar);
    if (po == nullptr) po = ro;   // actions may also put their fields at the top level

    const int ch = intProp (*po, "channel", -1);
    const int slot = intProp (*po, "slot", -1);

    auto repaintAll = [this] { rack.changed(); mixer.repaint(); };

    if (action == "state") return automationState();
    if (action == "read")
    {
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("text", automationRead (stringProp (*po, "what", "overview"),
                                                stringProp (*po, "target"),
                                                intProp (*po, "limit", 0)));
        return var (o);
    }
    if (action == "cmd")
    {
        const auto script = stringProp (*po, "script");
        if (script.isEmpty()) return fail ("script required");
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("text", automationCommand (script));
        return var (o);
    }
    if (action == "gain_mode")
    {
        setGainMode (boolProp (*po, "on", true));
        return done();
    }
    if (action == "ui24_raw")
    {
        if (ui24r == nullptr) return fail ("UI24R client unavailable");
        const auto text = stringProp (*po, "text");
        if (text.isEmpty()) return fail ("text required");
        auto* o = new DynamicObject();
        o->setProperty ("ok", ui24r->sendRaw (text));
        o->setProperty ("sent", text);
        return var (o);
    }
    if (action == "ui24_show")    {
        showUi24R();
        return done();
    }
    if (action == "ui24_gain_dialog")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        rack.showUi24RGain (ch);
        return done();
    }
    if (action == "ui24_connect")
    {        if (ui24r == nullptr) return fail ("UI24R client unavailable");
        const auto ip = stringProp (*po, "ip", "192.168.1.27");
        ui24r->connectTo (ip);
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("ip", ip);
        return var (o);
    }
    if (action == "ui24_disconnect")
    {
        if (ui24r == nullptr) return fail ("UI24R client unavailable");
        ui24r->disconnect();
        return done();
    }
    if (action == "ui24_state")
    {
        auto st = automationState();
        auto* o = st.getDynamicObject();
        return o != nullptr ? o->getProperty ("ui24r") : fail ("no UI24R state");
    }
    if (action == "ui24_set_gain")
    {
        if (ui24r == nullptr) return fail ("UI24R client unavailable");
        int hw = intProp (*po, "input", 0);
        if (hw <= 0 && has (*po, "channel"))
        {
            const int c = intProp (*po, "channel", -1);
            if (c < 0 || c >= engine.numChannels()) return fail ("valid channel required");
            const int inL = engine.channel (c).inL.load();
            if (inL < 10 || inL >= 32) return fail ("channel is not patched to a physical input");
            hw = inL - 9;
        }
        if (hw < 1 || hw > 22) return fail ("input 1..22 required");
        if (! ui24r->isConnected()) return fail ("UI24R is not connected");
        const float db = floatProp (*po, "db", 0.0f);
        ui24r->setGainDb (hw, db);
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("input", hw);
        o->setProperty ("db", ui24r->hasGain (hw) ? ui24r->gainDb (hw) : db);
        return var (o);
    }
    if (action == "audio_devices")
    {
        auto* root = new DynamicObject();
        auto& dm = engine.deviceManager;
        root->setProperty ("currentType", dm.getCurrentAudioDeviceType());
        if (auto* d = dm.getCurrentAudioDevice())
        {
            root->setProperty ("currentInput", d->getName());
            root->setProperty ("currentOutput", d->getName());
            root->setProperty ("rate", d->getCurrentSampleRate());
            root->setProperty ("block", d->getCurrentBufferSizeSamples());
        }
        Array<var> types;
        for (auto* type : dm.getAvailableDeviceTypes())
        {
            if (type == nullptr) continue;
            type->scanForDevices();
            auto* to = new DynamicObject();
            to->setProperty ("type", type->getTypeName());
            Array<var> outs, ins;
            for (auto& n : type->getDeviceNames (false)) outs.add (n);
            for (auto& n : type->getDeviceNames (true)) ins.add (n);
            to->setProperty ("outputs", outs);
            to->setProperty ("inputs", ins);
            types.add (var (to));
        }
        root->setProperty ("types", types);
        return var (root);
    }
    if (action == "recorder_start")
    {
        const auto folder = stringProp (*po, "folder");
        if (folder.isEmpty()) return fail ("folder required");
        Array<int> inputs;
        if (auto* arr = po->getProperty ("inputs").getArray())
            for (auto& v : *arr) inputs.add ((int) v);
        if (inputs.isEmpty()) return fail ("inputs required");
        StringArray names;
        if (auto* arr = po->getProperty ("names").getArray())
            for (auto& v : *arr) names.add (v.toString());
        while (names.size() < inputs.size()) names.add ("In " + String (inputs[names.size()] + 1));
        Recorder::Options options;
        const auto fmt = stringProp (*po, "format", "wav");
        if (fmt == "flac") options.format = Recorder::Format::flac;
        else if (fmt == "mp3") options.format = Recorder::Format::mp3;
        options.mp3Kbps = intProp (*po, "mp3Kbps", 320);
        const auto error = engine.recorder.start (File (folder), inputs, names, engine.sampleRate(), options);
        auto* o = new DynamicObject();
        o->setProperty ("ok", error.isEmpty());
        if (error.isNotEmpty()) o->setProperty ("error", error);
        return var (o);
    }
    if (action == "recorder_stop")
    {
        engine.recorder.stop();
        return done();
    }
    if (action == "recorder_status")
    {
        auto* o = new DynamicObject();
        o->setProperty ("recording", engine.recorder.isRecording());
        o->setProperty ("samples", engine.recorder.samplesRecorded());
        o->setProperty ("droppedBlocks", engine.recorder.droppedBlocks());
        o->setProperty ("folder", engine.recorder.takeFolder().getFullPathName());
        o->setProperty ("rate", engine.recorder.takeRate());
        return var (o);
    }
    if (action == "set_audio_device")
    {
        const auto type = stringProp (*po, "type");
        if (type.isEmpty()) return fail ("audio type required");
        auto& dm = engine.deviceManager;
        dm.setCurrentAudioDeviceType (type, true);
        AudioDeviceManager::AudioDeviceSetup setup;
        dm.getAudioDeviceSetup (setup);
        const auto output = stringProp (*po, "output");
        const auto input = stringProp (*po, "input");
        if (output.isNotEmpty()) setup.outputDeviceName = output;
        if (input.isNotEmpty()) setup.inputDeviceName = input;
        if (has (*po, "rate")) setup.sampleRate = floatProp (*po, "rate", (float) setup.sampleRate);
        if (has (*po, "buffer")) setup.bufferSize = intProp (*po, "buffer", setup.bufferSize);
        const auto error = dm.setAudioDeviceSetup (setup, true);
        auto* o = new DynamicObject();
        o->setProperty ("ok", error.isEmpty());
        if (error.isNotEmpty()) o->setProperty ("error", error);
        if (auto* d = dm.getCurrentAudioDevice())
        {
            o->setProperty ("device", d->getName());
            o->setProperty ("rate", d->getCurrentSampleRate());
            o->setProperty ("block", d->getCurrentBufferSizeSamples());
        }
        return var (o);
    }
    if (action == "select")
    {
        if (ch < 0) return fail ("channel required");
        if (stringProp (*po, "mode") == "none") rack.clearSelection();
        else
        {
            ModifierKeys mods;
            const auto mode = stringProp (*po, "mode");
            if (mode == "add") mods = ModifierKeys::commandModifier;
            else if (mode == "range") mods = ModifierKeys::shiftModifier;
            rack.selectMixerChannel (ch, mods);
        }
        repaintAll();
        return done();
    }
    if (action == "set_gain")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        const float db = floatProp (*po, "db", 0.0f);
        if (gainMode)
            mixer.setFaderPosForChannel (ch, jlimit (0.0f, 1.0f, (db - Ui24RClient::minGainDb)
                                                               / (Ui24RClient::maxGainDb - Ui24RClient::minGainDb)));
        else
            mixer.setFaderValue (ch, dbToGain (db));
        mixer.repaintChannels ({ ch });
        return done();
    }
    if (action == "set_pan")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        engine.channel (ch).pan.store (jlimit (-1.0f, 1.0f, floatProp (*po, "pan", 0.0f)));
        repaintAll();
        return done();
    }
    if (action == "set_mute")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        engine.channel (ch).mute.store (boolProp (*po, "on", true));
        repaintAll();
        return done();
    }
    if (action == "set_pafl")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        engine.setPafl (ch, boolProp (*po, "on", true));
        repaintAll();
        return done();
    }
    if (action == "clear_pafl") { engine.clearPafl(); repaintAll(); return done(); }
    if (action == "set_slot")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0 || slot >= engine.channel (ch).slots.size())
            return fail ("valid channel and slot required");
        auto& sl = engine.channel (ch).slots[slot];
        if (has (*po, "bypass")) sl.bypass.store (boolProp (*po, "bypass", false));
        if (has (*po, "mix")) engine.setMix (ch, slot, floatProp (*po, "mix", 1.0f));
        if (has (*po, "sidechain")) engine.setSidechain (ch, slot, intProp (*po, "sidechain", -1));
        if (has (*po, "preset")) sl.preset = stringProp (*po, "preset");
        repaintAll();
        return done();
    }
    if (action == "add_group")
    {
        const int g = engine.addGroup();
        auto* o = new DynamicObject();
        o->setProperty ("ok", g >= 0);
        o->setProperty ("group", g);
        return var (o);
    }
    if (action == "remove_group")
    {
        const int g = intProp (*po, "group", -1);
        if (g < 0 || g >= engine.numGroups()) return fail ("valid group required");
        engine.removeGroup (g);
        repaintAll();
        return done();
    }
    if (action == "rename_group")
    {
        const int g = intProp (*po, "group", -1);
        if (g < 0 || g >= engine.numGroups()) return fail ("valid group required");
        engine.group (g).name = stringProp (*po, "name", engine.group (g).name);
        repaintAll();
        return done();
    }
    if (action == "remove_mute_group")
    {
        const int g = intProp (*po, "group", -1);
        if (g < 0 || g >= engine.numMuteGroups()) return fail ("valid mute group required");
        engine.removeMuteGroup (g);
        repaintAll();
        return done();
    }
    if (action == "rename_mute_group")
    {
        const int g = intProp (*po, "group", -1);
        if (g < 0 || g >= engine.numMuteGroups()) return fail ("valid mute group required");
        engine.muteGroup (g).name = stringProp (*po, "name", engine.muteGroup (g).name);
        repaintAll();
        return done();
    }
    if (action == "add_view")
    {
        const int v = engine.addView (stringProp (*po, "name"));
        auto* o = new DynamicObject();
        o->setProperty ("ok", v >= 0);
        o->setProperty ("view", v);
        return var (o);
    }
    if (action == "remove_view")
    {
        const int v = intProp (*po, "view", -1);
        if (v < 0 || v >= engine.numViews()) return fail ("valid view required");
        engine.removeView (v);
        if (mixer.activeView == v) mixer.activeView = -1;
        else if (mixer.activeView > v) --mixer.activeView;
        mixer.updateSize (mixerViewport.getWidth(), mixerViewport.getHeight() - mixerViewport.getScrollBarThickness());
        repaintAll();
        return done();
    }
    if (action == "use_view")
    {
        const int v = intProp (*po, "view", -1);
        if (v < -1 || v >= engine.numViews()) return fail ("valid view required");
        applyView (v);
        return done();
    }
    if (action == "view_item")
    {
        const int v = intProp (*po, "view", -1);
        if (v < 0 || v >= engine.numViews()) return fail ("valid view required");
        engine.toggleViewItem (v, intProp (*po, "kind", 0), intProp (*po, "index", -1));
        repaintAll();
        return done();
    }
    if (action == "select_all") { rack.selectAll(); repaintAll(); return done(); }
    if (action == "clear_selection") { rack.clearSelection(); repaintAll(); return done(); }
    if (action == "duplicate_selected") { rack.duplicateSelectedTracks(); repaintAll(); return done(); }
    if (action == "move_row")
    {
        const int from = intProp (*po, "fromRow", -1), to = intProp (*po, "toRow", -1);
        if (from < 0 || from >= engine.visibleChannels || to < 0 || to >= engine.visibleChannels) return fail ("valid rows required");
        engine.moveRow (from, to);
        rack.updateSize();
        repaintAll();
        return done();
    }
    if (action == "set_channel")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        auto& c = engine.channel (ch);
        if (has (*po, "name")) c.name = stringProp (*po, "name", c.name);
        if (has (*po, "stereo")) c.stereo.store (boolProp (*po, "stereo", false));
        if (has (*po, "dualOut")) c.dualOut = boolProp (*po, "dualOut", false);
        if (boolProp (*po, "reset", false)) engine.resetChannel (ch);
        else if (boolProp (*po, "clear", false)) engine.clearChannel (ch);
        repaintAll();
        return done();
    }
    if (action == "set_pafl_options")
    {
        if (has (*po, "multiple")) engine.setPaflMultiple (boolProp (*po, "multiple", false));
        if (has (*po, "outL")) engine.setPaflOut (intProp (*po, "outL", -1), intProp (*po, "outR", -1));
        repaintAll();
        return done();
    }
    if (action == "set_bus")
    {
        const int bus = intProp (*po, "bus", -1);
        if (bus < 0 || bus >= engine.numBuses()) return fail ("valid bus required");
        if (has (*po, "pre")) engine.setBusPre (bus, boolProp (*po, "pre", true));
        if (has (*po, "stereo")) engine.setBusStereo (bus, boolProp (*po, "stereo", false));
        repaintAll();
        return done();
    }
    if (action == "group_member")
    {
        const int g = intProp (*po, "group", -1);
        if (g < 0 || g >= engine.numGroups() || ch < 0) return fail ("valid group and channel required");
        engine.toggleGroupMember (g, ch);
        repaintAll();
        return done();
    }
    if (action == "set_group_db")
    {
        const int g = intProp (*po, "group", -1);
        if (g < 0 || g >= engine.numGroups()) return fail ("valid group required");
        engine.setGroupDb (g, floatProp (*po, "db", 0.0f));
        repaintAll();
        return done();
    }
    if (action == "add_mute_group")
    {
        const int g = engine.addMuteGroup();
        auto* o = new DynamicObject();
        o->setProperty ("ok", g >= 0);
        o->setProperty ("group", g);
        return var (o);
    }
    if (action == "mute_group_member")
    {
        const int g = intProp (*po, "group", -1);
        if (g < 0 || g >= engine.numMuteGroups() || ch < 0) return fail ("valid group and channel required");
        engine.toggleMuteGroupMember (g, ch);
        repaintAll();
        return done();
    }
    if (action == "mute_group_active")
    {
        const int g = intProp (*po, "group", -1);
        if (g < 0 || g >= engine.numMuteGroups()) return fail ("valid group required");
        engine.setMuteGroupActive (g, boolProp (*po, "on", true));
        repaintAll();
        return done();
    }
    if (action == "set_send")
    {
        const int bus = intProp (*po, "bus", -1);
        if (ch < 0 || bus < 0 || bus >= engine.numBuses()) return fail ("valid channel and bus required");
        engine.setSend (ch, bus, dbToGain (floatProp (*po, "db", -100.0f)));
        if (has (*po, "pre")) engine.setSendPre (ch, bus, boolProp (*po, "pre", true));
        repaintAll();
        return done();
    }
    if (action == "set_aux_send")
    {
        const int aux = intProp (*po, "aux", -1);
        if (ch < 0 || aux < 0 || aux >= engine.numAux()) return fail ("valid channel and aux required");
        if (! boolProp (*po, "on", true)) engine.removeAuxSend (ch, aux);
        else
        {
            if (! engine.hasAuxSend (ch, aux)) engine.addAuxSend (ch, aux);
            engine.setAuxSend (ch, aux, dbToGain (floatProp (*po, "db", -100.0f)));
            if (has (*po, "pre")) engine.setAuxSendPre (ch, aux, boolProp (*po, "pre", false));
            if (has (*po, "mute")) engine.setAuxSendMute (ch, aux, boolProp (*po, "mute", false));
        }
        repaintAll();
        return done();
    }
    if (action == "set_matrix_send")
    {
        const int m = intProp (*po, "matrix", -1);
        if (ch < 0 || m < 0 || m >= engine.numMatrices()) return fail ("valid channel and matrix required");
        engine.setMatrixSend (ch, m, dbToGain (floatProp (*po, "db", -100.0f)));
        if (has (*po, "pre")) engine.setMatrixSendPre (ch, m, boolProp (*po, "pre", false));
        repaintAll();
        return done();
    }
    if (action == "set_sof")
    {
        const int m = intProp (*po, "matrix", -1);
        if (m >= 0) setSofMatrix (m);
        else setSofBus (intProp (*po, "bus", -1));
        repaintAll();
        return done();
    }
    if (action == "show_mixer")
    {
        showMixer (boolProp (*po, "on", true));
        return done();
    }
    if (action == "chat_show")
    {
        showChat();
        return done();
    }
    if (action == "chat_send")
    {
        const auto text = stringProp (*po, "text");
        if (text.isEmpty()) return fail ("text required");
        chatSend (text);
        return done();
    }
    if (action == "chat_ptt_start") { chatPtt (true); return done(); }
    if (action == "chat_ptt_stop") { chatPtt (false); return done(); }
    if (action == "console_profile")    {
        const int index = intProp (*po, "index", -1);
        if (index < 0 || index >= (int) ConsoleCatalog::all().size()) return fail ("valid profile index required");
        showConsoleProfile (index);
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        auto& m = ConsoleCatalog::all()[(size_t) index];
        o->setProperty ("manufacturer", m.manufacturer);
        o->setProperty ("series", m.series);
        o->setProperty ("model", m.model);
        o->setProperty ("protocol", m.protocol);
        o->setProperty ("liveControl", m.liveControl);
        return var (o);
    }
    if (action == "add")
    {
        const auto kind = stringProp (*po, "kind", "track");
        int newChannel = -1, newSlot = -1;
        if (kind == "track") newChannel = engine.addTrack();
        else if (kind == "bus")
        {
            newSlot = engine.addBus();
            if (newSlot >= 0) newChannel = engine.busChannel (newSlot);
        }
        else if (kind == "aux")
        {
            newSlot = engine.addAux();
            if (newSlot >= 0) newChannel = engine.auxChannel (newSlot);
        }
        else if (kind == "matrix")
        {
            newSlot = engine.addMatrix();
            if (newSlot >= 0) newChannel = engine.matrixChannel (newSlot);
        }
        else return fail ("kind must be track, bus, aux or matrix");
        const auto name = stringProp (*po, "name");
        if (newChannel >= 0 && name.isNotEmpty())
            engine.channel (newChannel).name = name;
        rack.updateSize();
        repaintAll();
        auto* o = new DynamicObject();
        o->setProperty ("ok", newChannel >= 0);
        o->setProperty ("channel", newChannel);
        if (newSlot >= 0) o->setProperty ("slot", newSlot);
        if (newChannel < 0) o->setProperty ("error", "limit reached");
        return var (o);
    }
    if (action == "remove")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        bool removed = false;
        if (engine.isBus (ch)) removed = engine.removeBus (engine.busSlotForChannel (ch));
        else if (engine.isMatrix (ch)) removed = engine.removeMatrix (engine.matrixSlotForChannel (ch));
        else if (engine.isAux (ch)) removed = engine.removeAux (engine.auxSlotForChannel (ch));
        else if (! engine.isMaster (ch))
        {
            for (int row = 0; row < engine.visibleChannels; ++row)
                if (engine.order[(size_t) row] == ch) { engine.deleteTrack (row); removed = true; break; }
        }
        if (! removed) return fail ("this channel cannot be removed");
        rack.updateSize();
        repaintAll();
        return done();
    }
    if (action == "rename")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        engine.channel (ch).name = stringProp (*po, "name", engine.channel (ch).name);
        repaintAll();
        return done();
    }
    if (action == "colour" || action == "color")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        engine.channel (ch).colour = jlimit (0, Palette::numChannelColours - 1, intProp (*po, "colour", Palette::defaultChannelColour));
        repaintAll();
        return done();
    }
    if (action == "set_io")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        engine.setIO (ch, intProp (*po, "inL", -1), intProp (*po, "inR", -1),
                      intProp (*po, "outL", -1), intProp (*po, "outR", -1));
        repaintAll();
        return done();
    }
    if (action == "load_plugin")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0) return fail ("valid channel and slot required");
        const auto wanted = stringProp (*po, "name");
        if (wanted.isEmpty()) return fail ("plugin name required");
        PluginDescription desc;
        bool found = false;
        // a VST3 copy can share the name of a built-in: always take LiveRig's own (it has the drawn UI)
        for (const auto& d : engine.knownPlugins.getTypes())
            if (d.pluginFormatName == LiveRigPluginFormat::formatName
                && (d.name.equalsIgnoreCase (wanted) || d.fileOrIdentifier.equalsIgnoreCase (wanted)))
            { desc = d; found = true; break; }
        if (! found)
            for (const auto& d : engine.knownPlugins.getTypes())
                if (d.name.equalsIgnoreCase (wanted) || d.fileOrIdentifier.equalsIgnoreCase (wanted))
                { desc = d; found = true; break; }
        if (! found) return fail ("plugin not in the known list: " + wanted);
        String error;
        if (! engine.loadPlugin (ch, slot, desc, error)) return fail (error.isNotEmpty() ? error : "plugin did not load");
        repaintAll();
        return done();
    }
    if (action == "remove_plugin")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0) return fail ("valid channel and slot required");
        engine.removePlugin (ch, slot);
        repaintAll();
        return done();
    }
    if (action == "plugin_params" || action == "plugin_set_param")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0 || slot >= engine.channel (ch).slots.size())
            return fail ("valid channel and slot required");
        auto& sl = engine.channel (ch).slots[slot];
        if (sl.plugin == nullptr) return fail ("slot is empty or offline");
        auto params = sl.plugin->getParameters();
        if (action == "plugin_params")
        {
            const auto filter = stringProp (*po, "filter");
            const int limit = intProp (*po, "limit", 80);
            Array<var> list;
            int shown = 0;
            for (int i = 0; i < params.size() && (limit <= 0 || shown < limit); ++i)
            {
                auto* p = params[i];
                if (filter.isNotEmpty() && ! p->getName (64).containsIgnoreCase (filter)) continue;
                auto* o = new DynamicObject();
                o->setProperty ("index", i);
                o->setProperty ("name", p->getName (64));
                o->setProperty ("value", p->getValue());
                o->setProperty ("text", p->getText (p->getValue(), 64));
                list.add (var (o));
                ++shown;
            }
            auto* o = new DynamicObject();
            o->setProperty ("ok", true);
            o->setProperty ("plugin", sl.name);
            o->setProperty ("total", params.size());
            o->setProperty ("shown", shown);
            o->setProperty ("parameters", list);
            return var (o);
        }
        const auto want = stringProp (*po, "param");
        AudioProcessorParameter* target = nullptr;
        if (want.containsOnly ("0123456789"))
        {
            const int i = want.getIntValue() - 1;
            if (i >= 0 && i < params.size()) target = params[i];
        }
        else
        {
            for (auto* p : params)
                if (p->getName (64).equalsIgnoreCase (want)) { target = p; break; }
            if (target == nullptr)
                for (auto* p : params)
                    if (p->getName (64).containsIgnoreCase (want)) { target = p; break; }
        }
        if (target == nullptr) return fail ("parameter not found: " + want);
        float value = 0.0f;
        if (has (*po, "text"))
        {
            const auto text = stringProp (*po, "text");
            value = target->getValueForText (text);
            const auto shown = target->getText (value, 64).trim();
            const auto wanted = text.trim();
            const double wantedNum = wanted.getDoubleValue();
            const double shownNum = shown.getDoubleValue();
            const bool wantedIsNumber = wanted.isNotEmpty() && wanted.containsOnly ("0123456789.-+");
            const bool exact = shown.equalsIgnoreCase (wanted);
            const bool numeric = wantedIsNumber && std::abs (shownNum - wantedNum) <= juce::jmax (1.0e-4, std::abs (wantedNum) * 0.002);
            if (! exact && ! numeric)
            {
                // Many VST3s do not implement getValueForText; find the value that displays as asked.
                float best = value;
                double bestDiff = 1.0e9;
                bool foundText = false;
                for (int i = 0; i <= 256; ++i)
                {
                    const float v = (float) i / 256.0f;
                    const auto t = target->getText (v, 64).trim();
                    if (t.equalsIgnoreCase (wanted)) { best = v; foundText = true; break; }
                    if (wantedIsNumber)
                    {
                        const double n = t.getDoubleValue();
                        const double diff = std::abs (n - wantedNum);
                        if (diff < bestDiff) { bestDiff = diff; best = v; }
                    }
                }
                if (foundText) value = best;
                else if (bestDiff <= juce::jmax (1.0e-3, std::abs (wantedNum) * 0.01)) value = best;
                else return fail ("cannot convert text \"" + text + "\" for " + target->getName (64)
                                  + "; use @normalized 0..1");
            }
        }
        else if (has (*po, "norm")) value = floatProp (*po, "norm", 0.0f);
        else value = floatProp (*po, "value", target->getValue());
        target->setValueNotifyingHost (value);
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("param", target->getName (64));
        o->setProperty ("value", target->getValue());
        o->setProperty ("text", target->getText (target->getValue(), 64));
        repaintAll();
        return var (o);
    }
    if (action == "plugin_programs" || action == "plugin_set_program")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0 || slot >= engine.channel (ch).slots.size())
            return fail ("valid channel and slot required");
        auto& sl = engine.channel (ch).slots[slot];
        if (sl.plugin == nullptr) return fail ("slot is empty or offline");
        auto* plugin = sl.plugin.get();
        const int count = plugin->getNumPrograms();
        if (action == "plugin_programs")
        {
            const auto filter = stringProp (*po, "filter");
            const int limit = intProp (*po, "limit", 120);
            Array<var> list;
            int shown = 0;
            for (int i = 0; i < count && (limit <= 0 || shown < limit); ++i)
            {
                const auto name = plugin->getProgramName (i).trim();
                if (filter.isNotEmpty() && ! name.containsIgnoreCase (filter)) continue;
                auto* o = new DynamicObject();
                o->setProperty ("index", i + 1);
                o->setProperty ("name", name);
                o->setProperty ("current", i == plugin->getCurrentProgram());
                list.add (var (o));
                ++shown;
            }
            auto* o = new DynamicObject();
            o->setProperty ("ok", true);
            o->setProperty ("plugin", sl.name);
            o->setProperty ("current", plugin->getCurrentProgram() + 1);
            o->setProperty ("total", count);
            o->setProperty ("shown", shown);
            o->setProperty ("programs", list);
            return var (o);
        }
        const auto want = stringProp (*po, "program");
        int index = -1;
        if (want.containsOnly ("0123456789"))
        {
            const int i = want.getIntValue() - 1;
            if (i >= 0 && i < count) index = i;
        }
        else
        {
            for (int i = 0; i < count; ++i)
                if (plugin->getProgramName (i).equalsIgnoreCase (want)) { index = i; break; }
            if (index < 0)
                for (int i = 0; i < count; ++i)
                    if (plugin->getProgramName (i).containsIgnoreCase (want)) { index = i; break; }
        }
        if (index < 0) return fail ("program not found: " + want + (count == 0 ? " (plugin has no programs)" : ""));
        plugin->setCurrentProgram (index);
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("program", index + 1);
        o->setProperty ("name", plugin->getProgramName (index));
        o->setProperty ("total", count);
        repaintAll();
        return var (o);
    }
    if (action == "plugin_presets")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0 || slot >= engine.channel (ch).slots.size())
            return fail ("valid channel and slot required");
        auto& sl = engine.channel (ch).slots[slot];
        if (sl.plugin == nullptr) return fail ("slot is empty or offline");
        Array<var> list;
        const auto folder = engine.presetFolder (sl.desc);
        const auto files = folder.findChildFiles (File::findFiles, false, "*.lrpreset");
        for (const auto& f : files)
            list.add (f.getFileNameWithoutExtension());
        auto* o = new DynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("plugin", sl.name);
        o->setProperty ("presets", list);
        return var (o);
    }
    if (action == "open_editor")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0) return fail ("valid channel and slot required");
        rack.openEditor (ch, slot);
        return done();
    }
    if (action == "close_editor")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0) return fail ("valid channel and slot required");
        rack.closeEditor (ch, slot);
        return done();
    }
    if (action == "save_preset")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0) return fail ("valid channel and slot required");
        const auto name = stringProp (*po, "name");
        if (! engine.savePreset (ch, slot, name)) return fail ("could not save preset");
        return done();
    }
    if (action == "load_preset")
    {
        if (ch < 0 || ch >= engine.numChannels() || slot < 0 || slot >= engine.channel (ch).slots.size())
            return fail ("valid channel and slot required");
        auto& sl = engine.channel (ch).slots[slot];
        if (sl.plugin == nullptr) return fail ("slot is empty or offline");
        const auto path = stringProp (*po, "path");
        if (path.isEmpty()) return fail ("path required");
        File file (path);
        if (! file.existsAsFile())
        {
            for (const auto& candidate : engine.presetFolder (sl.desc).findChildFiles (File::findFiles, false, "*.lrpreset"))
                if (candidate.getFileNameWithoutExtension().equalsIgnoreCase (path)
                    || candidate.getFileName().equalsIgnoreCase (path))
                {
                    file = candidate;
                    break;
                }
        }
        if (! file.existsAsFile()) return fail ("preset not found: " + path);
        if (! engine.loadPreset (ch, slot, file)) return fail ("could not load preset");
        repaintAll();
        return done();
    }
    if (action == "move_plugin")
    {
        engine.movePlugin (intProp (*po, "fromChannel", ch), intProp (*po, "fromSlot", slot),
                           intProp (*po, "toChannel", ch), intProp (*po, "toSlot", slot));
        repaintAll();
        return done();
    }
    if (action == "copy_plugin")
    {
        if (! engine.copyPlugin (intProp (*po, "fromChannel", ch), intProp (*po, "fromSlot", slot),
                                 intProp (*po, "toChannel", ch), intProp (*po, "toSlot", slot)))
            return fail ("could not copy plugin");
        repaintAll();
        return done();
    }
    if (action == "open_inserts")
    {
        if (ch < 0 || ch >= engine.numChannels()) return fail ("valid channel required");
        mixer.showInsertList (ch, slot);
        return done();
    }
    if (action == "close_overlays")
    {
        PopupMenu::dismissAllActiveMenus();
        for (int i = getNumChildComponents(); --i >= 0;)
            if (auto* o = dynamic_cast<Overlay*> (getChildComponent (i)))
                o->close();
        rack.picker.reset();
        rack.chains.reset();
        return done();
    }
    if (action == "screenshot")
    {
        const auto path = stringProp (*po, "path", File::getSpecialLocation (File::tempDirectory)
                                                   .getChildFile ("liverig-automation.png").getFullPathName());
        auto image = createComponentSnapshot (getLocalBounds(), true, 1.0f);
        Rectangle<int> crop (intProp (*po, "x", 0), intProp (*po, "y", 0),
                             intProp (*po, "w", 0), intProp (*po, "h", 0));
        if (! crop.isEmpty()) image = image.getClippedImage (crop.getIntersection (image.getBounds()));
        const File file (path);
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        if (auto out = file.createOutputStream())
            PNGImageFormat().writeImageToStream (image, *out);
        auto* o = new DynamicObject();
        o->setProperty ("ok", file.existsAsFile());
        o->setProperty ("path", file.getFullPathName());
        if (! file.existsAsFile()) o->setProperty ("error", "could not write image");
        return var (o);
    }
    if (action == "save_rig")
    {
        const auto path = stringProp (*po, "path");
        if (path.isEmpty()) return fail ("path required");
        const File file (path);
        file.getParentDirectory().createDirectory();
        if (auto xml = engine.saveRig())
        {
            if (! xml->writeTo (file)) return fail ("could not write " + file.getFullPathName());
            setSessionFile (file);
            return done();
        }
        return fail ("could not build the rig XML");
    }
    if (action == "load_session")
    {
        const auto path = stringProp (*po, "path");
        if (path.isEmpty()) return fail ("path required");
        openSession (File (path));
        return done();
    }
    if (action == "quit")
    {
        JUCEApplication::getInstance()->systemRequestedQuit();
        return done();
    }
    return fail ("unknown action: " + action);
}

int MainComponent::automationChannelFor (const String& target) const
{
    const auto raw = target.trim();
    if (raw.isEmpty()) return -1;
    if (raw.startsWithChar ('#')) return raw.substring (1).getIntValue();
    if (raw.containsOnly ("0123456789")) return raw.getIntValue();
    const auto lower = raw.toLowerCase();
    if (lower == "main" || lower == "master" || lower == "lr") return engine.masterChannel();
    auto numberOf = [&] (const String& prefix) -> int
    {
        return lower.startsWith (prefix) ? lower.substring (prefix.length()).trim().getIntValue() : -1;
    };
    if (auto n = numberOf ("input "); n > 0)
        return n <= engine.visibleChannels ? engine.order[(size_t) (n - 1)] : -1;
    if (auto n = numberOf ("in "); n > 0)
        return n <= engine.visibleChannels ? engine.order[(size_t) (n - 1)] : -1;
    if (auto n = numberOf ("bus "); n > 0)
        return engine.busChannel (n - 1);
    if (auto n = numberOf ("aux "); n > 0)
        return engine.auxChannel (n - 1);
    if (auto n = numberOf ("mtx "); n > 0)
        return engine.matrixChannel (n - 1);
    if (auto n = numberOf ("matrix "); n > 0)
        return engine.matrixChannel (n - 1);

    std::vector<int> candidates;
    for (int row = 0; row < engine.visibleChannels; ++row) candidates.push_back (engine.order[(size_t) row]);
    for (int b = 0; b < engine.numBuses(); ++b) if (const int ch = engine.busChannel (b); ch >= 0) candidates.push_back (ch);
    for (int a = 0; a < engine.numAux(); ++a) if (const int ch = engine.auxChannel (a); ch >= 0) candidates.push_back (ch);
    for (int m = 0; m < engine.numMatrices(); ++m) if (const int ch = engine.matrixChannel (m); ch >= 0) candidates.push_back (ch);
    if (const int master = engine.masterChannel(); master >= 0) candidates.push_back (master);
    for (int ch : candidates)
        if (engine.channel (ch).name.equalsIgnoreCase (raw)) return ch;
    for (int ch : candidates)
        if (engine.channel (ch).name.containsIgnoreCase (raw)) return ch;
    return -1;
}

String MainComponent::automationRead (const String& what, const String& target, int limit)
{
    const auto kind = what.toLowerCase().trim();
    auto device = engine.deviceManager.getCurrentAudioDevice();
    auto chanLine = [&] (int ch) -> String
    {
        auto& c = engine.channel (ch);
        String s = "#" + String (ch) + " \"" + c.name + "\" " + kindOf (engine, ch)
                   + " in=" + String (c.inL.load()) + " out=" + String (c.outL.load())
                   + " g=" + gainText (c.gain.load()) + " m=" + String (c.mute.load() ? 1 : 0);
        if (c.pan.load() != 0.0f) s << " pan=" << String (c.pan.load(), 2);
        if (rack.isSelected (ch)) s << " sel=1";
        StringArray inserts;
        for (auto& sl : c.slots)
            if (! sl.isEmpty()) inserts.add (sl.name.isNotEmpty() ? sl.name : (sl.offline != nullptr ? "OFFLINE" : "?"));
        if (! inserts.isEmpty()) s << " ins=" << inserts.joinIntoString ("/");
        return s;
    };
    auto isKind = [&] (int ch, const String& k)
    {
        if (k == "track" || k == "tracks") return kindOf (engine, ch) == "track";
        if (k == "bus" || k == "buses") return kindOf (engine, ch) == "bus";
        if (k == "aux") return kindOf (engine, ch) == "aux";
        if (k == "matrix" || k == "mtx") return kindOf (engine, ch) == "matrix";
        if (k == "master" || k == "main") return kindOf (engine, ch) == "master";
        return false;
    };

    if (kind == "overview")
    {
        String s;
        s << "session=" << (sessionFile == File() ? "-" : sessionFile.getFileNameWithoutExtension())
          << " audio=" << (device != nullptr ? device->getName() : "-");
        if (device != nullptr)
            s << " rate=" << String (roundToInt (device->getCurrentSampleRate()))
              << " block=" << device->getCurrentBufferSizeSamples();
        s << " ch=" << engine.visibleChannels << " bus=" << engine.numBuses()
          << " aux=" << engine.numAux() << " mtx=" << engine.numMatrices()
          << " sel=" << rack.selectedCount()
          << " mixer=" << (mixerShown ? 1 : 0) << " gainmode=" << (gainMode ? 1 : 0)
          << " ui24r=" << (ui24r != nullptr && ui24r->isConnected() ? 1 : 0)
          << " dsp=" << roundToInt (engine.deviceManager.getCpuUsage() * 100.0) << "%";
        if (ui24r != nullptr && ui24r->isConnected()) s << " console=" << ui24r->currentIp();
        return s;
    }

    if (kind == "channels" || kind == "ls")
    {
        std::vector<int> channels;
        for (int row = 0; row < engine.visibleChannels; ++row) channels.push_back (engine.order[(size_t) row]);
        for (int b = 0; b < engine.numBuses(); ++b) if (const int ch = engine.busChannel (b); ch >= 0) channels.push_back (ch);
        for (int a = 0; a < engine.numAux(); ++a) if (const int ch = engine.auxChannel (a); ch >= 0) channels.push_back (ch);
        for (int m = 0; m < engine.numMatrices(); ++m) if (const int ch = engine.matrixChannel (m); ch >= 0) channels.push_back (ch);
        if (const int master = engine.masterChannel(); master >= 0) channels.push_back (master);

        const bool targetIsKind = target == "track" || target == "tracks" || target == "bus" || target == "buses"
                                  || target == "aux" || target == "matrix" || target == "mtx"
                                  || target == "master" || target == "main";
        StringArray lines;
        const int maxLines = limit > 0 ? limit : 40;
        for (int ch : channels)
        {
            if (target.isNotEmpty())
            {
                if (targetIsKind && ! isKind (ch, target)) continue;
                if (! targetIsKind && ! engine.channel (ch).name.containsIgnoreCase (target)) continue;
            }
            lines.add (chanLine (ch));
            if (lines.size() >= maxLines) break;
        }
        return lines.isEmpty() ? "no channels" : lines.joinIntoString ("\n");
    }

    if (kind == "channel")
    {
        const int ch = automationChannelFor (target);
        if (ch < 0) return "ERR unknown target: " + target;
        auto& c = engine.channel (ch);
        String s = chanLine (ch) + "\n";
        for (int i = 0; i < c.slots.size(); ++i)
        {
            auto& sl = c.slots[i];
            if (sl.isEmpty()) continue;
            s << "slot " << (i + 1) << "=" << sl.name
              << " bypass=" << (sl.bypass.load() ? 1 : 0) << " mix=" << String (sl.mix.load(), 2);
            if (sl.offline != nullptr) s << " offline=1";
            s << "\n";
        }
        for (int b = 0; b < engine.numBuses(); ++b)
        {
            const float level = c.sends[(size_t) b].load();
            if (level > 0.0f)
                s << "send bus" << (b + 1) << "=" << gainText (level)
                  << (c.sendPre[(size_t) b].load() ? " pre" : " post") << "\n";
        }
        for (int a = 0; a < engine.numAux(); ++a)
            if (c.auxSendOn[(size_t) a].load())
                s << "send aux" << (a + 1) << "=" << gainText (c.auxSends[(size_t) a].load())
                  << (c.auxSendPre[(size_t) a].load() ? " pre" : " post")
                  << (c.auxSendMute[(size_t) a].load() ? " mute" : "") << "\n";
        for (int m = 0; m < engine.numMatrices(); ++m)
        {
            const float level = c.matrixSends[(size_t) m].load();
            if (level > 0.0f)
                s << "send mtx" << (m + 1) << "=" << gainText (level)
                  << (c.matrixSendPre[(size_t) m].load() ? " pre" : " post") << "\n";
        }
        if (ui24r != nullptr && ui24r->isConnected())
        {
            const int inL = c.inL.load();
            if (inL >= 10 && inL < 32)
            {
                const int hw = inL - 9;
                s << "console hw" << hw << "=";
                s << (ui24r->hasGain (hw) ? String (roundToInt (ui24r->gainDb (hw))) + "dB" : "?") << "\n";
            }
        }
        return s.trimEnd();
    }

    if (kind == "groups")
    {
        StringArray lines;
        for (int g = 0; g < engine.numGroups(); ++g)
        {
            auto& grp = engine.group (g);
            StringArray members;
            for (int m : grp.members) members.add ("#" + String (m));
            lines.add ("g" + String (g) + " \"" + grp.name + "\" db=" + String (grp.db, 1)
                       + " members=" + members.joinIntoString (","));
        }
        return lines.isEmpty() ? "no groups" : lines.joinIntoString ("\n");
    }
    if (kind == "mute" || kind == "mutegroups")
    {
        StringArray lines;
        for (int g = 0; g < engine.numMuteGroups(); ++g)
        {
            auto& grp = engine.muteGroup (g);
            StringArray members;
            for (int m : grp.members) members.add ("#" + String (m));
            lines.add ("mg" + String (g) + " \"" + grp.name + "\" active=" + String (grp.active ? 1 : 0)
                       + " members=" + members.joinIntoString (","));
        }
        return lines.isEmpty() ? "no mute groups" : lines.joinIntoString ("\n");
    }
    if (kind == "console" || kind == "ui24r")
    {
        if (ui24r == nullptr) return "no console adapter";
        String s = "connected=" + String (ui24r->isConnected() ? 1 : 0)
                   + " ip=" + ui24r->currentIp() + " status=\"" + ui24r->status() + "\"";
        for (int i = 1; i <= 22; ++i)
            if (ui24r->hasGain (i))
                s << " in" << i << "=" << roundToInt (ui24r->gainDb (i));
        return s;
    }
    if (kind == "overlays")
    {
        StringArray lines;
        for (int i = 0; i < getNumChildComponents(); ++i)
            if (auto* o = dynamic_cast<Overlay*> (getChildComponent (i)); o != nullptr && o->isVisible())
                lines.add ("\"" + o->titleText() + "\"");
        return lines.isEmpty() ? "none" : lines.joinIntoString ("\n");
    }
    if (kind == "profiles")
        return "console profiles=" + String ((int) ConsoleCatalog::all().size());
    if (kind == "recorder")
        return "recording=" + String (engine.recorder.isRecording() ? 1 : 0)
               + " samples=" + String (engine.recorder.samplesRecorded())
               + " dropped=" + String (engine.recorder.droppedBlocks())
               + " folder=\"" + engine.recorder.takeFolder().getFullPathName() + "\"";
    if (kind == "plugins" || kind == "vsts")
    {
        StringArray lines;
        const int maxLines = limit > 0 ? limit : 40;
        for (const auto& d : engine.knownPlugins.getTypes())
        {
            if (target.isNotEmpty() && ! d.name.containsIgnoreCase (target)
                && ! d.manufacturerName.containsIgnoreCase (target)) continue;
            lines.add (d.name + " [" + d.pluginFormatName + "]"
                       + (d.manufacturerName.isNotEmpty() ? " " + d.manufacturerName : String()));
            if (lines.size() >= maxLines) break;
        }
        return lines.isEmpty() ? "no plugins" : lines.joinIntoString ("\n");
    }
    return "ERR unknown read type; use overview|channels|channel|groups|mute|console|overlays|profiles|recorder|plugins";
}

String MainComponent::automationCommand (const String& script)
{
    StringArray out;
    for (auto& line : commandLines (script))
    {
        auto t = commandTokens (line);
        if (t.isEmpty()) continue;
        const auto cmd = t[0].toLowerCase();
        auto arg = [&] (int i, const String& def = {}) { return i < t.size() ? t[i] : def; };
        auto argInt = [&] (int i, int def) { return i < t.size() ? t[i].getIntValue() : def; };
        auto argFloat = [&] (int i, float def) { return i < t.size() ? t[i].getFloatValue() : def; };
        auto run = [this] (const String& name, std::function<void (DynamicObject&)> fill) -> var
        {
            auto* p = new DynamicObject();
            fill (*p);
            auto* r = new DynamicObject();
            r->setProperty ("action", name);
            r->setProperty ("params", var (p));
            return automationAction (var (r));
        };
        auto resultText = [] (const var& r) -> String
        {
            if (auto* o = r.getDynamicObject())
            {
                if (! (bool) o->getProperty ("ok"))
                    return "ERR " + o->getProperty ("error").toString();
                if (o->hasProperty ("channel")) return "ok #" + o->getProperty ("channel").toString();
                if (o->hasProperty ("group")) return "ok g" + o->getProperty ("group").toString();
                if (o->hasProperty ("view")) return "ok v" + o->getProperty ("view").toString();
                if (o->hasProperty ("text")) return o->getProperty ("text").toString();
                if (o->hasProperty ("input")) return "ok in" + o->getProperty ("input").toString()
                                                     + "=" + String (roundToInt ((double) o->getProperty ("db")));
            }
            return "ok";
        };

        if (cmd == "help" || cmd == "?") { out.add (commandHelp()); continue; }
        if (cmd == "read")
        {
            out.add (automationRead (arg (1, "overview"), arg (2), argInt (3, 0)));
            continue;
        }
        if (cmd == "ls")
        {
            const auto filter = arg (1);
            const int lim = argInt (2, 0);
            out.add (automationRead ("channels", filter, lim));
            continue;
        }
        if (cmd == "sel" || cmd == "select")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            const auto mode = arg (2, "replace");
            out.add (resultText (run ("select", [ch, mode] (DynamicObject& p)
            {
                p.setProperty ("channel", ch);
                p.setProperty ("mode", mode);
            })));
            continue;
        }
        if (cmd == "gain" || cmd == "g")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            const float db = argFloat (2, 0.0f);
            out.add (resultText (run ("set_gain", [ch, db] (DynamicObject& p)
            {
                p.setProperty ("channel", ch); p.setProperty ("db", db);
            })));
            continue;
        }
        if (cmd == "pan" || cmd == "p")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            const float v = argFloat (2, 0.0f);
            out.add (resultText (run ("set_pan", [ch, v] (DynamicObject& p)
            {
                p.setProperty ("channel", ch); p.setProperty ("pan", v);
            })));
            continue;
        }
        if (cmd == "mute" || cmd == "m")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            const bool on = argInt (2, 1) != 0;
            out.add (resultText (run ("set_mute", [ch, on] (DynamicObject& p)
            {
                p.setProperty ("channel", ch); p.setProperty ("on", on);
            })));
            continue;
        }
        if (cmd == "pafl")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            const bool on = argInt (2, 1) != 0;
            out.add (resultText (run ("set_pafl", [ch, on] (DynamicObject& p)
            {
                p.setProperty ("channel", ch); p.setProperty ("on", on);
            })));
            continue;
        }
        if (cmd == "clrpafl") { out.add (resultText (run ("clear_pafl", [] (DynamicObject&) {}))); continue; }
        if (cmd == "send")
        {
            const int ch = automationChannelFor (arg (1));
            const int bus = argInt (2, 0) - 1;
            if (ch < 0 || bus < 0 || bus >= engine.numBuses()) { out.add ("ERR invalid target/bus"); continue; }
            const float db = argFloat (3, -100.0f);
            const bool pre = arg (4, "post") == "pre";
            out.add (resultText (run ("set_send", [ch, bus, db, pre] (DynamicObject& p)
            {
                p.setProperty ("channel", ch); p.setProperty ("bus", bus);
                p.setProperty ("db", db); p.setProperty ("pre", pre);
            })));
            continue;
        }
        if (cmd == "auxsend")
        {
            const int ch = automationChannelFor (arg (1));
            const int aux = argInt (2, 0) - 1;
            if (ch < 0 || aux < 0 || aux >= engine.numAux()) { out.add ("ERR invalid target/aux"); continue; }
            const float db = argFloat (3, -100.0f);
            const bool pre = arg (4, "post") == "pre";
            out.add (resultText (run ("set_aux_send", [ch, aux, db, pre] (DynamicObject& p)
            {
                p.setProperty ("channel", ch); p.setProperty ("aux", aux);
                p.setProperty ("db", db); p.setProperty ("pre", pre); p.setProperty ("on", true);
            })));
            continue;
        }
        if (cmd == "mtxsend" || cmd == "matrixsend")
        {
            const int ch = automationChannelFor (arg (1));
            const int mtx = argInt (2, 0) - 1;
            if (ch < 0 || mtx < 0 || mtx >= engine.numMatrices()) { out.add ("ERR invalid target/matrix"); continue; }
            const float db = argFloat (3, -100.0f);
            const bool pre = arg (4, "post") == "pre";
            out.add (resultText (run ("set_matrix_send", [ch, mtx, db, pre] (DynamicObject& p)
            {
                p.setProperty ("channel", ch); p.setProperty ("matrix", mtx);
                p.setProperty ("db", db); p.setProperty ("pre", pre);
            })));
            continue;
        }
        if (cmd == "sof")
        {
            if (arg (1) == "main") out.add (resultText (run ("set_sof", [] (DynamicObject& p) { p.setProperty ("bus", -1); })));
            else if (arg (1) == "bus") out.add (resultText (run ("set_sof", [n = argInt (2, 0) - 1] (DynamicObject& p) { p.setProperty ("bus", n); })));
            else if (arg (1) == "mtx" || arg (1) == "matrix") out.add (resultText (run ("set_sof", [n = argInt (2, 0) - 1] (DynamicObject& p) { p.setProperty ("matrix", n); })));
            else out.add ("ERR use sof main|bus N|mtx N");
            continue;
        }
        if (cmd == "showmixer")
        {
            out.add (resultText (run ("show_mixer", [on = argInt (1, 1) != 0] (DynamicObject& p) { p.setProperty ("on", on); })));
            continue;
        }
        if (cmd == "add")
        {
            const auto kindName = arg (1, "track");
            StringArray words;
            for (int i = 2; i < t.size(); ++i) words.add (t[i]);
            out.add (resultText (run ("add", [kindName, name = words.joinIntoString (" ")] (DynamicObject& p)
            {
                p.setProperty ("kind", kindName);
                if (name.isNotEmpty()) p.setProperty ("name", name);
            })));
            continue;
        }
        if (cmd == "rm" || cmd == "remove")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            out.add (resultText (run ("remove", [ch] (DynamicObject& p) { p.setProperty ("channel", ch); })));
            continue;
        }
        if (cmd == "ren" || cmd == "rename")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            StringArray words;
            for (int i = 2; i < t.size(); ++i) words.add (t[i]);
            out.add (resultText (run ("rename", [ch, name = words.joinIntoString (" ")] (DynamicObject& p)
            { p.setProperty ("channel", ch); p.setProperty ("name", name); })));
            continue;
        }
        if (cmd == "colour" || cmd == "color")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            out.add (resultText (run ("colour", [ch, c = argInt (2, 0)] (DynamicObject& p)
            { p.setProperty ("channel", ch); p.setProperty ("colour", c); })));
            continue;
        }
        if (cmd == "io")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            out.add (resultText (run ("set_io", [ch, a = argInt (2, -1), b = argInt (3, -1), c = argInt (4, -1), d = argInt (5, -1)] (DynamicObject& p)
            {
                p.setProperty ("channel", ch); p.setProperty ("inL", a); p.setProperty ("inR", b);
                p.setProperty ("outL", c); p.setProperty ("outR", d);
            })));
            continue;
        }
        if (cmd == "stereo" || cmd == "dualout")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            const bool on = argInt (2, 1) != 0;
            out.add (resultText (run ("set_channel", [ch, on, stereo = cmd == "stereo"] (DynamicObject& p)
            {
                p.setProperty ("channel", ch);
                p.setProperty (stereo ? "stereo" : "dualOut", on);
            })));
            continue;
        }
        if (cmd == "clear" || cmd == "reset")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            out.add (resultText (run ("set_channel", [ch, reset = cmd == "reset"] (DynamicObject& p)
            {
                p.setProperty ("channel", ch);
                p.setProperty (reset ? "reset" : "clear", true);
            })));
            continue;
        }
        if (cmd == "move")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            int row = -1;
            for (int i = 0; i < engine.visibleChannels; ++i) if (engine.order[(size_t) i] == ch) { row = i; break; }
            out.add (resultText (run ("move_row", [row, to = argInt (2, 1) - 1] (DynamicObject& p)
            { p.setProperty ("fromRow", row); p.setProperty ("toRow", to); })));
            continue;
        }
        if (cmd == "duplicate") { out.add (resultText (run ("duplicate_selected", [] (DynamicObject&) {}))); continue; }
        if (cmd == "selectall") { out.add (resultText (run ("select_all", [] (DynamicObject&) {}))); continue; }
        if (cmd == "clearsel") { out.add (resultText (run ("clear_selection", [] (DynamicObject&) {}))); continue; }
        if (cmd == "bus")
        {
            const auto sub = arg (1);
            if (sub == "add") out.add (resultText (run ("add", [] (DynamicObject& p) { p.setProperty ("kind", "bus"); })));
            else if (sub == "rm" || sub == "remove")
            {
                const int ch = engine.busChannel (argInt (2, 0) - 1);
                out.add (resultText (run ("remove", [ch] (DynamicObject& p) { p.setProperty ("channel", ch); })));
            }
            else if (sub == "stereo") out.add (resultText (run ("set_bus", [n = argInt (2, 0) - 1, on = argInt (3, 1) != 0] (DynamicObject& p)
            { p.setProperty ("bus", n); p.setProperty ("stereo", on); })));
            else if (sub == "pre") out.add (resultText (run ("set_bus", [n = argInt (2, 0) - 1, on = argInt (3, 1) != 0] (DynamicObject& p)
            { p.setProperty ("bus", n); p.setProperty ("pre", on); })));
            else out.add ("ERR bus add|rm|stereo|pre");
            continue;
        }
        if (cmd == "aux")
        {
            const auto sub = arg (1);
            if (sub == "add") out.add (resultText (run ("add", [] (DynamicObject& p) { p.setProperty ("kind", "aux"); })));
            else if (sub == "rm" || sub == "remove")
            {
                const int ch = engine.auxChannel (argInt (2, 0) - 1);
                out.add (resultText (run ("remove", [ch] (DynamicObject& p) { p.setProperty ("channel", ch); })));
            }
            else out.add ("ERR aux add|rm");
            continue;
        }
        if (cmd == "mtx" || cmd == "matrix")
        {
            const auto sub = arg (1);
            if (sub == "add") out.add (resultText (run ("add", [] (DynamicObject& p) { p.setProperty ("kind", "matrix"); })));
            else if (sub == "rm" || sub == "remove")
            {
                const int ch = engine.matrixChannel (argInt (2, 0) - 1);
                out.add (resultText (run ("remove", [ch] (DynamicObject& p) { p.setProperty ("channel", ch); })));
            }
            else out.add ("ERR mtx add|rm");
            continue;
        }
        if (cmd == "group")
        {
            const auto sub = arg (1);
            if (sub == "add")
            {
                auto r = run ("add_group", [] (DynamicObject&) {});
                if (arg (2).isNotEmpty())
                {
                    const int g = (int) r.getDynamicObject()->getProperty ("group");
                    run ("rename_group", [g, name = arg (2)] (DynamicObject& p) { p.setProperty ("group", g); p.setProperty ("name", name); });
                }
                out.add (resultText (r));
            }
            else if (sub == "rm" || sub == "remove") out.add (resultText (run ("remove_group", [g = argInt (2, 0) - 1] (DynamicObject& p) { p.setProperty ("group", g); })));
            else if (sub == "rename")
            {
                StringArray words; for (int i = 3; i < t.size(); ++i) words.add (t[i]);
                out.add (resultText (run ("rename_group", [g = argInt (2, 0) - 1, name = words.joinIntoString (" ")] (DynamicObject& p)
                { p.setProperty ("group", g); p.setProperty ("name", name); })));
            }
            else if (sub == "member") out.add (resultText (run ("group_member", [g = argInt (2, 0) - 1, ch = automationChannelFor (arg (3))] (DynamicObject& p)
            { p.setProperty ("group", g); p.setProperty ("channel", ch); })));
            else if (sub == "db") out.add (resultText (run ("set_group_db", [g = argInt (2, 0) - 1, db = argFloat (3, 0)] (DynamicObject& p)
            { p.setProperty ("group", g); p.setProperty ("db", db); })));
            else out.add ("ERR group add|rm|rename|member|db");
            continue;
        }
        if (cmd == "mutegroup" || cmd == "mg")
        {
            const auto sub = arg (1);
            if (sub == "add") out.add (resultText (run ("add_mute_group", [] (DynamicObject&) {})));
            else if (sub == "rm" || sub == "remove") out.add (resultText (run ("remove_mute_group", [g = argInt (2, 0) - 1] (DynamicObject& p) { p.setProperty ("group", g); })));
            else if (sub == "member") out.add (resultText (run ("mute_group_member", [g = argInt (2, 0) - 1, ch = automationChannelFor (arg (3))] (DynamicObject& p)
            { p.setProperty ("group", g); p.setProperty ("channel", ch); })));
            else if (sub == "active") out.add (resultText (run ("mute_group_active", [g = argInt (2, 0) - 1, on = argInt (3, 1) != 0] (DynamicObject& p)
            { p.setProperty ("group", g); p.setProperty ("on", on); })));
            else if (sub == "rename")
            {
                StringArray words; for (int i = 3; i < t.size(); ++i) words.add (t[i]);
                out.add (resultText (run ("rename_mute_group", [g = argInt (2, 0) - 1, name = words.joinIntoString (" ")] (DynamicObject& p)
                { p.setProperty ("group", g); p.setProperty ("name", name); })));
            }
            else out.add ("ERR mutegroup add|rm|member|active|rename");
            continue;
        }
        if (cmd == "view")
        {
            const auto sub = arg (1);
            if (sub == "add") out.add (resultText (run ("add_view", [name = arg (2)] (DynamicObject& p) { p.setProperty ("name", name); })));
            else if (sub == "rm" || sub == "remove") out.add (resultText (run ("remove_view", [v = argInt (2, 0) - 1] (DynamicObject& p) { p.setProperty ("view", v); })));
            else if (sub == "use") out.add (resultText (run ("use_view", [v = argInt (2, 0) - 1] (DynamicObject& p) { p.setProperty ("view", v); })));
            else if (sub == "item") out.add (resultText (run ("view_item", [v = argInt (2, 0) - 1, k = argInt (3, 0), i = argInt (4, -1)] (DynamicObject& p)
            { p.setProperty ("view", v); p.setProperty ("kind", k); p.setProperty ("index", i); })));
            else out.add ("ERR view add|rm|use|item");
            continue;
        }
        if (cmd == "paflmult")
        {
            out.add (resultText (run ("set_pafl_options", [on = argInt (1, 1) != 0] (DynamicObject& p) { p.setProperty ("multiple", on); })));
            continue;
        }
        if (cmd == "paflout")
        {
            out.add (resultText (run ("set_pafl_options", [l = argInt (1, -1), r = argInt (2, -1)] (DynamicObject& p)
            { p.setProperty ("outL", l); p.setProperty ("outR", r); })));
            continue;
        }
        if (cmd == "recorder")
        {
            const auto sub = arg (1);
            if (sub == "stop") out.add (resultText (run ("recorder_stop", [] (DynamicObject&) {})));
            else if (sub == "status") out.add (automationRead ("recorder", {}, 0));
            else if (sub == "start")
            {
                Array<var> inputs;
                for (int i = 3; i < t.size(); ++i) inputs.add (t[i].getIntValue());
                out.add (resultText (run ("recorder_start", [folder = arg (2), inputs] (DynamicObject& p)
                { p.setProperty ("folder", folder); p.setProperty ("inputs", inputs); })));
            }
            else out.add ("ERR recorder start <folder> <input...>|stop|status");
            continue;
        }
        if (cmd == "audio")
        {
            const auto sub = arg (1);
            if (sub == "list" || sub.isEmpty()) out.add (automationRead ("overview", {}, 0));
            else if (sub == "set") out.add (resultText (run ("set_audio_device", [type = arg (2), in = arg (3), outName = arg (4), rate = arg (5).getDoubleValue(), buffer = argInt (6, 0)] (DynamicObject& p)
            {
                p.setProperty ("type", type); p.setProperty ("input", in); p.setProperty ("output", outName);
                if (rate > 0) p.setProperty ("rate", rate);
                if (buffer > 0) p.setProperty ("buffer", buffer);
            })));
            else out.add ("ERR audio list|set <type> <input> <output> [rate] [buffer]");
            continue;
        }
        if (cmd == "chain")
        {
            const int ch = automationChannelFor (arg (2));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (2)); continue; }
            if (arg (1) == "save")
            {
                StringArray words; for (int i = 3; i < t.size(); ++i) words.add (t[i]);
                const auto name = words.joinIntoString (" ");
                out.add (engine.saveChain (ch, name) ? "ok" : "ERR could not save chain");
            }
            else if (arg (1) == "load")
            {
                StringArray words; for (int i = 3; i < t.size(); ++i) words.add (t[i]);
                const auto name = words.joinIntoString (" ");
                auto file = engine.chainFolder().getChildFile (name.endsWith (".liverig") ? name : name + ".liverig");
                if (! file.existsAsFile()) { out.add ("ERR chain not found: " + name); continue; }
                StringArray errors;
                engine.loadChain (ch, file, errors);
                out.add (errors.isEmpty() ? "ok" : "ERR " + errors.joinIntoString ("; "));
                rack.changed();
                mixer.repaint();
            }
            else out.add ("ERR chain save|load <target> <name>");
            continue;
        }
        if (cmd == "do")
        {
            const auto action = arg (1);
            StringArray words; for (int i = 2; i < t.size(); ++i) words.add (t[i]);
            auto* root = new DynamicObject();
            root->setProperty ("action", action);
            if (words.size() > 0) root->setProperty ("params", JSON::parse (words.joinIntoString (" ")));
            out.add (resultText (automationAction (var (root))));
            continue;
        }
        if (cmd == "plugin")
        {
            const int ch = automationChannelFor (arg (2));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (2)); continue; }
            const auto sub = arg (1);
            if (sub == "load")
            {
                const int slot = argInt (3, 1) - 1;
                StringArray words; for (int i = 4; i < t.size(); ++i) words.add (t[i]);
                out.add (resultText (run ("load_plugin", [ch, slot, name = words.joinIntoString (" ")] (DynamicObject& p)
                { p.setProperty ("channel", ch); p.setProperty ("slot", slot); p.setProperty ("name", name); })));
            }
            else if (sub == "rm" || sub == "remove")
                out.add (resultText (run ("remove_plugin", [ch, slot = argInt (3, 1) - 1] (DynamicObject& p)
                { p.setProperty ("channel", ch); p.setProperty ("slot", slot); })));
            else if (sub == "mv" || sub == "move")
            {
                const int to = automationChannelFor (arg (4));
                out.add (resultText (run ("move_plugin", [ch, from = argInt (3, 1) - 1, to, toSlot = argInt (5, 1) - 1] (DynamicObject& p)
                {
                    p.setProperty ("fromChannel", ch); p.setProperty ("fromSlot", from);
                    p.setProperty ("toChannel", to); p.setProperty ("toSlot", toSlot);
                })));
            }
            else if (sub == "cp" || sub == "copy")
            {
                const int to = automationChannelFor (arg (4));
                out.add (resultText (run ("copy_plugin", [ch, from = argInt (3, 1) - 1, to, toSlot = argInt (5, 1) - 1] (DynamicObject& p)
                {
                    p.setProperty ("fromChannel", ch); p.setProperty ("fromSlot", from);
                    p.setProperty ("toChannel", to); p.setProperty ("toSlot", toSlot);
                })));
            }
            else if (sub == "params" || sub == "param")
            {
                const int slot = argInt (3, 1) - 1;
                const auto a4 = arg (4);
                String filter;
                int limit = 80;
                if (a4.isNotEmpty())
                {
                    if (a4.containsOnly ("0123456789")) limit = a4.getIntValue();
                    else filter = a4;
                }
                if (arg (5).containsOnly ("0123456789")) limit = argInt (5, 80);
                auto r = run ("plugin_params", [ch, slot, filter, limit] (DynamicObject& p)
                {
                    p.setProperty ("channel", ch); p.setProperty ("slot", slot);
                    if (filter.isNotEmpty()) p.setProperty ("filter", filter);
                    p.setProperty ("limit", limit);
                });
                if (auto* o = r.getDynamicObject(); o != nullptr && (bool) o->getProperty ("ok"))
                {
                    out.add ("plugin " + o->getProperty ("plugin").toString()
                             + " params " + o->getProperty ("shown").toString()
                             + "/" + o->getProperty ("total").toString());
                    if (auto* list = o->getProperty ("parameters").getArray())
                        for (const auto& pv : *list)
                            if (auto* p = pv.getDynamicObject())
                                out.add ("p" + String ((int) p->getProperty ("index") + 1) + " \""
                                         + p->getProperty ("name").toString() + "\" "
                                         + p->getProperty ("text").toString() + " @"
                                         + String ((double) p->getProperty ("value"), 3));
                }
                else out.add (resultText (r));
            }
            else if (sub == "programs")
            {
                const int slot = argInt (3, 1) - 1;
                const auto a4 = arg (4);
                String filter;
                int limit = 120;
                if (a4.isNotEmpty())
                {
                    if (a4.containsOnly ("0123456789")) limit = a4.getIntValue();
                    else filter = a4;
                }
                if (arg (5).containsOnly ("0123456789")) limit = argInt (5, 120);
                auto r = run ("plugin_programs", [ch, slot, filter, limit] (DynamicObject& p)
                {
                    p.setProperty ("channel", ch); p.setProperty ("slot", slot);
                    if (filter.isNotEmpty()) p.setProperty ("filter", filter);
                    p.setProperty ("limit", limit);
                });
                if (auto* o = r.getDynamicObject(); o != nullptr && (bool) o->getProperty ("ok"))
                {
                    out.add ("programs " + o->getProperty ("shown").toString() + "/"
                             + o->getProperty ("total").toString() + " current="
                             + o->getProperty ("current").toString());
                    if (auto* list = o->getProperty ("programs").getArray())
                        for (const auto& pv : *list)
                            if (auto* p = pv.getDynamicObject())
                                out.add ("pr" + p->getProperty ("index").toString() + " \""
                                         + p->getProperty ("name").toString() + "\""
                                         + ((bool) p->getProperty ("current") ? " *" : ""));
                }
                else out.add (resultText (r));
            }
            else if (sub == "program")
            {
                const int slot = argInt (3, 1) - 1;
                StringArray words; for (int i = 4; i < t.size(); ++i) words.add (t[i]);
                out.add (resultText (run ("plugin_set_program", [ch, slot, program = words.joinIntoString (" ")] (DynamicObject& p)
                { p.setProperty ("channel", ch); p.setProperty ("slot", slot); p.setProperty ("program", program); })));
            }
            else if (sub == "presets")
            {
                const int slot = argInt (3, 1) - 1;
                auto r = run ("plugin_presets", [ch, slot] (DynamicObject& p)
                { p.setProperty ("channel", ch); p.setProperty ("slot", slot); });
                if (auto* o = r.getDynamicObject(); o != nullptr && (bool) o->getProperty ("ok"))
                {
                    if (auto* list = o->getProperty ("presets").getArray())
                    {
                        if (list->isEmpty()) out.add ("no presets");
                        else for (const auto& pv : *list) out.add ("preset \"" + pv.toString() + "\"");
                    }
                    else out.add ("no presets");
                }
                else out.add (resultText (r));
            }
            else if (sub == "set")
            {
                const int slot = argInt (3, 1) - 1;
                const auto param = arg (4);
                StringArray words;
                for (int i = 5; i < t.size(); ++i) words.add (t[i]);
                auto value = words.joinIntoString (" ");
                auto r = run ("plugin_set_param", [ch, slot, param, value] (DynamicObject& p)
                {
                    p.setProperty ("channel", ch); p.setProperty ("slot", slot); p.setProperty ("param", param);
                    if (value.startsWith ("@")) p.setProperty ("norm", value.substring (1).getFloatValue());
                    else p.setProperty ("text", value);
                });
                out.add (resultText (r));
            }
            else if (sub == "bypass" || sub == "mix" || sub == "sidechain")
            {
                const int slot = argInt (3, 1) - 1;
                const auto value = arg (4);
                out.add (resultText (run ("set_slot", [ch, slot, sub, value] (DynamicObject& p)
                {
                    p.setProperty ("channel", ch); p.setProperty ("slot", slot);
                    if (sub == "bypass") p.setProperty ("bypass", value != "0");
                    else if (sub == "mix") p.setProperty ("mix", value.getFloatValue());
                    else p.setProperty ("sidechain", value == "off" ? -1 : value.getIntValue() - 1);
                })));
            }
            else if (sub == "editor")
            {
                const int slot = argInt (3, 1) - 1;
                out.add (resultText (run ("open_editor", [ch, slot] (DynamicObject& p)
                { p.setProperty ("channel", ch); p.setProperty ("slot", slot); })));
            }
            else if (sub == "close")
            {
                const int slot = argInt (3, 1) - 1;
                out.add (resultText (run ("close_editor", [ch, slot] (DynamicObject& p)
                { p.setProperty ("channel", ch); p.setProperty ("slot", slot); })));
            }
            else if (sub == "preset")
            {
                const int slot = argInt (3, 1) - 1;
                const auto action = arg (4);
                if (action == "save")
                {
                    StringArray words; for (int i = 5; i < t.size(); ++i) words.add (t[i]);
                    out.add (resultText (run ("save_preset", [ch, slot, name = words.joinIntoString (" ")] (DynamicObject& p)
                    { p.setProperty ("channel", ch); p.setProperty ("slot", slot); p.setProperty ("name", name); })));
                }
                else if (action == "load")
                {
                    StringArray words; for (int i = 5; i < t.size(); ++i) words.add (t[i]);
                    out.add (resultText (run ("load_preset", [ch, slot, path = words.joinIntoString (" ")] (DynamicObject& p)
                    { p.setProperty ("channel", ch); p.setProperty ("slot", slot); p.setProperty ("path", path); })));
                }
                else out.add ("ERR plugin preset save|load <target> <slot> <name|path>");
            }
            else out.add ("ERR plugin load|rm|mv|cp|params|set|programs|program|presets|bypass|mix|sidechain|editor|close|preset");
            continue;
        }
        if (cmd == "inserts")
        {
            const int ch = automationChannelFor (arg (1));
            if (ch < 0) { out.add ("ERR unknown target: " + arg (1)); continue; }
            out.add (resultText (run ("open_inserts", [ch] (DynamicObject& p) { p.setProperty ("channel", ch); })));
            continue;
        }
        if (cmd == "close") { out.add (resultText (run ("close_overlays", [] (DynamicObject&) {}))); continue; }
        if (cmd == "gainmode")
        {
            out.add (resultText (run ("gain_mode", [on = argInt (1, 1) != 0] (DynamicObject& p) { p.setProperty ("on", on); })));
            continue;
        }
        if (cmd == "console")
        {
            const auto sub = arg (1, "show");
            if (sub == "show") out.add (automationRead ("console", {}, 0));
            else if (sub == "off") out.add (resultText (run ("ui24_disconnect", [] (DynamicObject&) {})));
            else if (sub == "connect") out.add (resultText (run ("ui24_connect", [ip = arg (2, "192.168.1.27")] (DynamicObject& p) { p.setProperty ("ip", ip); })));
            else out.add ("ERR console connect <ip>|off|show");
            continue;
        }
        if (cmd == "gainhw")
        {
            out.add (resultText (run ("ui24_set_gain", [in = argInt (1, 1), db = (float) roundToInt (argFloat (2, 0))] (DynamicObject& p)
            { p.setProperty ("input", in); p.setProperty ("db", db); })));
            continue;
        }
        if (cmd == "save") { out.add (resultText (run ("save_rig", [path = arg (1)] (DynamicObject& p) { p.setProperty ("path", path); }))); continue; }
        if (cmd == "load") { out.add (resultText (run ("load_session", [path = arg (1)] (DynamicObject& p) { p.setProperty ("path", path); }))); continue; }
        if (cmd == "session")
        {
            if (arg (1) == "new") { newSession(); out.add ("ok"); }
            else if (arg (1) == "save" || arg (1) == "load") out.add (resultText (run (arg (1) == "save" ? "save_rig" : "load_session",
                [path = arg (2)] (DynamicObject& p) { p.setProperty ("path", path); })));
            else out.add ("ERR session new|save <path>|load <path>");
            continue;
        }
        if (cmd == "shot") { out.add (resultText (run ("screenshot", [path = arg (1)] (DynamicObject& p) { p.setProperty ("path", path); }))); continue; }
        if (cmd == "quit") { out.add (resultText (run ("quit", [] (DynamicObject&) {}))); continue; }
        out.add ("ERR unknown command: " + cmd + " (use help)");
    }
    return out.joinIntoString ("\n");
}
