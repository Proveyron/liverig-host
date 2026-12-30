#pragma once
#include <juce_audio_devices/juce_audio_devices.h>

// AES67 network audio as an audio device type ("AES67 (rede)"), in plain userspace code so it
// runs on Android (over a USB Ethernet adapter) as well as on Windows.
//
// - Inputs: every stream announced on the network (SAP/SDP), in the order found. Dante devices
//   show up when their AES67 mode is on. Playout follows each sender's clock through an adaptive
//   jitter buffer, so no PTP is needed to receive.
// - Outputs: 8-channel L24/48 kHz multicast streams with 1 ms packets, announced by SAP.
// - Clock: Android apps can't bind PTP's ports (319/320) without root, so there is no PTP slave.
//   The device runs on a local timer, and the outgoing RTP timestamps follow the first received
//   stream's media clock when there is one (Dante's AES67 streams are PTP-based, so that tracks
//   the network's PTP time); otherwise they count from a random start.
class Aes67DeviceType : public juce::AudioIODeviceType
{
public:
    Aes67DeviceType();
    ~Aes67DeviceType() override;

    void scanForDevices() override;
    juce::StringArray getDeviceNames (bool wantInputNames = false) const override;
    int getDefaultDeviceIndex (bool forInput) const override;
    int getIndexOfDevice (juce::AudioIODevice*, bool asInput) const override;
    bool hasSeparateInputsAndOutputs() const override { return false; }
    juce::AudioIODevice* createDevice (const juce::String& outputDeviceName, const juce::String& inputDeviceName) override;

    static constexpr int sampleRate = 48000, outputChannels = 32, channelsPerStream = 8, maxInputChannels = 64;

private:
    juce::StringArray names, addresses;   // one device per local IPv4 interface
};
