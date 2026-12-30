#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <map>
#include <set>

class MainComponent;

namespace juce { class PluginDescription; class Image; }

// Remote control, LiveRig to LiveRig on the same Wi-Fi. One device runs the show (the controlled one: audio, plugins,
// recording); another runs the app as usual, with every screen, menu and plugin panel, but its rig is a copy: what is
// changed there is sent to the controlled device, and the controlled device's levels, meters, load and recording come
// back. No screen is ever sent. The controlled device stops drawing (a still screen) so its processor is for the audio.
//
// The copy is kept by comparing, 30 times a second: the track order, each channel's settings (name, routing, gain,
// mute...), its inserts (which plugin in which slot, bypass, mix, sidechain) and every plugin parameter -- whatever
// changed is sent. Audio settings, recording and the stress test are commands to the controlled device.
// TCP 8092 (the link), UDP 8093 (finding devices). Any LiveRig on the network can connect while this one allows it.
class RemoteLink : private juce::Timer, private juce::ChangeListener
{
public:
    explicit RemoteLink (MainComponent&);
    ~RemoteLink() override;

    static constexpr int tcpPort = 8092, udpPort = 8093;
    static constexpr int testPort = 18092;   // the tests' own port: they never reach a real LiveRig on this machine

    // ---- this device can be controlled
    bool startHosting (const juce::String& bindAddress = {}, int port = tcpPort);
    void stopHosting();
    bool isHosting() const { return acceptor != nullptr; }
    bool isControlled() const { return controlled; }
    void dropController();   // the controller is let go (this device used again here)
    bool halted = false;   // controlled and not drawing (a phone or tablet); a controlled PC stays in use
    void releaseGui (int ch, int slot, const juce::String& why);   // the PC's user opened or removed the streamed plugin
    juce::String controllerName;

    // ---- controlling another device
    struct Found { juce::String name, address; int port = tcpPort; };
    static void discover (std::function<void (std::vector<Found>)> done);   // ~1.5 s; done on the message thread
    void connect (const juce::String& address, int port, std::function<void (juce::String error)> done);
    void disconnect();
    bool isControlling() const { return controlling; }
    juce::String remoteName;
    juce::var devInfo;                 // the controlled device's audio setup (types, devices, rates, channels...)
    float remoteCpu = 0.0f;
    juce::ChangeBroadcaster devInfoChanged;

    // the controller's commands (what isn't the rig)
    void sendAudio (const juce::String& op, const juce::String& value);
    void sendStress (const juce::File& chain);
    void sendStressStop();
    void sendStressResult (const juce::String&);   // controlled device: the report back

    // a plugin the controller can't run (a PC VST seen from a tablet): its own window, opened on the controlled PC and
    // streamed -- only that window, only while it's open, only the parts that changed (JPEG) -- with the controller's
    // touches given back to it as mouse input
    void openGui (int ch, int slot);
    void closeGui();
    void guiInput (int kind, int x, int y, int value);   // kind: 1 press, 2 drag, 3 release, 4 wheel, 5 double, 6 right, 7 move
    void guiMods (int mods);   // shift bit 0, alt bit 1: held on the controlled PC for the next input
    void guiMode (bool realMouse);
    void guiText (const juce::String&);
    void requestStill (const juce::PluginDescription&);   // controlling: the PC's still for an insert, if it has one
    std::function<void (const juce::MemoryBlock&)> onGuiFrame;   // the view: a frame (it acks it by drawing)
    std::function<void (const juce::String&)> onGuiState;        // the view: a message instead (no window, closed...)
    void guiAck();
    int guiFrames = 0;
    juce::int64 guiBytes = 0;

    static juce::String thisDeviceName();
    static juce::StringArray localAddresses();

    // tests: what happened, as it happens
    std::function<void (const juce::String&)> onEvent;
    int metersReceived = 0;

private:
public:
    struct Conn;
private:
    struct Acceptor;
    struct GuiStream;
    struct Responder;
    class RemoteType;
    class RemoteDevice;

    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void event (const juce::String& s) { if (onEvent) onEvent (s); }

    // controlled side
    void accepted (std::unique_ptr<juce::StreamingSocket>);
    void hostFrame (juce::uint8 type, const juce::MemoryBlock&);
    void hostClosed();
    void sendDevInfo();
    void sendMeters();
    juce::var buildDevInfo();
    void applyAudio (const juce::String& op, const juce::String& value);

    // controlling side
    void controllerFrame (juce::uint8 type, const juce::MemoryBlock&);
    void controllerClosed();
    void beginControlling (const juce::XmlElement& rig);
    void endControlling (const juce::String& why);
    void openRemoteDevice();
    void baseline();
    void syncTick();
    void applyMeters (const juce::MemoryBlock&);
    bool applyRigFrame (juce::uint8 type, const juce::MemoryBlock&);
    void rebase (int ch, bool slots);
    juce::String currentOrderSig();
    std::unique_ptr<juce::XmlElement> remotePlugins, ownPlugins;
    int meterTick = 0;
    void applyScope (const juce::MemoryBlock&);

    MainComponent& owner;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::unique_ptr<Acceptor> acceptor;
    std::unique_ptr<Responder> responder;
    std::unique_ptr<Conn> conn;
    bool controlled = false, controlling = false, welcomed = false, connecting = false;
    double lastPing = 0.0, freeAt = 0.0;
    juce::int64 freeBytes = 0;
    std::function<void (juce::String)> pendingDone;
    juce::String byeReason;

    // controller: the last state sent, to send only what changed
    juce::String orderSig;
    juce::String sendsSig;   // comparison strings for the send matrix
    juce::String busSetSig, busSlotSig;
    juce::String groupsSig;   // group names, dB and members
    juce::uint64 busFullHash = 0;
    std::vector<juce::String> setSig, slotSig;
    std::map<juce::int64, std::vector<float>> params;
    std::map<juce::int64, juce::uint64> stateHash;
    std::map<juce::int64, bool> movedSinceState;
    juce::String flagsSig;
    int ticks = 0;
    std::unique_ptr<juce::XmlElement> ownRig;   // the controller's own rig, back when it disconnects
    bool ownSkip = false;
    RemoteType* remoteType = nullptr;
    std::set<juce::String> stillAsked;   // the stills already asked of the controlled device

    // controlled: the open editor's spectrum (watch), the recording folder
    int watchCh = -1, watchSlot = -1;
    juce::uint32 scopeSent = 0;
    void* multicastLock = nullptr;
    std::unique_ptr<GuiStream> gui;   // controlled side: the plugin window being streamed
    void startGui (int ch, int slot);
    void sendStill (const juce::PluginDescription&, const juce::Image&);
    void saveStill (int ch, int slot, const juce::Image&);
};
