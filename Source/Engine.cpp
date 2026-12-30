#define JUCE_CORE_INCLUDE_JNI_HELPERS 1   // Android: getExternalFilesDir for the data folder
#include "Engine.h"
#include "Aes67.h"
#include "UsbAudio.h"
#include "BuiltinPlugins.h"
#include <thread>
#include <atomic>
#include <memory>
#include <map>
#include <algorithm>
#include <array>
#if defined (__x86_64__) || defined (_M_X64) || defined (__i386__) || defined (_M_IX86)
 #include <immintrin.h>
 static inline void cpuRelax() { _mm_pause(); }
#elif defined (__aarch64__) || defined (__arm__)
 static inline void cpuRelax() { __asm__ __volatile__ ("yield"); }
#else
 static inline void cpuRelax() {}
#endif

using namespace juce;

static float gainToDbSafe (float g) { return g <= 0.0f ? -100.0f : Decibels::gainToDecibels (g, -100.0f); }
static float dbToGainSafe (float db) { return db <= -100.0f ? 0.0f : Decibels::decibelsToGain (db); }

//==============================================================================
// Realtime worker: sleeps on an event (no CPU while idle), wakes once per audio block
// and pulls channel jobs until none are left.
struct Engine::Worker : public Thread
{
    Worker (Engine& e, int n) : Thread ("LiveRig worker " + String (n)), engine (e) {}
    ~Worker() override { signalThreadShouldExit(); go.signal(); stopThread (2000); }

    void run() override
    {
        while (! threadShouldExit())
        {
            go.wait (-1);
            if (threadShouldExit())
                break;
            engine.work();
        }
    }

    Engine& engine;
    WaitableEvent go;
};

//==============================================================================
Engine::Engine()
{
    for (auto& v : busChannels) v.store (-1, std::memory_order_relaxed);
    for (auto& v : auxChannels) v.store (-1, std::memory_order_relaxed);
    for (auto& v : matrixChannels) v.store (-1, std::memory_order_relaxed);
   #if JUCE_ANDROID
    // the app's own external files folder: adb can copy into it,
    // and the app needs no storage permission to read it
    {
        auto* env = getEnv();
        LocalRef<jobject> ctx (getAppContext());
        auto method = env->GetMethodID (env->GetObjectClass (ctx.get()), "getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;");
        LocalRef<jobject> dir (env->CallObjectMethod (ctx.get(), method, nullptr));
        auto pathMethod = env->GetMethodID (env->GetObjectClass (dir.get()), "getAbsolutePath", "()Ljava/lang/String;");
        LocalRef<jstring> path ((jstring) env->CallObjectMethod (dir.get(), pathMethod));
        dataDir = File (juceString (path.get())).getChildFile ("LiveRig Host");
    }
   #else
    dataDir = File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("LiveRig Host");
    if (const auto custom = SystemStats::getEnvironmentVariable ("LIVERIG_DATA", {}); custom.isNotEmpty())
        dataDir = File (custom);   // a separate data folder (used by --manual-shots, never the user's rig)
   #endif
    dataDir.createDirectory();

    addDefaultFormatsToManager (formats);
    formats.addFormat (std::make_unique<LiveRigPluginFormat>());   // EQ15, GEQ31, Comp, Gate: built in
    latencies = std::make_unique<LatencyStore> (dataDir.getChildFile ("latency.txt"));

    channels.reserve ((size_t) kChannelCapacity);
    jobs.resize ((size_t) kChannelCapacity);
    for (int i = 0; i < 8; ++i)   // a few to start with; more are made as tracks are added
        newChannel();

    masterCh = newChannel();   // the master bus, always present; every track is hard-routed to it
    if (masterCh >= 0)
    {
        auto& m = channel (masterCh);
        m.isBus = m.isMaster = true;
        m.active = false;
        m.name = "Master";
        m.stereo = true;
        m.gain = 1.0f;
        m.mute = false;
        m.inL = m.inR = m.outL = m.outR = -1;
        for (auto& s : m.sends) s.store (0.0f, std::memory_order_relaxed);
    }
    ensureDefaultViews();

    if (auto xml = parseXML (dataDir.getChildFile ("plugins.xml")))
        knownPlugins.recreateFromXml (*xml);
    LiveRigPluginFormat::addTypes (knownPlugins);
   #if ! JUCE_ANDROID
    installBundledPlugins();
   #endif

   #if JUCE_ANDROID
    // controller only: no audio device, no DSP workers. The state mirrors the controlled PC and
    // every change goes over the remote link; this app never processes audio itself.
   #else
    // JUCE only creates its own device types (ASIO, Windows Audio, Oboe...) while its list is empty:
    // let it do that first, then add network audio after them
    deviceManager.getAvailableDeviceTypes();
    deviceManager.addAudioDeviceType (std::make_unique<Aes67DeviceType>());
    auto audioXml = parseXML (dataDir.getChildFile ("audio.xml"));
    // Start on the default device at once. A saved ASIO setup is opened by startAsioInBackground after
    // the window is up: a driver that hangs can then never delay the app.
    juce::String asioXml;
    if (audioXml != nullptr)
    {
        const auto wantedType = audioXml->getStringAttribute ("deviceType");
        const auto wantedOut = audioXml->getStringAttribute ("audioOutputDeviceName");
        const bool isAsio = wantedType.containsIgnoreCase ("ASIO");
        bool typeSeen = false, deviceSeen = wantedOut.isEmpty();
        for (auto* type : deviceManager.getAvailableDeviceTypes())
            if (type->getTypeName() == wantedType)
            {
                typeSeen = true;
                // ASIO is always opened by the background worker; never probe its device list here
                if (! isAsio && wantedOut.isNotEmpty())
                    deviceSeen = type->getDeviceNames (false).contains (wantedOut);
            }
        if (isAsio)
        {
            if (typeSeen) asioXml = audioXml->toString();
            audioXml.reset();
            audioFallback = true;
        }
        else if (! typeSeen || ! deviceSeen)
        {
            audioXml.reset();
            audioFallback = true;
        }
    }
    deviceManager.initialise (kMaxDeviceChannels, kMaxDeviceChannels, audioXml.get(), true);
    if (audioFallback)
    {
        fallbackType = deviceManager.getCurrentAudioDeviceType();
        if (auto* d = deviceManager.getCurrentAudioDevice()) fallbackName = d->getName();
    }
    if (asioXml.isNotEmpty())
        startAsioInBackground (asioXml);

    startWorkers();
    deviceManager.addAudioCallback (this);
   #endif
}

void Engine::startAsioInBackground (const juce::String& savedState)
{
   #if JUCE_WINDOWS
    auto alive = audioAlive;
    auto* self = this;
    std::thread ([self, alive, savedState]
    {
        auto xml = parseXML (savedState);
        if (xml == nullptr || ! alive->load()) return;

        // a throwaway manager with only the ASIO type: opening the driver can block for a long time,
        // and this way it blocks only this worker, never the message thread
        AudioDeviceManager probe;
        if (auto* asio = AudioIODeviceType::createAudioIODeviceType_ASIO())
            probe.addAudioDeviceType (std::unique_ptr<AudioIODeviceType> (asio));
        probe.initialise (kMaxDeviceChannels, kMaxDeviceChannels, xml.get(), false);
        const bool opened = probe.getCurrentAudioDevice() != nullptr
                         && probe.getCurrentAudioDeviceType().containsIgnoreCase ("ASIO");
        probe.closeAudioDevice();

        if (! opened || ! alive->load()) return;
        juce::Thread::sleep (250);   // the driver is released; the real manager may open it now

        MessageManager::callAsync ([self, alive, savedState]
        {
            if (! alive->load()) return;
            if (auto x = parseXML (savedState))
            {
                self->deviceManager.initialise (kMaxDeviceChannels, kMaxDeviceChannels, x.get(), true);
                if (self->deviceManager.getCurrentAudioDeviceType().containsIgnoreCase ("ASIO")
                    && self->deviceManager.getCurrentAudioDevice() != nullptr)
                    self->audioFallback = false;   // from now on, save this device normally
            }
        });
    }).detach();
   #else
    juce::ignoreUnused (savedState);
   #endif
}

void Engine::reopenAudio()
{
   #if ! JUCE_ANDROID
    auto audioXml = parseXML (dataDir.getChildFile ("audio.xml"));
    deviceManager.initialise (kMaxDeviceChannels, kMaxDeviceChannels, audioXml.get(), true);
   #endif
}

int Engine::newChannel()
{
    const int i = numChannels();
    if (i >= kChannelCapacity)
        return -1;
    auto c = std::make_unique<Channel>();
    c->name = "Canal "_t + String (i + 1);
    c->buf.setSize (kMaxPluginCh, jmax (block, 512));
    c->dry.setSize (2, jmax (block, 512));
    c->midi.ensureSize (2048);
    for (auto& s : c->sends) s.store (0.0f, std::memory_order_relaxed);
    for (auto& s : c->sendPre) s.store (true, std::memory_order_relaxed);
    for (auto& s : c->auxSends) s.store (0.0f, std::memory_order_relaxed);
    for (auto& s : c->auxSendPre) s.store (false, std::memory_order_relaxed);   // post by default
    for (auto& s : c->auxSendMute) s.store (false, std::memory_order_relaxed);
    for (auto& s : c->auxSendOn) s.store (false, std::memory_order_relaxed);
    for (auto& s : c->matrixSends) s.store (0.0f, std::memory_order_relaxed);
    for (auto& s : c->matrixSendPre) s.store (false, std::memory_order_relaxed);
    channels.push_back (std::move (c));   // capacity is reserved: no reallocation under the audio thread
    order.push_back (i);
    channelCount.store (i + 1, std::memory_order_release);
    return i;
}

static void configureBuses (AudioPluginInstance&, bool sidechain);

bool Engine::hasSidechainInput (int ch, int slot)
{
    if (ch < 0 || ch >= numChannels()) return false;
    auto& c = channel (ch);
    if (slot < 0 || slot >= c.slots.size()) return false;
    auto& s = c.slots[slot];
    return s.plugin != nullptr && s.plugin->getBusCount (true) > 1;
}

void Engine::setSidechain (int ch, int slot, int source)
{
    if (ch < 0 || ch >= numChannels()) return;
    auto& c = channel (ch);
    if (slot < 0 || slot >= c.slots.size()) return;
    auto& s = c.slots[slot];
    if (s.plugin == nullptr)
        return;
    const SpinLock::ScopedLockType l (c.lock);   // the audio thread skips this channel meanwhile
    s.plugin->releaseResources();
    configureBuses (*s.plugin, source >= 0);
    s.sidechain = s.plugin->getBusCount (true) > 1 && source >= 0 ? source : -1;
    prepare (s);
    // LiveRig's own plugins: choosing a source also switches their key to it ("Externo"), and back
    if (s.desc.pluginFormatName == "LiveRig")
        for (auto* p : s.plugin->getParameters())
            if (p->getName (64) == "Sidechain" || p->getName (64) == "Key Source")
                p->setValueNotifyingHost (s.sidechain >= 0 ? 1.0f : 0.0f);
}

void Engine::setMix (int ch, int slot, float mix)
{
    if (ch < 0 || ch >= numChannels()) return;
    auto& c = channel (ch);
    if (slot < 0 || slot >= c.slots.size()) return;
    auto& s = c.slots[slot];
    s.mix = jlimit (0.0f, 1.0f, mix);
}

void Engine::tidySlots (int ch)
{
    // plugins packed to the front (removing one closes the gap), then exactly one free slot: the "+"
    auto& c = channel (ch);
    const SpinLock::ScopedLockType l (c.lock);
    int used = 0;
    for (int s = 0; s < c.slots.size(); ++s)
        if (! c.slots[s].isEmpty())
        {
            if (s != used)
                c.slots.swapItems (s, used);
            ++used;
        }
    c.slots.resize (used + 1);
}

Engine::~Engine()
{
    audioAlive->store (false);
    deviceManager.removeAudioCallback (this);
    stopWorkers();
    for (int ch = 0; ch < numChannels(); ++ch)
        for (auto& s : channel (ch).slots)
            s.plugin.reset();
}

void Engine::saveSettings()
{
    // still on the fallback device: don't overwrite the saved setup (the user's ASIO interface)
    const auto* current = deviceManager.getCurrentAudioDevice();
    const bool onFallback = audioFallback
        && deviceManager.getCurrentAudioDeviceType() == fallbackType
        && (current != nullptr ? current->getName() == fallbackName : fallbackName.isEmpty());
    if (! onFallback)
        if (auto xml = deviceManager.createStateXml())
            xml->writeTo (dataDir.getChildFile ("audio.xml"));
    if (auto xml = knownPlugins.createXml())
        xml->writeTo (dataDir.getChildFile ("plugins.xml"));
}

//==============================================================================
void Engine::startWorkers()
{
    const int n = jlimit (0, 15, (int) std::thread::hardware_concurrency() - 1);
    for (int i = 0; i < n; ++i)
    {
        auto w = std::make_unique<Worker> (*this, i + 1);
        if (! w->startRealtimeThread (Thread::RealtimeOptions().withPriority (9)))
            w->startThread (Thread::Priority::highest);
        workers.push_back (std::move (w));
    }
}

void Engine::stopWorkers() { workers.clear(); }

void Engine::work()
{
    for (;;)
    {
        // read the job count after claiming an index: a worker that wakes late must never
        // pair a stale count with the next block's index
        const int j = nextJob.fetch_add (1, std::memory_order_acq_rel);
        if (j >= numJobs.load (std::memory_order_acquire))
            break;
        processChannel (channel (jobs[j]), curSamples);
        doneJobs.fetch_add (1, std::memory_order_release);
    }
}

//==============================================================================
static void configureBuses (AudioPluginInstance& p, bool sidechain)
{
    auto base = p.getBusesLayout();
    for (int i = 1; i < base.inputBuses.size(); ++i)  base.inputBuses.getReference (i)  = AudioChannelSet::disabled();
    if (sidechain && base.inputBuses.size() > 1)
    {
        // the sidechain is the second input bus: stereo if the plugin takes it, else mono
        auto withSide = base;
        withSide.inputBuses.getReference (1) = AudioChannelSet::stereo();
        auto withMono = base;
        withMono.inputBuses.getReference (1) = AudioChannelSet::mono();
        for (auto* l : { &withSide, &withMono })
        {
            auto test = *l;
            if (! test.inputBuses.isEmpty()) test.inputBuses.getReference (0) = AudioChannelSet::stereo();
            if (! test.outputBuses.isEmpty()) test.outputBuses.getReference (0) = AudioChannelSet::stereo();
            if (p.checkBusesLayoutSupported (test)) { base = *l; break; }
        }
    }
    for (int i = 1; i < base.outputBuses.size(); ++i) base.outputBuses.getReference (i) = AudioChannelSet::disabled();

    auto tryMain = [&] (const AudioChannelSet& in, const AudioChannelSet& out)
    {
        auto l = base;
        if (! l.inputBuses.isEmpty())  l.inputBuses.getReference (0) = in;
        if (! l.outputBuses.isEmpty()) l.outputBuses.getReference (0) = out;
        return p.setBusesLayout (l);
    };

    if (! tryMain (AudioChannelSet::stereo(), AudioChannelSet::stereo())
        && ! tryMain (AudioChannelSet::mono(), AudioChannelSet::stereo())
        && ! tryMain (AudioChannelSet::mono(), AudioChannelSet::mono()))
        p.setBusesLayout (base);
}

void Engine::prepare (Slot& s)
{
    auto& p = *s.plugin;
    p.setNonRealtime (false);
    p.setRateAndBufferSizeDetails (rate, block);
    p.prepareToPlay (rate, block);
    s.ioChannels = jmax (1, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
    s.mainChannels = jmax (1, p.getMainBusNumInputChannels());
    s.latency = jmax (0, p.getLatencySamples());
    s.dryDelay.setSize (2, s.latency + jmax (block, 512) + 1);
    s.dryDelay.clear();
    s.dryPos = 0;
    s.sideChannels = p.getTotalNumInputChannels() - p.getMainBusNumInputChannels();
    s.monoOut = p.getTotalNumOutputChannels() == 1;
}

PluginDescription Engine::localEquivalent (const PluginDescription& desc) const
{
    if (File::isAbsolutePath (desc.fileOrIdentifier) && File (desc.fileOrIdentifier).exists())
        return desc;
    // same format and plugin ID, installed somewhere this machine can load it
    for (const auto& d : knownPlugins.getTypes())
        if (d.pluginFormatName == desc.pluginFormatName && d.uniqueId == desc.uniqueId && d.name == desc.name
            && File::isAbsolutePath (d.fileOrIdentifier) && File (d.fileOrIdentifier).exists())
            return d;
    return desc;
}

void Engine::installBundledPlugins()
{
   #if JUCE_ANDROID
    // Android 10+ only loads native code from an app's own (read-only) library folder. So VST3s for
    // Android ship inside the APK as lib/<abi>/libvst3_<Name_With_Underscores>.so; here each gets a
    // standard bundle - <Name>.vst3/Contents/aarch64-linux/<Name>.so - whose binary is a link to the
    // packed library, and is added to the plugin list. The bundles live in the app's private folder.
    auto* env = getEnv();
    LocalRef<jobject> ctx (getAppContext());
    auto getInfo = env->GetMethodID (env->GetObjectClass (ctx.get()), "getApplicationInfo", "()Landroid/content/pm/ApplicationInfo;");
    LocalRef<jobject> info (env->CallObjectMethod (ctx.get(), getInfo));
    auto field = env->GetFieldID (env->GetObjectClass (info.get()), "nativeLibraryDir", "Ljava/lang/String;");
    LocalRef<jstring> libDirString ((jstring) env->GetObjectField (info.get(), field));
    const File libDir (juceString (libDirString.get()));

    AudioPluginFormat* vst3 = nullptr;
    for (auto* f : formats.getFormats())
        if (f->getName() == "VST3") vst3 = f;
    if (vst3 == nullptr || ! libDir.isDirectory())
        return;

    const auto bundles = File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("vst3");
    for (const auto& entry : RangedDirectoryIterator (libDir, false, "libvst3_*.so", File::findFiles))
    {
        const auto name = entry.getFile().getFileNameWithoutExtension().fromFirstOccurrenceOf ("libvst3_", false, false).replace ("_", " ");
        const auto bundle = bundles.getChildFile (name + ".vst3");
        const auto binary = bundle.getChildFile ("Contents").getChildFile ("aarch64-linux").getChildFile (name + ".so");
        binary.getParentDirectory().createDirectory();
        if (! binary.isSymbolicLink() || binary.getLinkedTarget() != entry.getFile())
        {
            binary.deleteFile();
            entry.getFile().createSymbolicLink (binary, true);
        }
        OwnedArray<PluginDescription> found;
        vst3->findAllTypesForFile (found, bundle.getFullPathName());
        for (auto* d : found)
            knownPlugins.addType (*d);
    }
   #endif
}

bool Engine::loadPlugin (int ch, int slot, const PluginDescription& requested, String& error, const MemoryBlock* state)
{
    if (ch < 0 || ch >= numChannels() || slot < 0)
        return false;
    const auto desc = localEquivalent (requested);
    auto inst = formats.createPluginInstance (desc, rate, block, error);
    if (inst == nullptr)
        return false;

    configureBuses (*inst, false);
    if (jmax (inst->getTotalNumInputChannels(), inst->getTotalNumOutputChannels()) > kMaxPluginCh)
    {
        error = desc.name + " precisa de mais de "_t + String (kMaxPluginCh) + " canais"_t;
        return false;
    }

    Slot fresh;
    fresh.plugin = std::move (inst);
    prepare (fresh);
    fresh.name = desc.name;
    fresh.vendor = desc.manufacturerName;
    fresh.desc = desc;
    latencies->set (desc, fresh.plugin->getLatencySamples() * 1000.0 / rate);
    if (state != nullptr && state->getSize() > 0)
        fresh.plugin->setStateInformation (state->getData(), (int) state->getSize());

    auto& c = channel (ch);
    if (slot >= c.slots.size())
    {
        const SpinLock::ScopedLockType l (c.lock);
        c.slots.resize (slot + 1);
    }
    auto& s = c.slots[slot];
    if (s.plugin != nullptr && beforePluginRemoved)
        beforePluginRemoved (ch, slot);

    std::unique_ptr<AudioPluginInstance> old;
    {
        const SpinLock::ScopedLockType l (c.lock);
        old = std::move (s.plugin);
        s.plugin = std::move (fresh.plugin);
        s.ioChannels = fresh.ioChannels;
        s.monoOut = fresh.monoOut;
        s.name = fresh.name;
        s.vendor = fresh.vendor;
        s.desc = fresh.desc;
        s.preset = {};
        s.bypass = false;
        s.offline.reset();
        s.sidechain = -1;
        s.mix = 1.0f;
    }
    old.reset();   // destroyed outside the lock, on the message thread
    updateActive (ch);
    tidySlots (ch);
    return true;
}

void Engine::removePlugin (int ch, int slot)
{
    if (ch < 0 || ch >= numChannels()) return;
    auto& c = channel (ch);
    if (slot < 0 || slot >= c.slots.size())
        return;
    const bool wasOffline = c.slots[slot].plugin == nullptr && c.slots[slot].offline != nullptr;
    c.slots[slot].offline.reset();
    c.slots[slot].sidechain = -1;
    if (c.slots[slot].plugin == nullptr)
    {
        if (wasOffline) tidySlots (ch);   // an offline plugin gone: the strip packed too, no gap
        return;
    }
    if (beforePluginRemoved)
        beforePluginRemoved (ch, slot);

    std::unique_ptr<AudioPluginInstance> old;
    {
        const SpinLock::ScopedLockType l (c.lock);
        old = std::move (c.slots[slot].plugin);
    }
    old.reset();
    updateActive (ch);
    tidySlots (ch);
}

void Engine::movePlugin (int fromCh, int fromSlot, int toCh, int toSlot)
{
    if (fromCh < 0 || fromCh >= numChannels() || toCh < 0 || toCh >= numChannels())
        return;
    auto& a = channel (fromCh);
    auto& b = channel (toCh);
    if (fromSlot < 0 || fromSlot >= a.slots.size() || toSlot < 0 || toSlot >= b.slots.size())
        return;
    if (fromCh == toCh && fromSlot == toSlot)
        return;

    auto swapSlots = [] (Slot& x, Slot& y)
    {
        std::swap (x.plugin, y.plugin);
        std::swap (x.ioChannels, y.ioChannels);
        std::swap (x.monoOut, y.monoOut);
        std::swap (x.name, y.name);
        std::swap (x.vendor, y.vendor);
        std::swap (x.desc, y.desc);
        std::swap (x.preset, y.preset);
        std::swap (x.offline, y.offline);
        std::swap (x.sidechain, y.sidechain);
        std::swap (x.mainChannels, y.mainChannels);
        std::swap (x.sideChannels, y.sideChannels);
        std::swap (x.dryDelay, y.dryDelay);
        std::swap (x.latency, y.latency);
        std::swap (x.dryPos, y.dryPos);
        const float mx = x.mix, my = y.mix;
        x.mix = my;
        y.mix = mx;
        const bool bx = x.bypass, by = y.bypass;
        x.bypass = by;
        y.bypass = bx;
    };

    if (&a == &b)
    {
        const SpinLock::ScopedLockType l (a.lock);
        // move (not swap) within a channel: shift the slots in between
        const int dir = toSlot > fromSlot ? 1 : -1;
        for (int i = fromSlot; i != toSlot; i += dir)
            swapSlots (a.slots[i], a.slots[i + dir]);
    }
    else
    {
        // lock in a fixed order so two moves can never deadlock
        auto& first  = fromCh < toCh ? a : b;
        auto& second = fromCh < toCh ? b : a;
        const SpinLock::ScopedLockType l1 (first.lock);
        const SpinLock::ScopedLockType l2 (second.lock);
        swapSlots (a.slots[fromSlot], b.slots[toSlot]);
    }
    updateActive (fromCh);
    updateActive (toCh);
    tidySlots (fromCh);
    tidySlots (toCh);
}

// a second instance of a plugin, with the same settings: dropped at toSlot, the inserts after it move along
bool Engine::copyPlugin (int fromCh, int fromSlot, int toCh, int toSlot)
{
    if (fromCh < 0 || fromCh >= numChannels() || toCh < 0 || toCh >= numChannels())
        return false;
    auto& src = channel (fromCh);
    if (fromSlot < 0 || fromSlot >= src.slots.size())
        return false;
    auto& s = src.slots[(size_t) fromSlot];
    if (s.plugin == nullptr)
        return false;   // empty, or OFFLINE (kept from a session, can't be loaded here)

    MemoryBlock state;
    s.plugin->getStateInformation (state);
    const auto desc = s.desc;
    const bool byp = s.bypass.load();
    const float mix = s.mix.load();
    const int side = s.sidechain;
    const auto preset = s.preset;

    // the slots are packed: the copy goes to the end, then moves into place (which shifts the rest along)
    const int atEnd = (int) channel (toCh).slots.size() - 1;
    String error;
    if (! loadPlugin (toCh, atEnd, desc, error, &state))
        return false;

    const int dest = jlimit (0, atEnd, jmax (0, toSlot));
    if (dest < atEnd)
        movePlugin (toCh, atEnd, toCh, dest);

    auto& t = channel (toCh).slots[(size_t) dest];
    t.bypass = byp;
    t.mix = mix;
    t.sidechain = side;
    t.preset = preset;
    updateActive (toCh);
    return true;
}

void Engine::clearChannel (int ch)
{
    // from the last slot back: removing one packs the strip (the next plugin moves into its place), so walking
    // forward skipped every other plugin
    for (int s = channel (ch).slots.size(); --s >= 0;)
        removePlugin (ch, s);
    tidySlots (ch);
}

void Engine::resetChannel (int ch)
{
    clearChannel (ch);
    auto& c = channel (ch);
    c.name = "Canal "_t + String (ch + 1);
    c.colour = Palette::defaultChannelColour;
    c.stereo = false;
    c.dualOut = false;
    c.chain = {};
    c.gain = 1.0f;
    c.mute = false;
    c.muteGroupActive = false;
    if (c.pafl.exchange (false, std::memory_order_relaxed))
        paflCount.fetch_sub (1, std::memory_order_relaxed);
    for (auto& s : c.matrixSends) s.store (0.0f, std::memory_order_relaxed);
    for (auto& s : c.matrixSendPre) s.store (false, std::memory_order_relaxed);
    setIO (ch, -1, -1, -1, -1);
}

int Engine::addTrack()
{
    const int row = visibleChannels;
    int ch = -1;
    for (int r = row; r < (int) order.size(); ++r)
        if (! channel (order[(size_t) r]).isBus && ! channel (order[(size_t) r]).isAux
            && ! channel (order[(size_t) r]).isMatrix) { ch = order[(size_t) r]; break; }
    if (ch < 0)
    {
        if (newChannel() < 0)
            return -1;
        ch = numChannels() - 1;
    }
    auto it = std::find (order.begin(), order.end(), ch);
    if (it != order.end()) order.erase (it);
    order.insert (order.begin() + row, ch);
    ++visibleChannels;
    resetChannel (ch);
    channel (ch).name = "Canal "_t + String (row + 1);

    // new tracks start mono, input N -> output N, when the device has that channel
    int ins = 0, outs = 0;
    if (auto* d = deviceManager.getCurrentAudioDevice())
    {
        ins = d->getActiveInputChannels().countNumberOfSetBits();
        outs = d->getActiveOutputChannels().countNumberOfSetBits();
    }
    setIO (ch, row < ins ? row : -1, -1, row < outs ? row : -1, -1);
    for (int b = 0; b < numBuses(); ++b)   // a new track joins every mix bus too
    {
        channel (ch).sends[(size_t) b].store (0.0f, std::memory_order_relaxed);   // -inf: the user raises it
        channel (ch).sendPre[(size_t) b].store (true, std::memory_order_relaxed);
    }
    return ch;
}

void Engine::deleteTrack (int row)
{
    if (row < 0 || row >= visibleChannels)
        return;
    removeTrackFromGroups (order[(size_t) row]);
    resetChannel (order[(size_t) row]);
    int last = numChannels() - 1;
    while (last > row && (channel (order[(size_t) last]).isBus || channel (order[(size_t) last]).isAux
                          || channel (order[(size_t) last]).isMatrix)) --last;   // buses/aux/matrices stay at the end
    moveRow (row, last);
    --visibleChannels;
}

int Engine::addBus()
{
    const int slot = numBuses();
    if (slot >= kMaxBuses || numChannels() >= kChannelCapacity)
        return -1;
    const int ch = newChannel();
    if (ch < 0)
        return -1;
    auto& c = channel (ch);
    c.isBus = true;
    c.active = false;          // not a track job: the callback mixes the sends into it and processBus runs it
    c.stereo = false;          // created mono
    c.dualOut = false;
    c.name = "Bus "_t + String (slot + 1);
    c.colour = Palette::defaultChannelColour;
    c.gain = 1.0f;
    c.mute = false;
    c.pan = 0.0f;
    c.busPre = true;
    c.inL = c.inR = -1;
    c.outL = c.outR = -1;      // unrouted until chosen
    for (auto& s : c.sends) s.store (0.0f, std::memory_order_relaxed);
    busChannels[(size_t) slot].store (ch, std::memory_order_relaxed);
    busCount.store (slot + 1, std::memory_order_release);
    for (int row = 0; row < visibleChannels; ++row)   // all channels start at -inf on a new bus
    {
        channel (order[(size_t) row]).sends[(size_t) slot].store (0.0f, std::memory_order_relaxed);
        channel (order[(size_t) row]).sendPre[(size_t) slot].store (true, std::memory_order_relaxed);
    }
    for (int m = 0; m < numMatrices(); ++m)   // a new bus also joins every matrix at -inf
    {
        c.matrixSends[(size_t) m].store (0.0f, std::memory_order_relaxed);
        c.matrixSendPre[(size_t) m].store (false, std::memory_order_relaxed);
    }
    return slot;
}

bool Engine::removeBus (int slot)
{
    const int n = numBuses();
    if (slot < 0 || slot >= n)
        return false;
    const int ch = busChannels[(size_t) slot].load (std::memory_order_relaxed);
    for (auto& c : channels)   // erase the send column, shifting the later buses down
    {
        for (int b = slot; b + 1 < n; ++b)
        {
            c->sends[(size_t) b].store (c->sends[(size_t) b + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
            c->sendPre[(size_t) b].store (c->sendPre[(size_t) b + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
        }
        c->sends[(size_t) (n - 1)].store (0.0f, std::memory_order_relaxed);
        c->sendPre[(size_t) (n - 1)].store (true, std::memory_order_relaxed);
    }
    for (int b = slot; b + 1 < n; ++b)
        busChannels[(size_t) b].store (busChannels[(size_t) b + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
    busChannels[(size_t) (n - 1)].store (-1, std::memory_order_relaxed);
    busCount.store (n - 1, std::memory_order_release);
    if (ch >= 0)
    {
        resetChannel (ch);
        auto& c = channel (ch);
        c.isBus = c.isMaster = false;
        c.active = false;
        c.pan = 0.0f;
        c.busPre = true;
        for (auto& s : c.sends) s.store (0.0f, std::memory_order_relaxed);
        for (auto& s : c.sendPre) s.store (true, std::memory_order_relaxed);
    }
    return true;
}

int Engine::addAux()
{
    const int slot = numAux();
    if (slot >= kMaxAux || numChannels() >= kChannelCapacity)
        return -1;
    const int ch = newChannel();
    if (ch < 0)
        return -1;
    auto& c = channel (ch);
    c.isAux = true;
    c.isBus = false;
    c.active = false;
    c.stereo = false;
    c.dualOut = false;
    c.name = "Aux "_t + String (slot + 1);
    c.colour = Palette::defaultChannelColour;
    c.gain = 1.0f;
    c.mute = false;
    c.pan = 0.0f;
    c.inL = c.inR = -1;
    c.outL = c.outR = -1;      // the return has a patch of its own
    for (auto& s : c.sends) s.store (0.0f, std::memory_order_relaxed);
    for (auto& s : c.sendPre) s.store (false, std::memory_order_relaxed);
    auxChannels[(size_t) slot].store (ch, std::memory_order_relaxed);
    auxCount.store (slot + 1, std::memory_order_release);
    return slot;
}

bool Engine::removeAux (int aux)
{
    const int n = numAux();
    if (aux < 0 || aux >= n) return false;
    const int ch = auxChannel (aux);
    for (auto& c : channels)
    {
        for (int a = aux; a + 1 < n; ++a)
        {
            c->auxSends[(size_t) a].store (c->auxSends[(size_t) a + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
            c->auxSendPre[(size_t) a].store (c->auxSendPre[(size_t) a + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
            c->auxSendMute[(size_t) a].store (c->auxSendMute[(size_t) a + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
            c->auxSendOn[(size_t) a].store (c->auxSendOn[(size_t) a + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
        }
        c->auxSends[(size_t) (n - 1)].store (0.0f, std::memory_order_relaxed);
        c->auxSendPre[(size_t) (n - 1)].store (false, std::memory_order_relaxed);
        c->auxSendMute[(size_t) (n - 1)].store (false, std::memory_order_relaxed);
        c->auxSendOn[(size_t) (n - 1)].store (false, std::memory_order_relaxed);
    }
    for (int a = aux; a + 1 < n; ++a)
        auxChannels[(size_t) a].store (auxChannels[(size_t) a + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
    auxChannels[(size_t) (n - 1)].store (-1, std::memory_order_relaxed);
    auxCount.store (n - 1, std::memory_order_release);
    if (ch >= 0)
    {
        resetChannel (ch);
        channel (ch).isAux = false;
    }
    return true;
}

bool Engine::addAuxSend (int ch, int aux)
{
    if (ch < 0 || ch >= numChannels() || aux < 0 || aux >= numAux()) return false;
    auto& c = channel (ch);
    if (c.isBus || c.isAux || c.isMatrix) return false;   // sends come from tracks
    c.auxSendOn[(size_t) aux].store (true, std::memory_order_relaxed);
    c.auxSends[(size_t) aux].store (0.0f, std::memory_order_relaxed);   // -inf
    c.auxSendPre[(size_t) aux].store (false, std::memory_order_relaxed); // post-fader
    c.auxSendMute[(size_t) aux].store (false, std::memory_order_relaxed);
    return true;
}

void Engine::removeAuxSend (int ch, int aux)
{
    if (ch < 0 || ch >= numChannels() || aux < 0 || aux >= kMaxAux) return;
    auto& c = channel (ch);
    c.auxSendOn[(size_t) aux].store (false, std::memory_order_relaxed);
    c.auxSends[(size_t) aux].store (0.0f, std::memory_order_relaxed);
}

float Engine::auxSendLevel (int ch, int aux) const
{
    if (ch < 0 || ch >= numChannels() || aux < 0 || aux >= numAux()) return 0.0f;
    return channel (ch).auxSends[(size_t) aux].load (std::memory_order_relaxed);
}

void Engine::setAuxSend (int ch, int aux, float level)
{
    if (ch < 0 || ch >= numChannels() || aux < 0 || aux >= numAux()) return;
    channel (ch).auxSends[(size_t) aux].store (jlimit (0.0f, 4.0f, level), std::memory_order_relaxed);
}

void Engine::setAuxSendPre (int ch, int aux, bool pre)
{
    if (ch < 0 || ch >= numChannels() || aux < 0 || aux >= numAux()) return;
    channel (ch).auxSendPre[(size_t) aux].store (pre, std::memory_order_relaxed);
}

bool Engine::auxSendPre (int ch, int aux) const
{
    if (ch < 0 || ch >= numChannels() || aux < 0 || aux >= numAux()) return false;
    return channel (ch).auxSendPre[(size_t) aux].load (std::memory_order_relaxed);
}

void Engine::setAuxSendMute (int ch, int aux, bool mute)
{
    if (ch < 0 || ch >= numChannels() || aux < 0 || aux >= numAux()) return;
    channel (ch).auxSendMute[(size_t) aux].store (mute, std::memory_order_relaxed);
}

bool Engine::auxSendMuted (int ch, int aux) const
{
    if (ch < 0 || ch >= numChannels() || aux < 0 || aux >= numAux()) return false;
    return channel (ch).auxSendMute[(size_t) aux].load (std::memory_order_relaxed);
}

int Engine::addMatrix()
{
    const int slot = numMatrices();
    if (slot >= kMaxMatrices || numChannels() >= kChannelCapacity)
        return -1;
    const int ch = newChannel();
    if (ch < 0)
        return -1;
    auto& c = channel (ch);
    c.isMatrix = true;
    c.isBus = false;
    c.active = false;          // not a track job: the callback sums the Main/bus sends and runs it
    c.stereo = false;
    c.dualOut = false;
    c.name = "Matriz "_t + String (slot + 1);
    c.colour = Palette::defaultChannelColour;
    c.gain = 1.0f;
    c.mute = false;
    c.pan = 0.0f;
    c.inL = c.inR = -1;
    c.outL = c.outR = -1;      // unrouted until chosen
    matrixChannels[(size_t) slot].store (ch, std::memory_order_relaxed);
    matrixCount.store (slot + 1, std::memory_order_release);
    // Main LR and every bus start sent at -inf, post-fader
    for (int b = 0; b < numBuses(); ++b)
        if (const int bc = busChannel (b); bc >= 0)
        {
            channel (bc).matrixSends[(size_t) slot].store (0.0f, std::memory_order_relaxed);
            channel (bc).matrixSendPre[(size_t) slot].store (false, std::memory_order_relaxed);
        }
    if (masterCh >= 0)
    {
        channel (masterCh).matrixSends[(size_t) slot].store (0.0f, std::memory_order_relaxed);
        channel (masterCh).matrixSendPre[(size_t) slot].store (false, std::memory_order_relaxed);
    }
    return slot;
}

bool Engine::removeMatrix (int slot)
{
    const int n = numMatrices();
    if (slot < 0 || slot >= n)
        return false;
    const int ch = matrixChannels[(size_t) slot].load (std::memory_order_relaxed);
    for (auto& c : channels)   // erase the send column, shifting later matrices down
    {
        for (int m = slot; m + 1 < n; ++m)
        {
            c->matrixSends[(size_t) m].store (c->matrixSends[(size_t) m + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
            c->matrixSendPre[(size_t) m].store (c->matrixSendPre[(size_t) m + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
        }
        c->matrixSends[(size_t) (n - 1)].store (0.0f, std::memory_order_relaxed);
        c->matrixSendPre[(size_t) (n - 1)].store (false, std::memory_order_relaxed);
    }
    for (int m = slot; m + 1 < n; ++m)
        matrixChannels[(size_t) m].store (matrixChannels[(size_t) m + 1].load (std::memory_order_relaxed), std::memory_order_relaxed);
    matrixChannels[(size_t) (n - 1)].store (-1, std::memory_order_relaxed);
    matrixCount.store (n - 1, std::memory_order_release);
    if (ch >= 0)
    {
        resetChannel (ch);
        auto& c = channel (ch);
        c.isMatrix = c.isBus = c.isMaster = false;
        c.active = false;
        c.pan = 0.0f;
    }
    return true;
}

float Engine::matrixSendLevel (int ch, int matrix) const
{
    if (ch < 0 || ch >= numChannels() || matrix < 0 || matrix >= numMatrices()) return 0.0f;
    return channel (ch).matrixSends[(size_t) matrix].load (std::memory_order_relaxed);
}

void Engine::setMatrixSend (int ch, int matrix, float level)
{
    if (ch < 0 || ch >= numChannels() || matrix < 0 || matrix >= numMatrices()) return;
    channel (ch).matrixSends[(size_t) matrix].store (jlimit (0.0f, 4.0f, level), std::memory_order_relaxed);
}

void Engine::setMatrixSendPre (int ch, int matrix, bool pre)
{
    if (ch < 0 || ch >= numChannels() || matrix < 0 || matrix >= numMatrices()) return;
    channel (ch).matrixSendPre[(size_t) matrix].store (pre, std::memory_order_relaxed);
}

bool Engine::matrixSendPre (int ch, int matrix) const
{
    if (ch < 0 || ch >= numChannels() || matrix < 0 || matrix >= numMatrices()) return false;
    return channel (ch).matrixSendPre[(size_t) matrix].load (std::memory_order_relaxed);
}

float Engine::sendLevel (int ch, int bus) const
{
    if (ch < 0 || ch >= numChannels() || bus < 0 || bus >= numBuses()) return 0.0f;
    return channel (ch).sends[(size_t) bus].load (std::memory_order_relaxed);
}

void Engine::setSend (int ch, int bus, float level)
{
    if (ch < 0 || ch >= numChannels() || bus < 0 || bus >= numBuses()) return;
    channel (ch).sends[(size_t) bus].store (jlimit (0.0f, 4.0f, level), std::memory_order_relaxed);
}

void Engine::setSendPre (int ch, int bus, bool pre)
{
    if (ch < 0 || ch >= numChannels() || bus < 0 || bus >= numBuses()) return;
    channel (ch).sendPre[(size_t) bus].store (pre, std::memory_order_relaxed);
}

bool Engine::sendPre (int ch, int bus) const
{
    if (ch < 0 || ch >= numChannels() || bus < 0 || bus >= numBuses()) return true;
    return channel (ch).sendPre[(size_t) bus].load (std::memory_order_relaxed);
}

void Engine::setBusPre (int bus, bool pre)
{
    if (const int ch = busChannel (bus); ch >= 0)
        channel (ch).busPre.store (pre, std::memory_order_relaxed);
}

bool Engine::busPre (int bus) const
{
    const int ch = busChannel (bus);
    return ch >= 0 && channel (ch).busPre.load (std::memory_order_relaxed);
}

void Engine::setBusStereo (int bus, bool stereo)
{
    if (const int ch = busChannel (bus); ch >= 0)
        channel (ch).stereo = stereo;
}

int Engine::addGroup()
{
    ControlGroup g;
    g.name = "Grupo "_t + String (groups.size() + 1);
    groups.push_back (std::move (g));
    return (int) groups.size() - 1;
}

void Engine::removeGroup (int g)
{
    if (g >= 0 && g < (int) groups.size())
        groups.erase (groups.begin() + g);
}

void Engine::setGroupDb (int gi, float db, int sofBus, int sofMatrix)
{
    if (gi < 0 || gi >= (int) groups.size()) return;
    auto& g = groups[(size_t) gi];
    const float delta = db - g.db;
    if (std::abs (delta) < 0.001f) { g.db = db; return; }
    for (int ch : g.members)
    {
        if (ch < 0 || ch >= numChannels()) continue;
        auto& c = channel (ch);
        if (sofMatrix >= 0 && sofMatrix < numMatrices())
        {
            const float current = matrixSendLevel (ch, sofMatrix);
            if (current <= 0.0f) continue;   // a matrix send at -inf stays there
            const float next = gainToDbSafe (current) + delta;
            setMatrixSend (ch, sofMatrix, dbToGainSafe (jlimit (-100.0f, 12.0f, next)));
        }
        else if (sofBus >= 0 && sofBus < numBuses())
        {
            const float current = sendLevel (ch, sofBus);
            if (current <= 0.0f) continue;   // keep an unassigned bus send at -inf
            const float next = gainToDbSafe (current) + delta;
            setSend (ch, sofBus, dbToGainSafe (jlimit (-100.0f, 12.0f, next)));
        }
        else
        {
            const float next = gainToDbSafe (c.gain.load()) + delta;
            c.gain = dbToGainSafe (jlimit (-100.0f, 12.0f, next));
        }
    }
    g.db = db;   // transient lever position only; reset on mouse-up
}

void Engine::resetGroupLever (int gi)
{
    if (gi >= 0 && gi < (int) groups.size())
        groups[(size_t) gi].db = kGroupFaderRestDb;
}

void Engine::setPafl (int ch, bool on)
{
    if (ch < 0 || ch >= numChannels()) return;
    if (on && ! paflMulti.load (std::memory_order_relaxed))
        clearPafl();   // single PAFL: the new channel replaces the previous one
    if (channel (ch).pafl.exchange (on, std::memory_order_relaxed) != on)
        paflCount.fetch_add (on ? 1 : -1, std::memory_order_relaxed);
}

bool Engine::isPafl (int ch) const
{
    return ch >= 0 && ch < numChannels() && channel (ch).pafl.load (std::memory_order_relaxed);
}

void Engine::clearPafl()
{
    for (auto& c : channels)
        c->pafl.store (false, std::memory_order_relaxed);
    paflCount.store (0, std::memory_order_relaxed);
}

void Engine::toggleGroupMember (int gi, int ch, int sofBus)
{
    juce::ignoreUnused (sofBus);   // the lever is momentary: entering/leaving a group never offsets a fader
    if (gi < 0 || gi >= (int) groups.size() || ch < 0 || ch >= numChannels()) return;
    auto& g = groups[(size_t) gi];
    auto it = std::find (g.members.begin(), g.members.end(), ch);
    if (it != g.members.end()) g.members.erase (it);
    else g.members.push_back (ch);
}

bool Engine::groupHas (int gi, int ch) const
{
    if (gi < 0 || gi >= (int) groups.size()) return false;
    const auto& m = groups[(size_t) gi].members;
    return std::find (m.begin(), m.end(), ch) != m.end();
}

void Engine::removeTrackFromGroups (int ch)
{
    for (auto& g : groups)
        g.members.erase (std::remove (g.members.begin(), g.members.end(), ch), g.members.end());
    for (auto& g : muteGroups)
        g.members.erase (std::remove (g.members.begin(), g.members.end(), ch), g.members.end());
    if (ch >= 0 && ch < numChannels()) channel (ch).muteGroupActive.store (false, std::memory_order_relaxed);
}

int Engine::addMuteGroup()
{
    MuteGroup g;
    g.name = "Grupo de mute "_t + String (muteGroups.size() + 1);
    muteGroups.push_back (std::move (g));
    return (int) muteGroups.size() - 1;
}

void Engine::toggleMuteGroupMember (int gi, int ch)
{
    if (gi < 0 || gi >= numMuteGroups() || ch < 0 || ch >= numChannels() || isBus (ch) || isAux (ch) || isMaster (ch) || isMatrix (ch)) return;
    auto& members = muteGroups[(size_t) gi].members;
    const auto it = std::find (members.begin(), members.end(), ch);
    if (it == members.end()) members.push_back (ch);
    else members.erase (it);
    bool muted = false;
    for (const auto& group : muteGroups)
        if (group.active && std::find (group.members.begin(), group.members.end(), ch) != group.members.end()) { muted = true; break; }
    channel (ch).muteGroupActive.store (muted, std::memory_order_relaxed);
}

bool Engine::muteGroupHas (int gi, int ch) const
{
    if (gi < 0 || gi >= numMuteGroups()) return false;
    const auto& members = muteGroups[(size_t) gi].members;
    return std::find (members.begin(), members.end(), ch) != members.end();
}

void Engine::setMuteGroupActive (int gi, bool active)
{
    if (gi < 0 || gi >= numMuteGroups()) return;
    muteGroups[(size_t) gi].active = active;
    for (int row = 0; row < visibleChannels; ++row)
    {
        const int ch = order[(size_t) row];
        bool muted = false;
        for (const auto& group : muteGroups)
            if (group.active && std::find (group.members.begin(), group.members.end(), ch) != group.members.end()) { muted = true; break; }
        channel (ch).muteGroupActive.store (muted, std::memory_order_relaxed);
    }
}

void Engine::removeMuteGroup (int gi)
{
    if (gi < 0 || gi >= numMuteGroups()) return;
    muteGroups.erase (muteGroups.begin() + gi);
    for (int row = 0; row < visibleChannels; ++row)
    {
        const int ch = order[(size_t) row];
        bool muted = false;
        for (const auto& group : muteGroups)
            if (group.active && std::find (group.members.begin(), group.members.end(), ch) != group.members.end()) { muted = true; break; }
        channel (ch).muteGroupActive.store (muted, std::memory_order_relaxed);
    }
}

void Engine::writeMuteGroups (XmlElement& e) const
{
    for (const auto& group : muteGroups)
    {
        auto* one = e.createNewChildElement ("MUTEGROUP");
        one->setAttribute ("name", group.name);
        one->setAttribute ("active", group.active);
        for (int ch : group.members)
            one->createNewChildElement ("MEMBER")->setAttribute ("ch", ch);
    }
}

void Engine::applyMuteGroups (const XmlElement& e)
{
    muteGroups.clear();
    for (int ch = 0; ch < numChannels(); ++ch)
        channel (ch).muteGroupActive.store (false, std::memory_order_relaxed);
    for (auto* element : e.getChildWithTagNameIterator ("MUTEGROUP"))
    {
        MuteGroup group;
        group.name = element->getStringAttribute ("name", "Grupo de mute "_t + String (muteGroups.size() + 1));
        group.active = element->getBoolAttribute ("active", false);
        for (auto* member : element->getChildWithTagNameIterator ("MEMBER"))
        {
            const int ch = member->getIntAttribute ("ch", -1);
            if (ch >= 0 && ch < numChannels() && ! isBus (ch) && ! isAux (ch) && ! isMaster (ch) && ! isMatrix (ch)
                && std::find (group.members.begin(), group.members.end(), ch) == group.members.end())
                group.members.push_back (ch);
        }
        muteGroups.push_back (std::move (group));
    }
    for (int row = 0; row < visibleChannels; ++row)
    {
        const int ch = order[(size_t) row];
        bool muted = false;
        for (const auto& group : muteGroups)
            if (group.active && std::find (group.members.begin(), group.members.end(), ch) != group.members.end()) { muted = true; break; }
        channel (ch).muteGroupActive.store (muted, std::memory_order_relaxed);
    }
}

void Engine::writeGroups (XmlElement& e) const
{
    for (const auto& g : groups)
    {
        auto* one = e.createNewChildElement ("GROUP");
        one->setAttribute ("name", g.name);
        one->setAttribute ("db", (double) g.db);
        one->setAttribute ("colour", g.colour);
        for (int ch : g.members)
            one->createNewChildElement ("MEMBER")->setAttribute ("ch", ch);
    }
}

void Engine::applyGroups (const XmlElement& e)
{
    groups.clear();
    for (auto* gx : e.getChildWithTagNameIterator ("GROUP"))
    {
        ControlGroup g;
        g.name = gx->getStringAttribute ("name");
        g.db = kGroupFaderRestDb;   // momentary lever; its saved position is ignored
        g.colour = gx->getIntAttribute ("colour", -1);
        for (auto* mx : gx->getChildWithTagNameIterator ("MEMBER"))
        {
            const int ch = mx->getIntAttribute ("ch", -1);
            if (ch >= 0 && ch < numChannels() && std::find (g.members.begin(), g.members.end(), ch) == g.members.end())
                g.members.push_back (ch);
        }
        groups.push_back (std::move (g));
    }
}

int Engine::addView (const String& name)
{
    CustomView v;
    v.name = name.isNotEmpty() ? name : "View " + String (views.size() + 1);
    views.push_back (std::move (v));
    return (int) views.size() - 1;
}

void Engine::removeView (int v)
{
    if (v >= 0 && v < (int) views.size())
        views.erase (views.begin() + v);
}

void Engine::ensureDefaultViews()
{
    while (views.size() < 4)
        addView();
}

bool Engine::viewHas (int v, int kind, int index) const
{
    if (v < 0 || v >= (int) views.size()) return false;
    for (const auto& it : views[(size_t) v].items)
        if (it.kind == kind && it.index == index)
            return true;
    return false;
}

void Engine::toggleViewItem (int v, int kind, int index)
{
    if (v < 0 || v >= (int) views.size()) return;
    auto& items = views[(size_t) v].items;
    auto it = std::find_if (items.begin(), items.end(), [kind, index] (const CustomView::Item& i)
    {
        return i.kind == kind && i.index == index;
    });
    if (it != items.end())
        items.erase (it);
    else
        items.push_back ({ kind, index });
}

void Engine::writeViews (XmlElement& e) const
{
    for (const auto& v : views)
    {
        auto* one = e.createNewChildElement ("VIEW");
        one->setAttribute ("name", v.name);
        for (const auto& it : v.items)
        {
            auto* item = one->createNewChildElement ("ITEM");
            item->setAttribute ("kind", it.kind);
            item->setAttribute ("index", it.index);
        }
    }
}

void Engine::applyViews (const XmlElement& e)
{
    views.clear();
    for (auto* vx : e.getChildWithTagNameIterator ("VIEW"))
    {
        CustomView v;
        v.name = vx->getStringAttribute ("name");
        for (auto* ix : vx->getChildWithTagNameIterator ("ITEM"))
        {
            const int kind = ix->getIntAttribute ("kind", -1);
            const int index = ix->getIntAttribute ("index", -1);
            if (kind < 0 || kind > 2 || index < 0) continue;
            if (kind == 0 && index >= numChannels()) continue;
            if (kind == 1 && index >= numGroups()) continue;
            if (kind == 2 && index >= numBuses()) continue;
            if (std::find_if (v.items.begin(), v.items.end(), [kind, index] (const CustomView::Item& i)
                              { return i.kind == kind && i.index == index; }) == v.items.end())
                v.items.push_back ({ kind, index });
        }
        views.push_back (std::move (v));
    }
    ensureDefaultViews();
}

void Engine::setIO (int ch, int inL, int inR, int outL, int outR)
{
    auto& c = channel (ch);
    c.inL = inL; c.inR = inR; c.outL = outL; c.outR = outR;
    updateActive (ch);
}

void Engine::updateActive (int ch)
{
    auto& c = channel (ch);
    if (c.isBus || c.isAux || c.isMatrix)
    {
        c.active = false;   // buses, aux returns and matrices are processed after the tracks, outside the worker jobs
        return;
    }
    bool any = c.inL >= 0 || c.outL >= 0;
    for (auto& s : c.slots)
        any = any || s.plugin != nullptr;
    c.active = any;
}

int Engine::latencySamples (int ch)
{
    int total = 0;
    for (auto& s : channel (ch).slots)
        if (s.plugin != nullptr && ! s.bypass)
            total += s.plugin->getLatencySamples();
    return total;
}

//==============================================================================
void Engine::audioDeviceAboutToStart (AudioIODevice* d)
{
    rate = d->getCurrentSampleRate();
    block = d->getCurrentBufferSizeSamples();
    const int n = numChannels();
    for (int i = 0; i < n; ++i)
    {
        auto& c = channels[(size_t) i];
        const SpinLock::ScopedLockType l (c->lock);
        c->buf.setSize (kMaxPluginCh, block);
        c->dry.setSize (2, block);
        for (auto& s : c->slots)
            if (s.plugin != nullptr)
            {
                s.plugin->releaseResources();
                prepare (s);
            }
    }
}

void Engine::audioDeviceStopped()
{
    const int n = numChannels();
    for (int i = 0; i < n; ++i)
    {
        auto& c = channels[(size_t) i];
        const SpinLock::ScopedLockType l (c->lock);
        for (auto& s : c->slots)
            if (s.plugin != nullptr)
                s.plugin->releaseResources();
    }
}

static float peakOf (const float* p, int n)
{
    float m = 0;
    for (int i = 0; i < n; ++i)
        m = jmax (m, std::abs (p[i]));
    return m;
}

static void holdPeak (std::atomic<float>& a, float v)
{
    if (v > a.load (std::memory_order_relaxed))
        a.store (v, std::memory_order_relaxed);
}

void Engine::processChannel (Channel& c, int n)
{
    c.ran = false;
    const GenericScopedTryLock<SpinLock> l (c.lock);
    if (! l.isLocked())
        return;   // UI is swapping a plugin on this channel: skip one block

    auto* L = c.buf.getWritePointer (0);
    auto* R = c.buf.getWritePointer (1);
    const int inL = c.inL, inR = c.inR;
    if (inL >= 0 && inL < curNumIn && curIn[inL] != nullptr) FloatVectorOperations::copy (L, curIn[inL], n);
    else FloatVectorOperations::clear (L, n);
    if (inR >= 0 && inR < curNumIn && curIn[inR] != nullptr) FloatVectorOperations::copy (R, curIn[inR], n);
    else FloatVectorOperations::copy (R, L, n);   // mono channel feeds both sides
    for (int i = 2; i < kMaxPluginCh; ++i)
        FloatVectorOperations::clear (c.buf.getWritePointer (i), n);

    holdPeak (c.peakL, peakOf (L, n));
    holdPeak (c.peakR, peakOf (R, n));

    processInserts (c, n);
    holdPeak (c.outPeakL, peakOf (L, n));
    holdPeak (c.outPeakR, peakOf (R, n));
    c.ran = true;
}

// the insert chain of a channel or a bus: the buffer is already filled, the slots work in place
void Engine::processInserts (Channel& c, int n)
{
    auto* L = c.buf.getWritePointer (0);
    auto* R = c.buf.getWritePointer (1);
    for (auto& s : c.slots)
    {
        if (s.plugin == nullptr || s.bypass.load (std::memory_order_relaxed))
            continue;
        const bool side = s.sidechain >= 0 && s.sideChannels > 0 && s.sidechain < numChannels();
        if (side)
        {
            // the source track's own input (read-only device data, safe from any worker)
            auto& src = *channels[(size_t) s.sidechain];
            const int sl = src.inL, sr = src.inR;
            const float* srcL = sl >= 0 && sl < curNumIn ? curIn[sl] : nullptr;
            const float* srcR = sr >= 0 && sr < curNumIn ? curIn[sr] : srcL;
            for (int k = 0; k < s.sideChannels && s.mainChannels + k < kMaxPluginCh; ++k)
            {
                auto* dst = c.buf.getWritePointer (s.mainChannels + k);
                const float* from = k == 0 ? srcL : srcR;
                if (from != nullptr) FloatVectorOperations::copy (dst, from, n);
                else FloatVectorOperations::clear (dst, n);
            }
        }
        const float mix = s.mix.load (std::memory_order_relaxed);
        const bool blend = mix < 0.999f;
        if (blend)
        {
            c.dry.copyFrom (0, 0, L, n);
            c.dry.copyFrom (1, 0, R, n);
        }
        AudioBuffer<float> view (c.buf.getArrayOfWritePointers(), s.ioChannels, n);
        c.midi.clear();
        s.plugin->processBlock (view, c.midi);
        if (blend && s.dryDelay.getNumSamples() > s.latency)
        {
            // dry through a delay as long as the plugin's latency, then wet * mix + dry * (1 - mix)
            const int size = s.dryDelay.getNumSamples();
            for (int ch2 = 0; ch2 < 2; ++ch2)
            {
                float* ring = s.dryDelay.getWritePointer (ch2);
                const float* d = c.dry.getReadPointer (ch2);
                float* out = ch2 == 0 ? L : R;
                int w = s.dryPos;
                for (int i = 0; i < n; ++i)
                {
                    ring[w] = d[i];
                    int rpos = w - s.latency;
                    if (rpos < 0) rpos += size;
                    out[i] = out[i] * mix + ring[rpos] * (1.0f - mix);
                    if (++w == size) w = 0;
                }
                if (ch2 == 1) s.dryPos = w;
            }
        }
        if (side && s.mainChannels > 1)   // a stereo track: channels past L/R must not carry the key onward
            for (int k = 0; k < s.sideChannels; ++k)
                FloatVectorOperations::clear (c.buf.getWritePointer (s.mainChannels + k), n);
        if (s.monoOut)
            FloatVectorOperations::copy (R, L, n);
    }
}

// a bus: its buffer is the sum of the sends; run its own inserts, then the caller mixes it to its outputs
void Engine::processBus (Channel& c, int n)
{
    const GenericScopedTryLock<SpinLock> l (c.lock);
    if (! l.isLocked())
        return;
    auto* L = c.buf.getWritePointer (0);
    auto* R = c.buf.getWritePointer (1);
    holdPeak (c.peakL, peakOf (L, n));
    holdPeak (c.peakR, peakOf (R, n));
    processInserts (c, n);
    holdPeak (c.outPeakL, peakOf (L, n));
    holdPeak (c.outPeakR, peakOf (R, n));
}

void Engine::audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut,
                                               int numSamples, const AudioIODeviceCallbackContext&)
{
    for (int i = 0; i < numOut; ++i)
        if (out[i] != nullptr)
            FloatVectorOperations::clear (out[i], numSamples);
    if (numSamples <= 0 || block <= 0)
        return;   // a device that reports no usable block: nothing to process

    // the recorder sees every block first; while a take runs, all processing stops (no plugins, no mixing,
    // silence out), so nothing competes with the recording
    recorder.write (in, jmin (numIn, kMaxDeviceChannels), numSamples);
    if (recorder.isRecording())
        return;

    int count = 0;
    const int numCh = channelCount.load (std::memory_order_acquire);
    for (int ch = 0; ch < numCh; ++ch)
        if (channels[(size_t) ch]->active.load (std::memory_order_relaxed))
            jobs[(size_t) count++] = ch;
    if (count == 0)
        return;

    const float* inPtrs[256] {};
    numIn = jmin (numIn, 256);

    // the device may hand us more than the prepared block size: process in chunks
    for (int offset = 0; offset < numSamples; offset += block)
    {
        const int n = jmin (block, numSamples - offset);
        for (int i = 0; i < numIn; ++i)
            inPtrs[i] = in[i] != nullptr ? in[i] + offset : nullptr;
        curIn = inPtrs;
        curNumIn = numIn;
        curSamples = n;

        doneJobs.store (0, std::memory_order_relaxed);
        numJobs.store (count, std::memory_order_release);
        nextJob.store (0, std::memory_order_release);

        if (count > 1)
            for (size_t w = 0; w < workers.size() && (int) w < count - 1; ++w)
                workers[w]->go.signal();

        work();   // the audio thread takes jobs too
        for (int spins = 0; doneJobs.load (std::memory_order_acquire) < count; ++spins)
        {
            if (spins < 2000) cpuRelax();
            else std::this_thread::yield();
        }

        const int nb = numBuses();
        // bus/aux/matrix destinations are stereo sums; channels 2.. are never fed by the sends
        constexpr int kSumChannels = 2;
        for (int b = 0; b < nb; ++b)
        {
            auto& bc = *channels[(size_t) busChannels[(size_t) b].load (std::memory_order_relaxed)];
            for (int k = 0; k < kSumChannels; ++k)
                FloatVectorOperations::clear (bc.buf.getWritePointer (k), n);
        }
        if (masterCh >= 0)
        {
            auto& m = *channels[(size_t) masterCh];
            for (int k = 0; k < kSumChannels; ++k)
                FloatVectorOperations::clear (m.buf.getWritePointer (k), n);
        }
        const int na = numAux();
        for (int a = 0; a < na; ++a)
        {
            auto& ac = *channels[(size_t) auxChannels[(size_t) a].load (std::memory_order_relaxed)];
            for (int k = 0; k < kSumChannels; ++k)
                FloatVectorOperations::clear (ac.buf.getWritePointer (k), n);
        }
        const int nm = numMatrices();
        for (int m = 0; m < nm; ++m)
        {
            auto& mc = *channels[(size_t) matrixChannels[(size_t) m].load (std::memory_order_relaxed)];
            for (int k = 0; k < kSumChannels; ++k)
                FloatVectorOperations::clear (mc.buf.getWritePointer (k), n);
        }

    for (int j = 0; j < count; ++j)
        {
            auto& c = *channels[(size_t) jobs[j]];
            if (! c.ran)
                continue;
            const bool groupMuted = c.muteGroupActive.load (std::memory_order_relaxed);
            const float g = (c.mute.load (std::memory_order_relaxed) || groupMuted) ? 0.0f : c.gain.load (std::memory_order_relaxed);
            const float pan = c.pan.load (std::memory_order_relaxed);
            const float lg = pan <= 0.0f ? 1.0f : 1.0f - pan;
            const float rg = pan >= 0.0f ? 1.0f : 1.0f + pan;
            const auto* L = c.buf.getReadPointer (0);
            const auto* R = c.buf.getReadPointer (1);
            const int oL = c.outL, oR = c.outR;
            // pre-fader listen: post-insert signal of every PAFL'ed channel to the chosen monitor output(s)
            if (c.pafl.load (std::memory_order_relaxed))
            {
                const int pl = paflOutputL(), pr = paflOutputR();
                if (pl >= 0 && pl < numOut && out[pl] != nullptr)
                {
                    if (pr >= 0)
                        FloatVectorOperations::addWithMultiply (out[pl] + offset, L, lg, n);
                    else
                    {
                        FloatVectorOperations::addWithMultiply (out[pl] + offset, L, 0.5f, n);
                        FloatVectorOperations::addWithMultiply (out[pl] + offset, R, 0.5f, n);
                    }
                }
                if (pr >= 0 && pr < numOut && out[pr] != nullptr)
                    FloatVectorOperations::addWithMultiply (out[pr] + offset, R, rg, n);
            }
            if (groupMuted) continue;   // a mute group cuts the whole route, including pre-fader sends
            // the sends: pre = the post-insert signal, post = after the fader/mute
            for (int b = 0; b < nb; ++b)
            {
                const float s = c.sends[(size_t) b].load (std::memory_order_relaxed);
                if (s <= 0.0f) continue;
                auto& bc = *channels[(size_t) busChannels[(size_t) b].load (std::memory_order_relaxed)];
                const float tap = c.sendPre[(size_t) b].load (std::memory_order_relaxed) ? 1.0f : g;
                if (tap <= 0.0f) continue;
                FloatVectorOperations::addWithMultiply (bc.buf.getWritePointer (0), L, s * tap * lg, n);
                FloatVectorOperations::addWithMultiply (bc.buf.getWritePointer (1), R, s * tap * rg, n);
            }
            for (int a = 0; a < na; ++a)   // manual aux sends: -inf until raised, post-fader unless tapped pre
            {
                if (! c.auxSendOn[(size_t) a].load (std::memory_order_relaxed)) continue;
                if (c.auxSendMute[(size_t) a].load (std::memory_order_relaxed)) continue;
                const float s = c.auxSends[(size_t) a].load (std::memory_order_relaxed);
                if (s <= 0.0f) continue;
                auto& ac = *channels[(size_t) auxChannels[(size_t) a].load (std::memory_order_relaxed)];
                const float tap = c.auxSendPre[(size_t) a].load (std::memory_order_relaxed) ? 1.0f : g;
                if (tap <= 0.0f) continue;
                FloatVectorOperations::addWithMultiply (ac.buf.getWritePointer (0), L, s * tap * lg, n);
                FloatVectorOperations::addWithMultiply (ac.buf.getWritePointer (1), R, s * tap * rg, n);
            }
            if (masterCh >= 0 && g > 0.0f)   // the hard route to the master (post-fader, always unity)
            {
                auto& m = *channels[(size_t) masterCh];
                FloatVectorOperations::addWithMultiply (m.buf.getWritePointer (0), L, g * lg, n);
                FloatVectorOperations::addWithMultiply (m.buf.getWritePointer (1), R, g * rg, n);
            }
            if (g == 0.0f)
                continue;
            if (c.stereo && oR < 0)   // a stereo track on one output: L and R summed (-6 dB each, so a centred source keeps its level)
            {
                if (oL >= 0 && oL < numOut && out[oL] != nullptr)
                {
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, L, g * 0.5f * lg, n);
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, R, g * 0.5f * rg, n);
                }
                continue;
            }
            if (oL >= 0 && oL < numOut && out[oL] != nullptr) FloatVectorOperations::addWithMultiply (out[oL] + offset, L, g * lg, n);
            if (oR >= 0 && oR < numOut && out[oR] != nullptr) FloatVectorOperations::addWithMultiply (out[oR] + offset, R, g * rg, n);
        }

        for (int a = 0; a < na; ++a)   // aux returns: inserts, then main + every bus + their own patch
        {
            auto& ac = *channels[(size_t) auxChannels[(size_t) a].load (std::memory_order_relaxed)];
            processBus (ac, n);
            const float ag = ac.mute.load (std::memory_order_relaxed) ? 0.0f : ac.gain.load (std::memory_order_relaxed);
            if (ag <= 0.0f) continue;
            const auto* AL = ac.buf.getReadPointer (0);
            const auto* AR = ac.buf.getReadPointer (1);
            if (masterCh >= 0)
            {
                auto& m = *channels[(size_t) masterCh];
                FloatVectorOperations::addWithMultiply (m.buf.getWritePointer (0), AL, ag, n);
                FloatVectorOperations::addWithMultiply (m.buf.getWritePointer (1), AR, ag, n);
            }
            for (int b = 0; b < nb; ++b)   // the return is heard in every bus too
            {
                auto& bc = *channels[(size_t) busChannels[(size_t) b].load (std::memory_order_relaxed)];
                FloatVectorOperations::addWithMultiply (bc.buf.getWritePointer (0), AL, ag, n);
                FloatVectorOperations::addWithMultiply (bc.buf.getWritePointer (1), AR, ag, n);
            }
            const int oL = ac.outL, oR = ac.outR;
            if (ac.stereo && oR < 0)
            {
                if (oL >= 0 && oL < numOut && out[oL] != nullptr)
                {
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, AL, ag * 0.5f, n);
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, AR, ag * 0.5f, n);
                }
            }
            else
            {
                if (oL >= 0 && oL < numOut && out[oL] != nullptr) FloatVectorOperations::addWithMultiply (out[oL] + offset, AL, ag, n);
                if (oR >= 0 && oR < numOut && out[oR] != nullptr) FloatVectorOperations::addWithMultiply (out[oR] + offset, AR, ag, n);
            }
        }

        for (int b = 0; b < nb; ++b)   // the buses: their inserts, then their own outputs
        {
            auto& bc = *channels[(size_t) busChannels[(size_t) b].load (std::memory_order_relaxed)];
            processBus (bc, n);
            const float bg = bc.mute.load (std::memory_order_relaxed) ? 0.0f : bc.gain.load (std::memory_order_relaxed);
            const auto* BL = bc.buf.getReadPointer (0);
            const auto* BR = bc.buf.getReadPointer (1);
            for (int m = 0; m < nm; ++m)   // this bus into each matrix (pre: after its inserts, post: after its fader)
            {
                const float s = bc.matrixSends[(size_t) m].load (std::memory_order_relaxed);
                if (s <= 0.0f) continue;
                const float tap = bc.matrixSendPre[(size_t) m].load (std::memory_order_relaxed) ? 1.0f : bg;
                if (tap <= 0.0f) continue;
                auto& mc = *channels[(size_t) matrixChannels[(size_t) m].load (std::memory_order_relaxed)];
                FloatVectorOperations::addWithMultiply (mc.buf.getWritePointer (0), BL, s * tap, n);
                FloatVectorOperations::addWithMultiply (mc.buf.getWritePointer (1), BR, s * tap, n);
            }
            if (bg <= 0.0f) continue;
            const int oL = bc.outL, oR = bc.outR;
            if (bc.stereo && oL >= 0 && oL < numOut && out[oL] != nullptr)
            {
                const float pan = bc.pan.load (std::memory_order_relaxed);   // -1 left .. +1 right
                const float lg = pan <= 0.0f ? 1.0f : 1.0f - pan;
                const float rg = pan >= 0.0f ? 1.0f : 1.0f + pan;
                FloatVectorOperations::addWithMultiply (out[oL] + offset, BL, bg * lg, n);
                if (oR >= 0 && oR < numOut && out[oR] != nullptr)
                    FloatVectorOperations::addWithMultiply (out[oR] + offset, BR, bg * rg, n);
                else
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, BR, bg * rg * 0.5f, n);
            }
            else if (oL >= 0 && oL < numOut && out[oL] != nullptr)   // a mono bus (or one output): L+R at -6 dB
            {
                FloatVectorOperations::addWithMultiply (out[oL] + offset, BL, bg * 0.5f, n);
                FloatVectorOperations::addWithMultiply (out[oL] + offset, BR, bg * 0.5f, n);
            }
        }
        if (masterCh >= 0)
        {
            auto& m = *channels[(size_t) masterCh];
            processBus (m, n);
            const float mg = m.mute.load (std::memory_order_relaxed) ? 0.0f : m.gain.load (std::memory_order_relaxed);
            const auto* ML = m.buf.getReadPointer (0);
            const auto* MR = m.buf.getReadPointer (1);
            for (int mi = 0; mi < nm; ++mi)   // Main LR into each matrix
            {
                const float s = m.matrixSends[(size_t) mi].load (std::memory_order_relaxed);
                if (s <= 0.0f) continue;
                const float tap = m.matrixSendPre[(size_t) mi].load (std::memory_order_relaxed) ? 1.0f : mg;
                if (tap <= 0.0f) continue;
                auto& mc = *channels[(size_t) matrixChannels[(size_t) mi].load (std::memory_order_relaxed)];
                FloatVectorOperations::addWithMultiply (mc.buf.getWritePointer (0), ML, s * tap, n);
                FloatVectorOperations::addWithMultiply (mc.buf.getWritePointer (1), MR, s * tap, n);
            }
            if (mg > 0.0f)
            {
                const int oL = m.outL, oR = m.outR;
                if (m.stereo && oL >= 0 && oL < numOut && out[oL] != nullptr)
                {
                    const float pan = m.pan.load (std::memory_order_relaxed);
                    const float lg = pan <= 0.0f ? 1.0f : 1.0f - pan;
                    const float rg = pan >= 0.0f ? 1.0f : 1.0f + pan;
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, ML, mg * lg, n);
                    if (oR >= 0 && oR < numOut && out[oR] != nullptr)
                        FloatVectorOperations::addWithMultiply (out[oR] + offset, MR, mg * rg, n);
                    else
                        FloatVectorOperations::addWithMultiply (out[oL] + offset, MR, mg * rg * 0.5f, n);
                }
                else if (oL >= 0 && oL < numOut && out[oL] != nullptr)
                {
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, ML, mg * 0.5f, n);
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, MR, mg * 0.5f, n);
                }
                // no channel soloed: the PAFL output monitors the Main LR
                if (paflCount.load (std::memory_order_relaxed) == 0)
                {
                    const int pl = paflOutputL(), pr = paflOutputR();
                    const float pan = m.pan.load (std::memory_order_relaxed);
                    const float lg = pan <= 0.0f ? 1.0f : 1.0f - pan;
                    const float rg = pan >= 0.0f ? 1.0f : 1.0f + pan;
                    if (pl >= 0 && pl < numOut && out[pl] != nullptr)
                    {
                        if (pr >= 0)
                            FloatVectorOperations::addWithMultiply (out[pl] + offset, ML, mg * lg, n);
                        else
                        {
                            FloatVectorOperations::addWithMultiply (out[pl] + offset, ML, mg * 0.5f, n);
                            FloatVectorOperations::addWithMultiply (out[pl] + offset, MR, mg * 0.5f, n);
                        }
                    }
                    if (pr >= 0 && pr < numOut && out[pr] != nullptr)
                        FloatVectorOperations::addWithMultiply (out[pr] + offset, MR, mg * rg, n);
                }
            }
        }

        for (int mi = 0; mi < nm; ++mi)   // the matrix outputs: inserts, then their own patch
        {
            auto& mc = *channels[(size_t) matrixChannels[(size_t) mi].load (std::memory_order_relaxed)];
            processBus (mc, n);
            const float mg = mc.mute.load (std::memory_order_relaxed) ? 0.0f : mc.gain.load (std::memory_order_relaxed);
            if (mg <= 0.0f) continue;
            const auto* XL = mc.buf.getReadPointer (0);
            const auto* XR = mc.buf.getReadPointer (1);
            const int oL = mc.outL, oR = mc.outR;
            if (mc.stereo && oL >= 0 && oL < numOut && out[oL] != nullptr)
            {
                const float pan = mc.pan.load (std::memory_order_relaxed);
                const float lg = pan <= 0.0f ? 1.0f : 1.0f - pan;
                const float rg = pan >= 0.0f ? 1.0f : 1.0f + pan;
                FloatVectorOperations::addWithMultiply (out[oL] + offset, XL, mg * lg, n);
                if (oR >= 0 && oR < numOut && out[oR] != nullptr)
                    FloatVectorOperations::addWithMultiply (out[oR] + offset, XR, mg * rg, n);
                else
                    FloatVectorOperations::addWithMultiply (out[oL] + offset, XR, mg * rg * 0.5f, n);
            }
            else if (oL >= 0 && oL < numOut && out[oL] != nullptr)
            {
                FloatVectorOperations::addWithMultiply (out[oL] + offset, XL, mg * 0.5f, n);
                FloatVectorOperations::addWithMultiply (out[oL] + offset, XR, mg * 0.5f, n);
            }
        }
    }
    nextJob.store (1 << 30, std::memory_order_release);
}

//==============================================================================
void Engine::moveRow (int fromRow, int toRow)
{
    fromRow = jlimit (0, numChannels() - 1, fromRow);
    toRow = jlimit (0, numChannels() - 1, toRow);
    const int ch = order[(size_t) fromRow];
    order.erase (order.begin() + fromRow);
    order.insert (order.begin() + toRow, ch);
}

//==============================================================================
static String safeName (const String& s) { return File::createLegalFileName (s).trim(); }

File Engine::presetFolder (const PluginDescription& d) const
{
    return dataDir.getChildFile ("Presets").getChildFile (safeName (d.manufacturerName + " - " + d.name));
}

bool Engine::savePreset (int ch, int slot, const String& name)
{
    auto& s = channel (ch).slots[slot];
    if (s.plugin == nullptr || name.trim().isEmpty())
        return false;
    MemoryBlock state;
    s.plugin->getStateInformation (state);
    XmlElement xml ("LIVERIG_PRESET");
    xml.setAttribute ("name", name.trim());
    xml.setAttribute ("plugin", s.desc.createIdentifierString());
    xml.createNewChildElement ("STATE")->addTextElement (state.toBase64Encoding());
    auto f = presetFolder (s.desc).getChildFile (safeName (name) + ".lrpreset");
    f.getParentDirectory().createDirectory();
    if (! xml.writeTo (f))
        return false;
    s.preset = name.trim();
    return true;
}

bool Engine::loadPreset (int ch, int slot, const File& f)
{
    auto& s = channel (ch).slots[slot];
    auto xml = parseXML (f);
    if (s.plugin == nullptr || xml == nullptr)
        return false;
    MemoryBlock state;
    if (auto* st = xml->getChildByName ("STATE"))
        state.fromBase64Encoding (st->getAllSubText());
    if (state.getSize() == 0)
        return false;
    s.plugin->setStateInformation (state.getData(), (int) state.getSize());
    s.preset = xml->getStringAttribute ("name", f.getFileNameWithoutExtension());
    return true;
}

bool Engine::saveChain (int ch, const String& name)
{
    if (name.trim().isEmpty())
        return false;
    XmlElement xml ("LIVERIG_CHAIN");
    xml.setAttribute ("name", name.trim());
    writeSlots (ch, xml);
    channel (ch).chain = name.trim();
    auto f = chainFolder().getChildFile (safeName (name) + ".lrchain");
    f.getParentDirectory().createDirectory();
    return xml.writeTo (f);
}

void Engine::loadChain (int ch, const File& f, StringArray& errors)
{
    auto xml = parseXML (f);
    if (xml == nullptr)
        return;
    clearChannel (ch);
    readSlots (ch, *xml, errors);
    channel (ch).chain = xml->getStringAttribute ("name", f.getFileNameWithoutExtension());
}

//==============================================================================
void Engine::writeSlots (int ch, XmlElement& e)
{
    auto& c = channel (ch);
    for (int s = 0; s < c.slots.size(); ++s)
    {
        auto& slot = c.slots[s];
        if (slot.plugin == nullptr && slot.offline != nullptr)
        {
            auto* kept = new XmlElement (*slot.offline);   // as it was saved, at its current slot
            kept->setAttribute ("index", s);
            kept->setAttribute ("bypass", slot.bypass.load());
            kept->setAttribute ("preset", slot.preset);
            e.addChildElement (kept);
            continue;
        }
        if (slot.plugin == nullptr)
            continue;
        auto* se = e.createNewChildElement ("SLOT");
        se->setAttribute ("index", s);
        se->setAttribute ("bypass", slot.bypass.load());
        se->setAttribute ("preset", slot.preset);
        if (slot.sidechain >= 0) se->setAttribute ("sidechain", slot.sidechain);
        if (slot.mix.load() < 0.999f) se->setAttribute ("mix", (double) slot.mix.load());
        se->addChildElement (slot.desc.createXml().release());
        MemoryBlock state;
        slot.plugin->getStateInformation (state);
        se->createNewChildElement ("STATE")->addTextElement (state.toBase64Encoding());
    }
}

void Engine::readSlots (int ch, const XmlElement& e, StringArray& errors)
{
    auto& c = channel (ch);
    for (auto* se : e.getChildWithTagNameIterator ("SLOT"))
    {
        const int s = se->getIntAttribute ("index", -1);
        auto* pe = se->getChildByName ("PLUGIN");
        PluginDescription desc;
        if (s < 0 || s > 4096 || pe == nullptr || ! desc.loadFromXml (*pe))
            continue;
        if (s >= c.slots.size() - 1)
        {
            const SpinLock::ScopedLockType l (c.lock);
            c.slots.resize (s + 2);
        }
        // loadPlugin tidies the strip (packing it to the front), so a sparse index in the file does not
        // stay where it was: remember where the plugin will land before loading it
        int placed = 0;
        for (int i = 0; i < s && i < c.slots.size(); ++i)
            if (! c.slots[i].isEmpty()) ++placed;
        MemoryBlock state;
        if (auto* st = se->getChildByName ("STATE"))
            state.fromBase64Encoding (st->getAllSubText());
        String err;
        if (loadPlugin (ch, s, desc, err, &state))
        {
            placed = jlimit (0, jmax (0, c.slots.size() - 1), placed);
            c.slots[placed].bypass = se->getBoolAttribute ("bypass");
            c.slots[placed].preset = se->getStringAttribute ("preset");
            if (const int sc = se->getIntAttribute ("sidechain", -1); sc >= 0)
                setSidechain (ch, placed, sc);
            c.slots[placed].mix = (float) se->getDoubleAttribute ("mix", 1.0);
        }
        else
        {
            // keep it, so the session still has it when it goes back to a computer that can load it
            auto& sl = c.slots[s];
            sl.offline = std::make_unique<XmlElement> (*se);
            sl.name = desc.name;
            sl.vendor = desc.manufacturerName;
            sl.desc = desc;
            sl.bypass = se->getBoolAttribute ("bypass");
            sl.preset = se->getStringAttribute ("preset");
           #if ! JUCE_ANDROID   // on Android every Windows plugin is offline: no need to list them all
            errors.add (c.name + " / insert "_t + String (s + 1) + ": " + desc.name + " - " + err);
           #endif
        }
    }
}

std::unique_ptr<XmlElement> Engine::saveRig()
{
    auto rig = std::make_unique<XmlElement> ("LIVERIG");
    rig->setAttribute ("version", 2);
    rig->setAttribute ("visibleChannels", visibleChannels);
    for (int row = 0; row < visibleChannels; ++row)   // free channels hold nothing worth saving
    {
        const int ch = order[(size_t) row];
        auto& c = channel (ch);
        auto* e = rig->createNewChildElement ("CHANNEL");
        e->setAttribute ("index", ch);
        e->setAttribute ("row", row);
        e->setAttribute ("name", c.name);
        e->setAttribute ("colour", c.colour);
        e->setAttribute ("stereo", c.stereo);
        e->setAttribute ("dualOut", c.dualOut);
        e->setAttribute ("chain", c.chain);
        e->setAttribute ("inL", c.inL.load());
        e->setAttribute ("inR", c.inR.load());
        e->setAttribute ("outL", c.outL.load());
        e->setAttribute ("outR", c.outR.load());
        e->setAttribute ("gain", (double) c.gain.load());
        e->setAttribute ("pan", (double) c.pan.load());
        e->setAttribute ("mute", c.mute.load());
        auto* sends = e->createNewChildElement ("SENDS");
        for (int b = 0; b < numBuses(); ++b)
            if (const float lvl = c.sends[(size_t) b].load(); lvl > 0.0f)
            {
                auto* se = sends->createNewChildElement ("SEND");
                se->setAttribute ("bus", b);
                se->setAttribute ("level", (double) lvl);
                se->setAttribute ("pre", c.sendPre[(size_t) b].load());
            }
        for (int a = 0; a < numAux(); ++a)
            if (c.auxSendOn[(size_t) a].load())
            {
                auto* ae = sends->createNewChildElement ("AUXSEND");
                ae->setAttribute ("aux", a);
                ae->setAttribute ("level", (double) c.auxSends[(size_t) a].load());
                ae->setAttribute ("pre", c.auxSendPre[(size_t) a].load());
                ae->setAttribute ("mute", c.auxSendMute[(size_t) a].load());
            }
        writeSlots (ch, *e);
    }
    for (int b = 0; b < numBuses(); ++b)
    {
        const int ch = busChannel (b);
        auto& c = channel (ch);
        auto* e = rig->createNewChildElement ("BUS");
        e->setAttribute ("index", b);
        e->setAttribute ("name", c.name);
        e->setAttribute ("colour", c.colour);
        e->setAttribute ("stereo", c.stereo);
        e->setAttribute ("pan", (double) c.pan.load());
        e->setAttribute ("gain", (double) c.gain.load());
        e->setAttribute ("mute", c.mute.load());
        e->setAttribute ("pre", c.busPre.load());
        e->setAttribute ("outL", c.outL.load());
        e->setAttribute ("outR", c.outR.load());
        for (int m = 0; m < numMatrices(); ++m)
            if (const float lvl = c.matrixSends[(size_t) m].load(); lvl > 0.0f || c.matrixSendPre[(size_t) m].load())
            {
                auto* mse = e->createNewChildElement ("MATRIXSEND");
                mse->setAttribute ("matrix", m);
                mse->setAttribute ("level", (double) lvl);
                mse->setAttribute ("pre", c.matrixSendPre[(size_t) m].load());
            }
        writeSlots (ch, *e);
    }
    for (int a = 0; a < numAux(); ++a)
    {
        const int ch = auxChannel (a);
        if (ch < 0) continue;
        auto& c = channel (ch);
        auto* e = rig->createNewChildElement ("AUX");
        e->setAttribute ("index", a);
        e->setAttribute ("name", c.name);
        e->setAttribute ("colour", c.colour);
        e->setAttribute ("stereo", c.stereo);
        e->setAttribute ("pan", (double) c.pan.load());
        e->setAttribute ("gain", (double) c.gain.load());
        e->setAttribute ("mute", c.mute.load());
        e->setAttribute ("outL", c.outL.load());
        e->setAttribute ("outR", c.outR.load());
        writeSlots (ch, *e);
    }
    for (int m = 0; m < numMatrices(); ++m)
    {
        const int ch = matrixChannel (m);
        if (ch < 0) continue;
        auto& c = channel (ch);
        auto* e = rig->createNewChildElement ("MATRIX");
        e->setAttribute ("index", m);
        e->setAttribute ("name", c.name);
        e->setAttribute ("colour", c.colour);
        e->setAttribute ("stereo", c.stereo);
        e->setAttribute ("pan", (double) c.pan.load());
        e->setAttribute ("gain", (double) c.gain.load());
        e->setAttribute ("mute", c.mute.load());
        e->setAttribute ("outL", c.outL.load());
        e->setAttribute ("outR", c.outR.load());
        writeSlots (ch, *e);
    }
    if (masterCh >= 0)
    {
        auto& m = channel (masterCh);
        auto* e = rig->createNewChildElement ("MASTER");
        e->setAttribute ("stereo", m.stereo);
        e->setAttribute ("colour", m.colour);
        e->setAttribute ("pan", (double) m.pan.load());
        e->setAttribute ("gain", (double) m.gain.load());
        e->setAttribute ("mute", m.mute.load());
        e->setAttribute ("outL", m.outL.load());
        e->setAttribute ("outR", m.outR.load());
        for (int mi = 0; mi < numMatrices(); ++mi)
            if (const float lvl = m.matrixSends[(size_t) mi].load(); lvl > 0.0f || m.matrixSendPre[(size_t) mi].load())
            {
                auto* mse = e->createNewChildElement ("MATRIXSEND");
                mse->setAttribute ("matrix", mi);
                mse->setAttribute ("level", (double) lvl);
                mse->setAttribute ("pre", m.matrixSendPre[(size_t) mi].load());
            }
        writeSlots (masterCh, *e);
    }
    if (! groups.empty())
    {
        auto* ge = rig->createNewChildElement ("GROUPS");
        for (auto& g : groups)
        {
            auto* one = ge->createNewChildElement ("GROUP");
            one->setAttribute ("name", g.name);
            one->setAttribute ("db", (double) g.db);
            one->setAttribute ("colour", g.colour);
            for (int ch : g.members)
                one->createNewChildElement ("MEMBER")->setAttribute ("ch", ch);
        }
    }
    {
        auto* mge = rig->createNewChildElement ("MUTEGROUPS");
        writeMuteGroups (*mge);
        auto* ve = rig->createNewChildElement ("VIEWS");
        writeViews (*ve);
    }
    return rig;
}

void Engine::writeChannelSettings (int ch, XmlElement& e)
{
    auto& c = channel (ch);
    e.setAttribute ("index", ch);
    e.setAttribute ("name", c.name);
    e.setAttribute ("colour", c.colour);
    e.setAttribute ("stereo", c.stereo);
    e.setAttribute ("dualOut", c.dualOut);
    e.setAttribute ("chain", c.chain);
    e.setAttribute ("inL", c.inL.load());
    e.setAttribute ("inR", c.inR.load());
    e.setAttribute ("outL", c.outL.load());
    e.setAttribute ("outR", c.outR.load());
    e.setAttribute ("gain", (double) c.gain.load());
    e.setAttribute ("pan", (double) c.pan.load());
    e.setAttribute ("mute", c.mute.load());
}

void Engine::addOfflineSlot (int ch, int slot, const PluginDescription& d)
{
    auto& c = channel (ch);
    if (slot >= c.slots.size() - 1)
    {
        const SpinLock::ScopedLockType l (c.lock);
        c.slots.resize (slot + 2);
    }
    auto& s = c.slots[slot];
    if (s.plugin != nullptr && beforePluginRemoved)
        beforePluginRemoved (ch, slot);
    std::unique_ptr<AudioPluginInstance> old;
    auto x = std::make_unique<XmlElement> ("SLOT");
    x->setAttribute ("index", slot);
    x->setAttribute ("bypass", false);
    x->addChildElement (d.createXml().release());
    {
        const SpinLock::ScopedLockType l (c.lock);
        old = std::move (s.plugin);
        s.offline = std::move (x);
        s.name = d.name;
        s.vendor = d.manufacturerName;
        s.desc = d;
        s.preset = {};
        s.bypass = false;
        s.sidechain = -1;
        s.mix = 1.0f;
    }
    old.reset();
    updateActive (ch);
    tidySlots (ch);
}

static int channelColourFrom (const XmlElement& e)
{
    const int colour = e.getIntAttribute ("colour", Palette::defaultChannelColour);
    return colour >= 0 && colour < Palette::numChannelColours ? colour : Palette::defaultChannelColour;
}

void Engine::applyChannelSettings (int ch, const XmlElement& e)
{
    ensureChannels (ch + 1);
    auto& c = channel (ch);
    c.name = e.getStringAttribute ("name", c.name);
    c.colour = channelColourFrom (e);
    c.chain = e.getStringAttribute ("chain");
    c.gain = (float) e.getDoubleAttribute ("gain", 1.0);
    c.pan = (float) e.getDoubleAttribute ("pan", 0.0);
    c.mute = e.getBoolAttribute ("mute");
    c.stereo = e.getBoolAttribute ("stereo");
    c.dualOut = e.getBoolAttribute ("dualOut");
    setIO (ch, e.getIntAttribute ("inL", -1), e.getIntAttribute ("inR", -1), e.getIntAttribute ("outL", -1), e.getIntAttribute ("outR", -1));
}

void Engine::applyChannelSlots (int ch, const XmlElement& e, StringArray& errors)
{
    ensureChannels (ch + 1);
    auto& c = channel (ch);
    // the same plugin in every slot, here and there?
    std::map<int, const XmlElement*> wanted;
    for (auto* se : e.getChildWithTagNameIterator ("SLOT"))
        wanted[se->getIntAttribute ("index", -1)] = se;
    bool same = true;
    int here = 0;
    for (int s = 0; s < c.slots.size(); ++s)
    {
        auto& sl = c.slots[s];
        if (sl.isEmpty()) continue;
        ++here;
        auto it = wanted.find (s);
        PluginDescription d;
        if (it == wanted.end() || it->second->getChildByName ("PLUGIN") == nullptr || ! d.loadFromXml (*it->second->getChildByName ("PLUGIN"))
            || d.createIdentifierString() != sl.desc.createIdentifierString())
            same = false;
    }
    same = same && here == (int) wanted.size();
    if (same)
    {
        for (auto& [s, se] : wanted)
        {
            auto& sl = c.slots[s];
            sl.bypass = se->getBoolAttribute ("bypass");
            sl.preset = se->getStringAttribute ("preset");
            if (sl.plugin != nullptr)
            {
                if (const int sc = se->getIntAttribute ("sidechain", -1); sc != sl.sidechain) setSidechain (ch, s, sc);
                if (const float m = (float) se->getDoubleAttribute ("mix", 1.0); std::abs (m - sl.mix.load()) > 1e-6f) setMix (ch, s, m);
            }
        }
        updateActive (ch);
        return;
    }
    clearChannel (ch);
    readSlots (ch, e, errors);
    tidySlots (ch);
    updateActive (ch);
}

void Engine::loadRig (const XmlElement& rig, StringArray& errors)
{
    for (int b = 0; b < numBuses(); ++b)   // drop the buses of the rig being replaced
        if (const int ch = busChannel (b); ch >= 0)
        {
            resetChannel (ch);
            channel (ch).isBus = false;
        }
    busCount.store (0, std::memory_order_release);
    for (int a = 0; a < numAux(); ++a)     // and the aux returns
        if (const int ch = auxChannel (a); ch >= 0)
        {
            resetChannel (ch);
            channel (ch).isAux = false;
        }
    auxCount.store (0, std::memory_order_release);
    for (int m = 0; m < numMatrices(); ++m)   // and the matrix outputs
        if (const int ch = matrixChannel (m); ch >= 0)
        {
            resetChannel (ch);
            channel (ch).isMatrix = false;
        }
    matrixCount.store (0, std::memory_order_release);
    groups.clear();
    muteGroups.clear();
    views.clear();
    // enough channels for every one the session names, and every track
    int needed = rig.getIntAttribute ("visibleChannels", 0);
    for (auto* e : rig.getChildWithTagNameIterator ("CHANNEL"))
        needed = jmax (needed, e->getIntAttribute ("index", -1) + 1);
    needed = jmin (needed, kChannelCapacity);
    while (numChannels() < needed)
        newChannel();
    if (masterCh >= 0 && masterCh < needed)
    {
        // the session's channels include the slot the master had: move the master past them
        auto& old = channel (masterCh);
        old.isBus = old.isMaster = false;
        old.active = false;
        masterCh = newChannel();
    }
    const int total = numChannels();
    for (int ch = 0; ch < total; ++ch)
    {
        clearChannel (ch);
        order[(size_t) ch] = ch;
        for (auto& s : channel (ch).auxSends) s.store (0.0f, std::memory_order_relaxed);
        for (auto& s : channel (ch).auxSendPre) s.store (false, std::memory_order_relaxed);
        for (auto& s : channel (ch).auxSendMute) s.store (false, std::memory_order_relaxed);
        for (auto& s : channel (ch).auxSendOn) s.store (false, std::memory_order_relaxed);
        for (auto& s : channel (ch).matrixSends) s.store (0.0f, std::memory_order_relaxed);
        for (auto& s : channel (ch).matrixSendPre) s.store (false, std::memory_order_relaxed);
        channel (ch).muteGroupActive.store (false, std::memory_order_relaxed);
    }
    if (masterCh >= 0)
    {
        resetChannel (masterCh);
        auto& m = channel (masterCh);
        m.isBus = m.isMaster = true;
        m.active = false;
        m.name = "Master";
        m.stereo = true;
        m.gain = 1.0f;
        m.mute = false;
        m.pan = 0.0f;
        m.inL = m.inR = m.outL = m.outR = -1;
    }

    visibleChannels = jlimit (0, total, rig.getIntAttribute ("visibleChannels", 0));
    std::vector<bool> used ((size_t) total, false);
    std::vector<int> rows ((size_t) total, -1);
    for (auto* e : rig.getChildWithTagNameIterator ("CHANNEL"))
    {
        const int ch = e->getIntAttribute ("index", -1);
        if (ch < 0 || ch >= total)
            continue;
        auto& c = channel (ch);
        c.name = e->getStringAttribute ("name", "Canal "_t + String (ch + 1));
        c.colour = channelColourFrom (*e);
        c.chain = e->getStringAttribute ("chain");
        c.gain = (float) e->getDoubleAttribute ("gain", 1.0);
        c.pan = (float) e->getDoubleAttribute ("pan", 0.0);
        c.mute = e->getBoolAttribute ("mute");
        setIO (ch, e->getIntAttribute ("inL", -1), e->getIntAttribute ("inR", -1),
               e->getIntAttribute ("outL", -1), e->getIntAttribute ("outR", -1));
        c.stereo = e->getBoolAttribute ("stereo", c.inR >= 0 || c.outR >= 0);
        c.dualOut = ! c.stereo && e->getBoolAttribute ("dualOut", c.outR >= 0);
        const int row = e->getIntAttribute ("row", -1);
        if (row >= 0 && row < total && rows[(size_t) row] < 0 && ! used[(size_t) ch])
        {
            rows[(size_t) row] = ch;
            used[(size_t) ch] = true;
        }
        readSlots (ch, *e, errors);
        tidySlots (ch);
    }

    // rebuild the row order: saved rows first, any channel without one fills the gaps
    int next = 0;
    for (int row = 0; row < total; ++row)
    {
        if (rows[(size_t) row] < 0)
        {
            while (used[(size_t) next]) ++next;
            rows[(size_t) row] = next;
            used[(size_t) next] = true;
        }
        order[(size_t) row] = rows[(size_t) row];
    }

    // channels past the last track are free: nothing routed, nothing loaded
    for (int row = visibleChannels; row < total; ++row)
        if (channel (order[(size_t) row]).active)
            resetChannel (order[(size_t) row]);

    // buses after the tracks (their slots are the send targets), then the exact send levels
    for (int row = 0; row < visibleChannels; ++row)
        for (auto& s : channel (order[(size_t) row]).sends)
            s.store (0.0f, std::memory_order_relaxed);

    for (auto* e : rig.getChildWithTagNameIterator ("BUS"))
    {
        const int slot = addBus();
        if (slot < 0) break;
        const int ch = busChannel (slot);
        auto& c = channel (ch);
        c.name = e->getStringAttribute ("name", c.name);
        c.colour = channelColourFrom (*e);
        c.stereo = e->getBoolAttribute ("stereo", false);
        c.pan = (float) e->getDoubleAttribute ("pan", 0.0);
        c.gain = (float) e->getDoubleAttribute ("gain", 1.0);
        c.mute = e->getBoolAttribute ("mute", false);
        c.busPre = e->getBoolAttribute ("pre", true);
        c.outL = e->getIntAttribute ("outL", -1);
        c.outR = e->getIntAttribute ("outR", -1);
        readSlots (ch, *e, errors);
        tidySlots (ch);
    }

    for (auto* e : rig.getChildWithTagNameIterator ("AUX"))
    {
        const int slot = addAux();
        if (slot < 0) break;
        const int ch = auxChannel (slot);
        auto& c = channel (ch);
        c.name = e->getStringAttribute ("name", c.name);
        c.colour = channelColourFrom (*e);
        c.stereo = e->getBoolAttribute ("stereo", false);
        c.pan = (float) e->getDoubleAttribute ("pan", 0.0);
        c.gain = (float) e->getDoubleAttribute ("gain", 1.0);
        c.mute = e->getBoolAttribute ("mute", false);
        c.outL = e->getIntAttribute ("outL", -1);
        c.outR = e->getIntAttribute ("outR", -1);
        readSlots (ch, *e, errors);
        tidySlots (ch);
    }

    for (auto* e : rig.getChildWithTagNameIterator ("MATRIX"))
    {
        const int slot = addMatrix();
        if (slot < 0) break;
        const int ch = matrixChannel (slot);
        auto& c = channel (ch);
        c.name = e->getStringAttribute ("name", c.name);
        c.colour = channelColourFrom (*e);
        c.stereo = e->getBoolAttribute ("stereo", false);
        c.pan = (float) e->getDoubleAttribute ("pan", 0.0);
        c.gain = (float) e->getDoubleAttribute ("gain", 1.0);
        c.mute = e->getBoolAttribute ("mute", false);
        c.outL = e->getIntAttribute ("outL", -1);
        c.outR = e->getIntAttribute ("outR", -1);
        readSlots (ch, *e, errors);
        tidySlots (ch);
    }

    // the Main/bus sends into each matrix
    for (auto* e : rig.getChildWithTagNameIterator ("BUS"))
    {
        const int ch = busChannel (e->getIntAttribute ("index", -1));
        if (ch < 0) continue;
        for (auto* me : e->getChildWithTagNameIterator ("MATRIXSEND"))
        {
            const int m = me->getIntAttribute ("matrix", -1);
            setMatrixSend (ch, m, (float) me->getDoubleAttribute ("level", 0.0));
            setMatrixSendPre (ch, m, me->getBoolAttribute ("pre", false));
        }
    }
    if (masterCh >= 0)
        if (auto* me = rig.getChildByName ("MASTER"))
            for (auto* xe : me->getChildWithTagNameIterator ("MATRIXSEND"))
            {
                const int m = xe->getIntAttribute ("matrix", -1);
                setMatrixSend (masterCh, m, (float) xe->getDoubleAttribute ("level", 0.0));
                setMatrixSendPre (masterCh, m, xe->getBoolAttribute ("pre", false));
            }

    for (auto* e : rig.getChildWithTagNameIterator ("CHANNEL"))
    {
        const int ch = e->getIntAttribute ("index", -1);
        if (ch < 0 || ch >= total) continue;
        for (auto* se : e->getChildWithTagNameIterator ("SEND"))
        {
            const int bus = se->getIntAttribute ("bus", -1);
            setSend (ch, bus, (float) se->getDoubleAttribute ("level", 0.0));
            setSendPre (ch, bus, se->getBoolAttribute ("pre", true));
        }
        for (auto* ae : e->getChildWithTagNameIterator ("AUXSEND"))
        {
            const int aux = ae->getIntAttribute ("aux", -1);
            if (! addAuxSend (ch, aux)) continue;
            setAuxSend (ch, aux, (float) ae->getDoubleAttribute ("level", 0.0));
            setAuxSendPre (ch, aux, ae->getBoolAttribute ("pre", false));
            setAuxSendMute (ch, aux, ae->getBoolAttribute ("mute", false));
        }
        for (auto* me : e->getChildWithTagNameIterator ("MATRIXSEND"))
        {
            const int m = me->getIntAttribute ("matrix", -1);
            setMatrixSend (ch, m, (float) me->getDoubleAttribute ("level", 0.0));
            setMatrixSendPre (ch, m, me->getBoolAttribute ("pre", false));
        }
    }
    if (masterCh >= 0)
        if (auto* me = rig.getChildByName ("MASTER"))
        {
            auto& m = channel (masterCh);
            m.stereo = me->getBoolAttribute ("stereo", true);
            m.colour = channelColourFrom (*me);
            m.pan = (float) me->getDoubleAttribute ("pan", 0.0);
            m.gain = (float) me->getDoubleAttribute ("gain", 1.0);
            m.mute = me->getBoolAttribute ("mute", false);
            m.outL = me->getIntAttribute ("outL", -1);
            m.outR = me->getIntAttribute ("outR", -1);
            StringArray slotErrors;
            applyChannelSlots (masterCh, *me, slotErrors);
            errors.addArray (slotErrors);
        }
    if (auto* ge = rig.getChildByName ("GROUPS"))
        applyGroups (*ge);
    if (auto* mge = rig.getChildByName ("MUTEGROUPS"))
        applyMuteGroups (*mge);
    if (auto* ve = rig.getChildByName ("VIEWS"))
        applyViews (*ve);
    else
        ensureDefaultViews();
}

void Engine::writeBuses (XmlElement& e)
{
    for (int b = 0; b < numBuses(); ++b)
    {
        const int ch = busChannel (b);
        if (ch < 0) continue;
        auto& c = channel (ch);
        auto* be = e.createNewChildElement ("BUS");
        be->setAttribute ("index", b);
        be->setAttribute ("name", c.name);
        be->setAttribute ("colour", c.colour);
        be->setAttribute ("stereo", c.stereo);
        be->setAttribute ("pan", (double) c.pan.load());
        be->setAttribute ("gain", (double) c.gain.load());
        be->setAttribute ("mute", c.mute.load());
        be->setAttribute ("pre", c.busPre.load());
        be->setAttribute ("outL", c.outL.load());
        be->setAttribute ("outR", c.outR.load());
        writeSlots (ch, *be);
    }
    if (masterCh >= 0)
    {
        auto& m = channel (masterCh);
        auto* me = e.createNewChildElement ("MASTER");
        me->setAttribute ("stereo", m.stereo);
        me->setAttribute ("colour", m.colour);
        me->setAttribute ("pan", (double) m.pan.load());
        me->setAttribute ("gain", (double) m.gain.load());
        me->setAttribute ("mute", m.mute.load());
        me->setAttribute ("outL", m.outL.load());
        me->setAttribute ("outR", m.outR.load());
        writeSlots (masterCh, *me);
    }
}

void Engine::writeBusSettings (XmlElement& e)
{
    for (int b = 0; b < numBuses(); ++b)
    {
        const int ch = busChannel (b);
        if (ch < 0) continue;
        auto& c = channel (ch);
        auto* be = e.createNewChildElement ("BUS");
        be->setAttribute ("index", b);
        be->setAttribute ("name", c.name);
        be->setAttribute ("colour", c.colour);
        be->setAttribute ("stereo", c.stereo);
        be->setAttribute ("pan", (double) c.pan.load());
        be->setAttribute ("gain", (double) c.gain.load());
        be->setAttribute ("mute", c.mute.load());
        be->setAttribute ("pre", c.busPre.load());
        be->setAttribute ("outL", c.outL.load());
        be->setAttribute ("outR", c.outR.load());
    }
    if (masterCh >= 0)
    {
        auto& m = channel (masterCh);
        auto* me = e.createNewChildElement ("MASTER");
        me->setAttribute ("stereo", m.stereo);
        me->setAttribute ("colour", m.colour);
        me->setAttribute ("pan", (double) m.pan.load());
        me->setAttribute ("gain", (double) m.gain.load());
        me->setAttribute ("mute", m.mute.load());
        me->setAttribute ("outL", m.outL.load());
        me->setAttribute ("outR", m.outR.load());
    }
}

void Engine::applyBusSettings (const XmlElement& e)
{
    for (auto* be : e.getChildWithTagNameIterator ("BUS"))
    {
        const int slot = be->getIntAttribute ("index", -1);
        const int ch = busChannel (slot);
        if (ch < 0) continue;
        auto& c = channel (ch);
        c.name = be->getStringAttribute ("name", c.name);
        c.colour = channelColourFrom (*be);
        c.stereo = be->getBoolAttribute ("stereo", false);
        c.pan = (float) be->getDoubleAttribute ("pan", 0.0);
        c.gain = (float) be->getDoubleAttribute ("gain", 1.0);
        c.mute = be->getBoolAttribute ("mute", false);
        c.busPre = be->getBoolAttribute ("pre", true);
        c.outL = be->getIntAttribute ("outL", -1);
        c.outR = be->getIntAttribute ("outR", -1);
    }
    if (masterCh >= 0)
        if (auto* me = e.getChildByName ("MASTER"))
        {
            auto& m = channel (masterCh);
            m.stereo = me->getBoolAttribute ("stereo", true);
            m.colour = channelColourFrom (*me);
            m.pan = (float) me->getDoubleAttribute ("pan", 0.0);
            m.gain = (float) me->getDoubleAttribute ("gain", 1.0);
            m.mute = me->getBoolAttribute ("mute", false);
            m.outL = me->getIntAttribute ("outL", -1);
            m.outR = me->getIntAttribute ("outR", -1);
        }
}

void Engine::applyBuses (const XmlElement& e, StringArray& errors)
{
    int wanted = 0;
    for (auto* be : e.getChildWithTagNameIterator ("BUS"))
        if (be != nullptr) ++wanted;
    while (numBuses() > wanted)
        removeBus (numBuses() - 1);
    int slot = 0;
    for (auto* be : e.getChildWithTagNameIterator ("BUS"))
    {
        if (slot >= numBuses())
            if (addBus() < 0) break;
        const int ch = busChannel (slot);
        if (ch < 0) break;
        auto& c = channel (ch);
        c.name = be->getStringAttribute ("name", c.name);
        c.colour = channelColourFrom (*be);
        c.stereo = be->getBoolAttribute ("stereo", false);
        c.pan = (float) be->getDoubleAttribute ("pan", 0.0);
        c.gain = (float) be->getDoubleAttribute ("gain", 1.0);
        c.mute = be->getBoolAttribute ("mute", false);
        c.busPre = be->getBoolAttribute ("pre", true);
        c.outL = be->getIntAttribute ("outL", -1);
        c.outR = be->getIntAttribute ("outR", -1);
        StringArray slotErrors;
        applyChannelSlots (ch, *be, slotErrors);
        errors.addArray (slotErrors);
        ++slot;
    }
    if (masterCh >= 0)
        if (auto* me = e.getChildByName ("MASTER"))
        {
            auto& m = channel (masterCh);
            m.stereo = me->getBoolAttribute ("stereo", true);
            m.colour = channelColourFrom (*me);
            m.pan = (float) me->getDoubleAttribute ("pan", 0.0);
            m.gain = (float) me->getDoubleAttribute ("gain", 1.0);
            m.mute = me->getBoolAttribute ("mute", false);
            m.outL = me->getIntAttribute ("outL", -1);
            m.outR = me->getIntAttribute ("outR", -1);
            StringArray slotErrors;
            applyChannelSlots (masterCh, *me, slotErrors);
            errors.addArray (slotErrors);
        }
}

void Engine::writeSends (XmlElement& e)
{
    for (int row = 0; row < visibleChannels; ++row)
    {
        const int ch = order[(size_t) row];
        auto* ce = e.createNewChildElement ("CHANNEL");
        ce->setAttribute ("index", ch);
        for (int b = 0; b < numBuses(); ++b)
            if (const float lvl = channel (ch).sends[(size_t) b].load(); lvl > 0.0f)
            {
                auto* se = ce->createNewChildElement ("SEND");
                se->setAttribute ("bus", b);
                se->setAttribute ("level", (double) lvl);
                se->setAttribute ("pre", channel (ch).sendPre[(size_t) b].load());
            }
    }
}

void Engine::applySends (const XmlElement& e)
{
    for (auto* ce : e.getChildWithTagNameIterator ("CHANNEL"))
    {
        const int ch = ce->getIntAttribute ("index", -1);
        if (ch < 0 || ch >= numChannels()) continue;
        auto& c = channel (ch);
        for (auto& s : c.sends) s.store (0.0f, std::memory_order_relaxed);
        for (auto* se : ce->getChildWithTagNameIterator ("SEND"))
        {
            const int bus = se->getIntAttribute ("bus", -1);
            setSend (ch, bus, (float) se->getDoubleAttribute ("level", 0.0));
            setSendPre (ch, bus, se->getBoolAttribute ("pre", true));
        }
    }
}
