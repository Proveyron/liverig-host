#pragma once
#include <juce_audio_devices/juce_audio_devices.h>

// "USB (direto)": class-compliant USB Audio 2.0 interfaces driven by the app itself on Android, through the USB
// host API and the kernel's usbdevfs, instead of Android's audio system. Android limits a USB interface to a few
// channels (8, or 24 on recent phones); this talks to the device directly, so a mixer's USB card gets all of its
// channels: Soundcraft Ui24R, Behringer X-USB / X-LIVE (X32) and WING (48x48), Midas DN32-USB / Klark Teknik
// DN32-LIVE (M32), Allen & Heath SQ (96 kHz), PreSonus StudioLive, and any other USB Audio 2.0 device.
//
// - The first time, Android asks for permission to use the device; open the device again after allowing it.
// - It reads the device's descriptors (UsbDescriptors.h), takes the streaming settings with the most channels, finds
//   the clock the streams run on (through a clock selector, as the consoles have for internal / word clock), sets
//   its sample rate, or takes the console's own rate when the clock is read-only (an SQ runs at 96 kHz, an X32 at
//   44.1 or 48), and streams with isochronous transfers (24-bit in 3 or 4 bytes, 16-bit or 32-bit float). The audio callback runs on the capture stream, and
//   playback follows the device's clock (its feedback endpoint, or the capture rate).
// - Only on Android; on Windows the interface's own ASIO driver does this.
class UsbAudioDeviceType : public juce::AudioIODeviceType
{
public:
    UsbAudioDeviceType();
    ~UsbAudioDeviceType() override;

    void scanForDevices() override;
    juce::StringArray getDeviceNames (bool wantInputNames = false) const override;
    int getDefaultDeviceIndex (bool forInput) const override;
    int getIndexOfDevice (juce::AudioIODevice*, bool asInput) const override;
    bool hasSeparateInputsAndOutputs() const override { return false; }
    juce::AudioIODevice* createDevice (const juce::String& outputDeviceName, const juce::String& inputDeviceName) override;

    static constexpr const char* typeName = "USB (direto)";

private:
    juce::StringArray names, paths;   // product names shown, and Android's device paths (/dev/bus/usb/...)
};
