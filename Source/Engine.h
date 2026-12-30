#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "Palette.h"
#include "Latency.h"
#include "Recorder.h"
#include <atomic>
#include <array>
#include <functional>

// The rig: as many channels as the computer can run, each a stereo strip with as many insert
// slots as it needs. Device input(s) -> inserts -> gain/mute -> device output(s).
// Channels are processed in parallel on a small pool of realtime worker threads;
// idle channels (nothing routed, no plugins) cost nothing.

constexpr int kChannelCapacity = 65536;   // the channel table is reserved once, so the audio thread can read it while tracks are added
constexpr int kMinSlots = 6;              // inserts every track shows; there is always one free slot after the last plugin
constexpr int kMaxDeviceChannels = 256;   // device inputs/outputs opened
constexpr int kMaxPluginCh = 16;  // widest bus a plugin gets (channels beyond 2 are silent)
constexpr int kMaxBuses = 64;     // mix buses (each one is a full strip; sends from every track)
constexpr int kMaxAux = 16;       // aux returns (a bus-like destination with a return channel of its own)
constexpr int kMaxMatrices = 16;  // matrix outputs: the Main LR and every bus feed them, then they go to a physical out

struct Slot
{
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::atomic<bool> bypass { false };
    int ioChannels = 2;
    int mainChannels = 2, sideChannels = 0;   // the plugin's main input and (when on) its sidechain input
    int sidechain = -1;                       // the track whose input feeds the sidechain, -1 = none
    std::atomic<float> mix { 1.0f };          // dry/wet: 1 = only the plugin, 0 = only the dry signal
    juce::AudioBuffer<float> dryDelay;        // the dry signal delayed by the plugin's latency, so the blend lines up
    int dryPos = 0, latency = 0;
    bool monoOut = false;
    juce::String name, vendor;   // cached: some plugins (Waves) answer slowly
    juce::PluginDescription desc;
    juce::String preset;         // name of the LiveRig preset last recalled or saved
    // A plugin that can't be loaded here (a Windows plugin on Android, or one missing from this
    // computer): its saved slot is kept as-is, shown as an OFFLINE card, passes audio through,
    // and is written back unchanged when the session is saved.
    std::unique_ptr<juce::XmlElement> offline;
    bool isEmpty() const { return plugin == nullptr && offline == nullptr; }
};

// A VCA-like control group: no audio path, no inserts. Its fader moves every member track's
// fader by the same dB, and its "inserts" are the member tracks.
constexpr float kGroupFaderRestDb = -20.0f;   // group levers rest here, with room to raise and lower

struct ControlGroup
{
    juce::String name;
    float db = kGroupFaderRestDb;
    int colour = -1;             // the tab's colour (-1: the group blue)
    std::vector<int> members;   // track channel indices
};

struct MuteGroup
{
    juce::String name;
    bool active = false;
    std::vector<int> members;
};

// A custom view: a named selection of strips the mixer shows. Its items may be tracks, control
// groups and bus masters, so a view can be, for example, just the drums and their groups.
struct CustomView
{
    struct Item { int kind = 0, index = 0; };   // 0 track, 1 group, 2 bus
    juce::String name;
    std::vector<Item> items;
};

struct Channel
{
    juce::String name;
    int colour = Palette::defaultChannelColour;   // index into the channel palette; channels always start blue, never "none"
    std::atomic<bool> stereo { false };   // ST: left and right picked independently (a bus: stereo output)
    bool dualOut = false;         // mono track sent to two outputs (L/R picked independently)
    bool isBus = false;           // a mix bus: no device input; its buffer is the sum of the sends
    bool isMaster = false;        // the master bus: every track hard-routed to it (post-fader)
    bool isAux = false;           // an aux return: receives manual sends, then routes to main, all buses and its patch
    bool isMatrix = false;        // a matrix output: sums the Main LR and every bus, then goes to its patch
    std::atomic<bool> busPre { true };   // sends into this bus tapped before the track's fader
    std::atomic<float> pan { 0.0f };     // a stereo bus: -1 = left, 0 = centre, +1 = right
    std::atomic<int> inL { -1 }, inR { -1 }, outL { -1 }, outR { -1 };   // device channel index, -1 = none
    std::atomic<float> gain { 1.0f };
    std::atomic<bool> mute { false };
    std::atomic<bool> muteGroupActive { false };   // derived state, safe to read in the audio callback
    std::atomic<bool> pafl { false };              // pre-fader listen: this channel is sent to the PAFL output
    std::atomic<bool> active { false };
    std::array<std::atomic<float>, kMaxBuses> sends;   // send level to each bus slot (pre/post is the bus's)
    std::array<std::atomic<bool>, kMaxBuses> sendPre;  // this track's send to that bus tapped before the fader
    std::array<std::atomic<float>, kMaxAux> auxSends;  // manual send level to each aux slot
    std::array<std::atomic<bool>, kMaxAux> auxSendPre; // this send tapped before the fader (false: post)
    std::array<std::atomic<bool>, kMaxAux> auxSendMute;
    std::array<std::atomic<bool>, kMaxAux> auxSendOn;  // a send exists (even at -inf)
    std::array<std::atomic<float>, kMaxMatrices> matrixSends;  // Main/bus sends into each matrix
    std::array<std::atomic<bool>, kMaxMatrices> matrixSendPre;// this send tapped before the source's fader (false: post)

    // the inserts: grows and shrinks only while holding `lock`, so the audio thread never sees it change
    class SlotList
    {
    public:
        SlotList() { resize (1); }   // the "+"; see Engine::tidySlots
        void swapItems (int a, int b) { std::swap (items[(size_t) a], items[(size_t) b]); }
        Slot& operator[] (int i) { return *items[(size_t) i]; }
        const Slot& operator[] (int i) const { return *items[(size_t) i]; }
        int size() const { return (int) items.size(); }
        void resize (int n)
        {
            while ((int) items.size() < n) items.push_back (std::make_unique<Slot>());
            while ((int) items.size() > n) items.pop_back();
        }
        struct Iter
        {
            std::vector<std::unique_ptr<Slot>>::iterator it;
            Slot& operator*() const { return **it; }
            Iter& operator++() { ++it; return *this; }
            bool operator!= (const Iter& o) const { return it != o.it; }
        };
        Iter begin() { return { items.begin() }; }
        Iter end() { return { items.end() }; }
    private:
        std::vector<std::unique_ptr<Slot>> items;
    };
    SlotList slots;

    juce::SpinLock lock;              // audio thread holds it while processing; UI holds it to swap plugins
    juce::AudioBuffer<float> buf, dry;   // dry: L/R before an insert, for its mix
    juce::MidiBuffer midi;
    bool ran = false;
    std::atomic<float> peakL { 0 }, peakR { 0 };         // input level, per side
    std::atomic<float> outPeakL { 0 }, outPeakR { 0 };   // after the inserts, before the fader (mixer meters)
    juce::String chain;           // chain preset last loaded or saved here
};

class Engine : public juce::AudioIODeviceCallback
{
public:
    Engine();
    ~Engine() override;

    juce::AudioDeviceManager deviceManager;
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList knownPlugins;
    juce::File dataDir;
    // startup fell back to the default device because the saved ASIO hardware was not present:
    // keep the saved setup on disk until the user picks a device, so replugging restores it
    bool audioFallback = false;
    juce::String fallbackType, fallbackName;
    // the saved ASIO device is opened on a worker after the window is up; this keeps the UI alive
    // even if a driver hangs, and the switch happens only once the device really opened
    std::shared_ptr<std::atomic<bool>> audioAlive = std::make_shared<std::atomic<bool>> (true);
    void startAsioInBackground (const juce::String& savedState);
    std::unique_ptr<LatencyStore> latencies;   // per plugin, for the picker
    Recorder recorder;   // multitrack recording of the inputs; while it records, nothing else runs

    Channel& channel (int i) { return *channels[(size_t) i]; }
    const Channel& channel (int i) const { return *channels[(size_t) i]; }
    int numChannels() const { return channelCount.load(); }   // tracks plus free channels kept for reuse
    int visibleChannels = 0;      // number of tracks in the rack (rows 0..n-1 of order)
    std::vector<int> order;       // display row -> channel; reordering rows never touches the audio path
    void moveRow (int fromRow, int toRow);
    void tidySlots (int ch);
    bool hasSidechainInput (int ch, int slot);          // the plugin in the slot can take a sidechain
    void setSidechain (int ch, int slot, int source);   // source track (its input), -1 = none
    void setMix (int ch, int slot, float mix);      // keeps one free slot after the last plugin, and at least kMinSlots

    // message thread only
    bool loadPlugin (int ch, int slot, const juce::PluginDescription&, juce::String& error,
                     const juce::MemoryBlock* state = nullptr);
    void removePlugin (int ch, int slot);
    void movePlugin (int fromCh, int fromSlot, int toCh, int toSlot);   // swaps if the target is occupied
    bool copyPlugin (int fromCh, int fromSlot, int toCh, int toSlot);   // a second instance, state and all: an insert
    void clearChannel (int ch);
    void resetChannel (int ch);              // plugins removed, routing/name/colour back to defaults
    void reopenAudio();   // opens the saved device again (Android: after the microphone permission)
    // the same plugin installed here, when a session names it by another computer's (or the PC's) path
    juce::PluginDescription localEquivalent (const juce::PluginDescription&) const;
    void installBundledPlugins();   // Android: the VST3s packed into the APK, as .vst3 bundles (see Engine.cpp)
    int addTrack();                           // returns the new track's channel
    void deleteTrack (int row);
    int addBus();                             // returns the new bus slot; every track starts at -inf on it
    bool removeBus (int bus);                 // removes a bus and its send column from every channel
    int masterChannel() const { return masterCh; }
    bool isMaster (int ch) const { return ch == masterCh; }
    int numBuses() const { return busCount.load (std::memory_order_acquire); }
    int busChannel (int slot) const { return slot >= 0 && slot < kMaxBuses ? busChannels[(size_t) slot].load (std::memory_order_relaxed) : -1; }
    int busSlotForChannel (int ch) const { for (int b = 0; b < kMaxBuses; ++b) if (busChannels[(size_t) b].load (std::memory_order_relaxed) == ch) return b; return -1; }
    bool isBus (int ch) const { return ch >= 0 && ch < numChannels() && channel (ch).isBus; }
    // aux returns (a destination plus a return channel routed to main, every bus and its output patch)
    int addAux();
    bool removeAux (int aux);              // removes an aux return and its send column
    int numAux() const { return auxCount.load (std::memory_order_acquire); }
    int auxChannel (int slot) const { return slot >= 0 && slot < kMaxAux ? auxChannels[(size_t) slot].load (std::memory_order_relaxed) : -1; }
    int auxSlotForChannel (int ch) const { for (int a = 0; a < kMaxAux; ++a) if (auxChannels[(size_t) a].load (std::memory_order_relaxed) == ch) return a; return -1; }
    bool isAux (int ch) const { return ch >= 0 && ch < numChannels() && channel (ch).isAux; }
    // matrix outputs (Main LR and every bus are sent at -inf; the matrix has its own patch)
    int addMatrix();
    bool removeMatrix (int matrix);
    int numMatrices() const { return matrixCount.load (std::memory_order_acquire); }
    int matrixChannel (int slot) const { return slot >= 0 && slot < kMaxMatrices ? matrixChannels[(size_t) slot].load (std::memory_order_relaxed) : -1; }
    int matrixSlotForChannel (int ch) const { for (int m = 0; m < kMaxMatrices; ++m) if (matrixChannels[(size_t) m].load (std::memory_order_relaxed) == ch) return m; return -1; }
    bool isMatrix (int ch) const { return ch >= 0 && ch < numChannels() && channel (ch).isMatrix; }
    float matrixSendLevel (int ch, int matrix) const;
    void setMatrixSend (int ch, int matrix, float level);
    void setMatrixSendPre (int ch, int matrix, bool pre);
    bool matrixSendPre (int ch, int matrix) const;
    bool addAuxSend (int ch, int aux);        // manual, starts at -inf, post-fader, unmuted
    void removeAuxSend (int ch, int aux);
    bool hasAuxSend (int ch, int aux) const { return ch >= 0 && ch < numChannels() && aux >= 0 && aux < numAux() && channel (ch).auxSendOn[(size_t) aux].load (std::memory_order_relaxed); }
    float auxSendLevel (int ch, int aux) const;
    void setAuxSend (int ch, int aux, float level);
    void setAuxSendPre (int ch, int aux, bool pre);
    bool auxSendPre (int ch, int aux) const;
    void setAuxSendMute (int ch, int aux, bool mute);
    bool auxSendMuted (int ch, int aux) const;
    float sendLevel (int ch, int bus) const;
    void setSend (int ch, int bus, float level);
    void setSendPre (int ch, int bus, bool pre);
    bool sendPre (int ch, int bus) const;
    void setBusPre (int bus, bool pre);
    bool busPre (int bus) const;
    void setBusStereo (int bus, bool stereo);
    // VCA-like control groups (no audio, no inserts): their fader moves the member tracks' faders by the same dB
    int addGroup();                       // returns the new group index
    void removeGroup (int g);
    int numGroups() const { return (int) groups.size(); }
    ControlGroup& group (int i) { return groups[(size_t) i]; }
    const ControlGroup& group (int i) const { return groups[(size_t) i]; }
    // pre-fader listen: any number of channels can be soloed to one output (mono or a stereo pair)
    void setPafl (int ch, bool on);
    bool isPafl (int ch) const;
    bool anyPafl() const { return paflCount.load (std::memory_order_relaxed) > 0; }
    void setPaflMultiple (bool on) { paflMulti.store (on, std::memory_order_relaxed); }
    bool paflMultiple() const { return paflMulti.load (std::memory_order_relaxed); }
    void setPaflOut (int outL, int outR) { paflOutL.store (outL, std::memory_order_relaxed); paflOutR.store (outR, std::memory_order_relaxed); }
    int paflOutputL() const { return paflOutL.load (std::memory_order_relaxed); }
    int paflOutputR() const { return paflOutR.load (std::memory_order_relaxed); }
    void clearPafl();
    void setGroupDb (int g, float db, int sofBus = -1, int sofMatrix = -1);
    void resetGroupLever (int g);   // the group fader is momentary: back to 0 after the drag
    void toggleGroupMember (int g, int ch, int sofBus = -1);
    bool groupHas (int g, int ch) const;
    void removeTrackFromGroups (int ch);
    int addMuteGroup();
    int numMuteGroups() const { return (int) muteGroups.size(); }
    MuteGroup& muteGroup (int i) { return muteGroups[(size_t) i]; }
    const MuteGroup& muteGroup (int i) const { return muteGroups[(size_t) i]; }
    void toggleMuteGroupMember (int group, int ch);
    bool muteGroupHas (int group, int ch) const;
    void setMuteGroupActive (int group, bool active);
    void removeMuteGroup (int group);
    bool mutedByGroup (int ch) const { return ch >= 0 && ch < numChannels() && channel (ch).muteGroupActive.load (std::memory_order_relaxed); }
    void writeMuteGroups (juce::XmlElement&) const;
    void applyMuteGroups (const juce::XmlElement&);
    // custom mixer views: a named set of tracks/groups/buses
    int addView (const juce::String& name = {});
    void removeView (int v);
    int numViews() const { return (int) views.size(); }
    CustomView& view (int i) { return views[(size_t) i]; }
    const CustomView& view (int i) const { return views[(size_t) i]; }
    bool viewHas (int v, int kind, int index) const;
    void toggleViewItem (int v, int kind, int index);
    void ensureDefaultViews();
    void writeViews (juce::XmlElement&) const;
    void applyViews (const juce::XmlElement&);
    void writeGroups (juce::XmlElement&) const;
    void applyGroups (const juce::XmlElement&);
    void setIO (int ch, int inL, int inR, int outL, int outR);
    void updateActive (int ch);
    int latencySamples (int ch);
    double sampleRate() const { return rate; }
    int blockSize() const { return block; }

    std::function<void (int ch, int slot)> beforePluginRemoved;   // UI closes editor windows here

    // LiveRig presets: plugin state stored by the host, independent of the plugin's own preset system
    juce::File presetFolder (const juce::PluginDescription&) const;
    bool savePreset (int ch, int slot, const juce::String& name);
    bool loadPreset (int ch, int slot, const juce::File&);
    juce::File chainFolder() const { return dataDir.getChildFile ("Chains"); }
    bool saveChain (int ch, const juce::String& name);
    void loadChain (int ch, const juce::File&, juce::StringArray& errors);

    std::unique_ptr<juce::XmlElement> saveRig();
    void loadRig (const juce::XmlElement&, juce::StringArray& errors);
    void writeBuses (juce::XmlElement&);                 // remote: bus settings + slots
    void writeBusSettings (juce::XmlElement&);           // remote: bus settings only (no plugin state)
    void applyBusSettings (const juce::XmlElement&);
    void applyBuses (const juce::XmlElement&, juce::StringArray&);
    void writeSends (juce::XmlElement&);                 // remote: every track's send levels
    void applySends (const juce::XmlElement&);

    // remote control (RemoteLink.cpp): one channel at a time, the controller's copy written, the controlled one changed
    // to match. Settings: name, colour, routing, gain, mute; slots: the inserts with their states
    void writeChannelSettings (int ch, juce::XmlElement&);
    void writeChannelSlots (int ch, juce::XmlElement& e) { writeSlots (ch, e); }
    void applyChannelSettings (int ch, const juce::XmlElement&);
    // the same plugins in the same slots: bypass, mix, sidechain and preset name in place; otherwise the channel's
    // inserts are loaded again from the states given
    void applyChannelSlots (int ch, const juce::XmlElement&, juce::StringArray& errors);
    void ensureChannels (int n) { while (numChannels() < n && newChannel() >= 0) {} }
    // a plugin that runs only on the controlled device, put in a slot of the controller's copy (OFFLINE here, REMOTO)
    void addOfflineSlot (int ch, int slot, const juce::PluginDescription&);
    void saveSettings();

    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;

private:
    struct Worker;
    void writeSlots (int ch, juce::XmlElement&);
    void readSlots (int ch, const juce::XmlElement&, juce::StringArray& errors);
    void prepare (Slot&);
    void processChannel (Channel&, int numSamples);
    void processInserts (Channel&, int numSamples);
    void processBus (Channel&, int numSamples);
    int newChannel();   // appends a channel to the table, returns its index
    void work();
    void startWorkers();
    void stopWorkers();

    std::vector<std::unique_ptr<Channel>> channels;   // reserved to kChannelCapacity: never reallocates
    std::atomic<int> channelCount { 0 };
    std::array<std::atomic<int>, kMaxBuses> busChannels {};   // bus slot -> channel index
    std::atomic<int> busCount { 0 };
    std::array<std::atomic<int>, kMaxAux> auxChannels {};     // aux slot -> channel index
    std::atomic<int> auxCount { 0 };
    std::array<std::atomic<int>, kMaxMatrices> matrixChannels {};   // matrix slot -> channel index
    std::atomic<int> matrixCount { 0 };
    int masterCh = -1;   // the master bus channel
    std::atomic<int> paflOutL { -1 }, paflOutR { -1 };   // device outputs for PAFL (-1: off)
    std::atomic<int> paflCount { 0 };                    // number of soloed channels (0: PAFL carries Main LR)
    std::atomic<bool> paflMulti { true };                // false: only one channel can be PAFL'ed at a time
    std::vector<ControlGroup> groups;   // control groups (message thread; they only move faders)
    std::vector<MuteGroup> muteGroups;
    std::vector<CustomView> views;      // custom mixer views
    double rate = 48000.0;
    int block = 512;

    // per-callback state shared with the workers
    const float* const* curIn = nullptr;
    int curNumIn = 0, curSamples = 0;
    std::vector<int> jobs;
    std::atomic<int> numJobs { 0 }, nextJob { 0 }, doneJobs { 0 };
    std::vector<std::unique_ptr<Worker>> workers;

    JUCE_DECLARE_NON_COPYABLE (Engine)
};
