#pragma once
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <atomic>
#include <array>
#include <vector>

// Remote control of a Soundcraft Ui24R over its built-in WebSocket interface.
// The console speaks a text protocol: SETD^hw.<input-1>.gain^<0..1>, with 0..1 mapped to -6..+57 dB.
// Network work happens on this thread; the UI only reads atomics and sends short commands.
class Ui24RClient : private juce::Thread
{
public:
    static constexpr int maxInputs = 32;   // Ui24R exposes 32 USB channels; physical inputs are 11..32
    static constexpr float minGainDb = -6.0f, maxGainDb = 57.0f;

    explicit Ui24RClient (juce::File settingsFile);
    ~Ui24RClient() override;

    void connectTo (const juce::String& ip);
    void disconnect();
    bool isConnected() const { return connected.load(); }
    juce::String currentIp() const;
    juce::String status() const;
    void setGainDb (int hwInput, float db);   // hwInput 1..maxInputs
    bool sendRaw (const juce::String& text);  // diagnostics/automation: one console text message
    float gainDb (int hwInput) const;         // NaN until the console has sent its state
    bool hasGain (int hwInput) const;
    juce::String savedIp() const { return saved; }

    // A background-safe /24 scan of every local IPv4 subnet. Returns the console addresses it found.
    static juce::StringArray scanLocalNetwork (int timeoutMsPerHost = 35);

    static float valueForDb (float db) { return juce::jlimit (0.0f, 1.0f, (db - minGainDb) / (maxGainDb - minGainDb)); }
    static float dbForValue (float v) { return minGainDb + juce::jlimit (0.0f, 1.0f, v) * (maxGainDb - minGainDb); }

private:
    void run() override;
    bool handshake (juce::StreamingSocket&);
    bool writeAll (juce::StreamingSocket&, const void* data, int n);
    bool sendText (const juce::String& text);
    void sendNow (const juce::String& text);
    void flushQueue ();
    void sendFrame (juce::uint8 opcode, const void* data, int n);
    void consume (const juce::uint8* data, int n);
    void processLine (juce::String line);
    void setStatus (const juce::String&);
    void saveIp (const juce::String&);

    juce::File settings;
    juce::StreamingSocket socket;
    std::atomic<bool> connected { false }, wanted { false };
    std::array<std::atomic<float>, maxInputs> gains;
    juce::CriticalSection statusLock;
    juce::String statusText { "UI24R desconectado" };
    juce::String ipNow, saved;
    std::vector<juce::uint8> rx;
    std::vector<juce::uint8> message;
    juce::String linePending;
    juce::CriticalSection sendLock;
    juce::CriticalSection queueLock;
    std::vector<juce::String> queued;
    double lastAlive = 0;
};
