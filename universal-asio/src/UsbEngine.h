#pragma once

#include <asio/asio.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "UsbDevice.h"

struct AsioChannelBuffer
{
    bool input = false;
    long channel = 0;
    float* buffers[2] = {nullptr, nullptr};
};

struct AsioBufferSet
{
    std::vector<AsioChannelBuffer> channels;
    long bufferSize = 0;
    ASIOCallbacks* callbacks = nullptr;
};

class FloatRing
{
public:
    void Configure(int channels, int capacityFrames);
    void Clear();
    int AvailableFrames() const;
    void Write(const float* interleaved, int frames);
    void WriteSilence(int frames);
    bool Read(float* interleaved, int frames);

private:
    mutable std::mutex mutex_;
    int channels_ = 0;
    int capacity_ = 0;
    std::vector<float> data_;
    int read_ = 0;
    int write_ = 0;
    int count_ = 0;
};

class UsbAudioEngine
{
public:
    UsbAudioEngine() = default;
    ~UsbAudioEngine();

    bool Open(const std::wstring& path, int sampleRate, int bufferSize, std::wstring& error);
    void Close();
    bool IsOpen() const { return open_; }

    bool Start(AsioBufferSet* buffers, std::wstring& error);
    void Stop();
    bool IsRunning() const { return running_; }

    bool SetSampleRate(double rate, std::wstring& error);
    double CurrentSampleRate() const { return sampleRate_; }
    const std::vector<double>& SupportedRates() const { return supportedRates_; }
    int ChannelsIn() const { return layout_.in.channels; }
    int ChannelsOut() const { return layout_.out.channels; }
    uint64_t SamplePosition() const { return samplePosition_; }
    const uac::Layout& Layout() const { return layout_; }
    const std::wstring& DeviceName() const { return deviceName_; }
    const std::wstring& LastError() const { return lastError_; }

private:
    void CaptureLoop();
    void PlaybackLoop();
    void FeedbackLoop();
    void PumpLoop();
    bool PrepareStreams(std::wstring& error);
    void TeardownStreams();
    int InputFrameBytes() const { return layout_.in.channels * layout_.in.subslot; }
    int OutputFrameBytes() const { return layout_.out.channels * layout_.out.subslot; }

    UsbDevice device_;
    uac::Layout layout_;
    std::wstring deviceName_;
    std::wstring lastError_;
    bool open_ = false;
    std::atomic<bool> running_{false};

    double sampleRate_ = 48000.0;
    double requestedRate_ = 48000.0;
    int bufferSize_ = 256;
    bool highSpeed_ = true;
    std::vector<double> supportedRates_;

    AsioBufferSet* buffers_ = nullptr;
    FloatRing inputRing_;
    FloatRing outputRing_;
    std::atomic<uint64_t> samplePosition_{0};
    std::atomic<double> feedbackFrames_{0.0};

    std::thread captureThread_;
    std::thread playbackThread_;
    std::thread feedbackThread_;
    std::thread pumpThread_;

    WINUSB_INTERFACE_HANDLE captureInterface_ = nullptr;
    WINUSB_INTERFACE_HANDLE playbackInterface_ = nullptr;
    int captureEp_ = -1;
    int playbackEp_ = -1;
    int feedbackEp_ = -1;
    int capturePacketBytes_ = 0;
    int playbackPacketBytes_ = 0;
    std::mutex callbackMutex_;
};
