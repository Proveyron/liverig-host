#include "UsbEngine.h"
#include "Config.h"

#include <winusbio.h>
#include <usbspec.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <malloc.h>

namespace
{
float ReadSample(const uint8_t* p, int subslot, bool isFloat)
{
    if (isFloat && subslot == 4)
    {
        float value = 0;
        std::memcpy(&value, p, 4);
        return value;
    }
    switch (subslot)
    {
        case 4:
        {
            int32_t value = 0;
            std::memcpy(&value, p, 4);
            return (float)value / 2147483648.0f;
        }
        case 3:
        {
            const int32_t value = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
            return (float)value / 8388608.0f;
        }
        case 2:
        {
            int16_t value = 0;
            std::memcpy(&value, p, 2);
            return (float)value / 32768.0f;
        }
        default:
            return 0.0f;
    }
}

void WriteSample(uint8_t* p, int subslot, bool isFloat, float value)
{
    value = std::clamp(value, -1.0f, 1.0f);
    if (isFloat && subslot == 4)
    {
        std::memcpy(p, &value, 4);
        return;
    }
    switch (subslot)
    {
        case 4:
        {
            const int32_t v = (int32_t)(value * 2147483520.0f);
            std::memcpy(p, &v, 4);
            break;
        }
        case 3:
        {
            const int32_t v = (int32_t)(value * 8388607.0f);
            p[0] = (uint8_t)v;
            p[1] = (uint8_t)(v >> 8);
            p[2] = (uint8_t)(v >> 16);
            break;
        }
        case 2:
        {
            const int16_t v = (int16_t)(value * 32767.0f);
            std::memcpy(p, &v, 2);
            break;
        }
        default:
            break;
    }
}
}

void FloatRing::Configure(int channels, int capacityFrames)
{
    std::lock_guard lock(mutex_);
    channels_ = std::max(0, channels);
    capacity_ = std::max(1, capacityFrames);
    data_.assign((size_t)channels_ * (size_t)capacity_, 0.0f);
    read_ = write_ = count_ = 0;
}

void FloatRing::Clear()
{
    std::lock_guard lock(mutex_);
    std::fill(data_.begin(), data_.end(), 0.0f);
    read_ = write_ = count_ = 0;
}

int FloatRing::AvailableFrames() const
{
    std::lock_guard lock(mutex_);
    return count_;
}

void FloatRing::Write(const float* interleaved, int frames)
{
    if (!interleaved || frames <= 0 || channels_ <= 0 || capacity_ <= 0) return;
    std::lock_guard lock(mutex_);
    for (int f = 0; f < frames; ++f)
    {
        const size_t dst = (size_t)write_ * (size_t)channels_;
        std::memcpy(data_.data() + dst, interleaved + (size_t)f * (size_t)channels_,
                    sizeof(float) * (size_t)channels_);
        write_ = (write_ + 1) % capacity_;
        if (count_ == capacity_) read_ = (read_ + 1) % capacity_;
        else ++count_;
    }
}

void FloatRing::WriteSilence(int frames)
{
    if (frames <= 0 || channels_ <= 0 || capacity_ <= 0) return;
    std::lock_guard lock(mutex_);
    for (int f = 0; f < frames; ++f)
    {
        const size_t dst = (size_t)write_ * (size_t)channels_;
        std::fill(data_.begin() + (ptrdiff_t)dst, data_.begin() + (ptrdiff_t)(dst + channels_), 0.0f);
        write_ = (write_ + 1) % capacity_;
        if (count_ == capacity_) read_ = (read_ + 1) % capacity_;
        else ++count_;
    }
}

bool FloatRing::Read(float* interleaved, int frames)
{
    if (!interleaved || frames <= 0 || channels_ <= 0) return false;
    std::lock_guard lock(mutex_);
    if (count_ < frames) return false;
    for (int f = 0; f < frames; ++f)
    {
        const size_t src = (size_t)read_ * (size_t)channels_;
        std::memcpy(interleaved + (size_t)f * (size_t)channels_, data_.data() + src,
                    sizeof(float) * (size_t)channels_);
        read_ = (read_ + 1) % capacity_;
    }
    count_ -= frames;
    return true;
}

UsbAudioEngine::~UsbAudioEngine() { Close(); }

bool UsbAudioEngine::Open(const std::wstring& path, int sampleRate, int bufferSize, std::wstring& error)
{
    Close();
    lastError_.clear();
    requestedRate_ = sampleRate > 0 ? sampleRate : 48000;
    bufferSize_ = std::clamp(bufferSize, 64, 2048);

    if (!device_.Open(path, error)) return false;

    std::vector<uint8_t> configuration;
    uint16_t vid = 0, pid = 0;
    if (!device_.ReadConfiguration(configuration, vid, pid, error)) return false;
    layout_ = uac::parse(configuration);
    if (layout_.error != uac::Error::none ||
        (layout_.in.channels == 0 && layout_.out.channels == 0))
    {
        error = L"The selected device is not a usable USB Audio Class 2 interface.";
        return false;
    }

    device_.GetSpeed(highSpeed_);
    supportedRates_.clear();
    device_.ProbeRates(layout_, supportedRates_);
    if (supportedRates_.empty())
        supportedRates_ = {44100.0, 48000.0, 88200.0, 96000.0, 192000.0};

    if (std::find(supportedRates_.begin(), supportedRates_.end(), (double)requestedRate_) == supportedRates_.end())
    {
        requestedRate_ = std::find(supportedRates_.begin(), supportedRates_.end(), 48000.0) != supportedRates_.end()
                             ? 48000.0
                             : supportedRates_.front();
    }

    const bool streamsFirst = vid == 0x1397 || vid == 0x26A0;
    auto setStreams = [&](std::wstring& streamError) -> bool
    {
        if (layout_.in.iface >= 0 && !device_.SetAlt(layout_.in.iface, layout_.in.alt, streamError)) return false;
        if (layout_.out.iface >= 0 && !device_.SetAlt(layout_.out.iface, layout_.out.alt, streamError)) return false;
        return true;
    };

    double actual = requestedRate_;
    if (streamsFirst)
    {
        if (!setStreams(error)) return false;
        if (!device_.SetSampleRate(layout_, requestedRate_, actual, error)) return false;
    }
    else
    {
        if (!device_.SetSampleRate(layout_, requestedRate_, actual, error)) return false;
        if (!setStreams(error)) return false;
    }
    sampleRate_ = actual > 0 ? actual : requestedRate_;
    if (std::find(supportedRates_.begin(), supportedRates_.end(), sampleRate_) == supportedRates_.end())
        supportedRates_.push_back(sampleRate_);

    if (!PrepareStreams(error)) return false;

    const int ringFrames = std::max((int)(sampleRate_ * 2.0), bufferSize_ * 8);
    inputRing_.Configure(layout_.in.channels, ringFrames);
    outputRing_.Configure(layout_.out.channels, ringFrames);
    open_ = true;
    return true;
}

bool UsbAudioEngine::PrepareStreams(std::wstring& error)
{
    captureInterface_ = layout_.in.iface >= 0 ? device_.InterfaceHandle(layout_.in.iface) : nullptr;
    playbackInterface_ = layout_.out.iface >= 0 ? device_.InterfaceHandle(layout_.out.iface) : nullptr;
    captureEp_ = layout_.in.ep;
    playbackEp_ = layout_.out.ep;
    feedbackEp_ = layout_.out.fbEp;

    if (layout_.in.iface >= 0 && (!captureInterface_ || captureEp_ < 0))
    {
        error = L"The capture interface is not exposed by WinUSB.";
        return false;
    }
    if (layout_.out.iface >= 0 && (!playbackInterface_ || playbackEp_ < 0))
    {
        error = L"The playback interface is not exposed by WinUSB.";
        return false;
    }

    const int speedFactor = highSpeed_ ? 8 : 1;
    capturePacketBytes_ = layout_.in.iface >= 0
                              ? std::clamp(layout_.in.maxPacket * speedFactor, 64, 262144)
                              : 0;
    playbackPacketBytes_ = layout_.out.iface >= 0
                               ? std::clamp(layout_.out.maxPacket * speedFactor, 64, 262144)
                               : 0;
    return true;
}

void UsbAudioEngine::Close()
{
    Stop();
    device_.Close();
    open_ = false;
    buffers_ = nullptr;
    layout_ = uac::Layout{};
    supportedRates_.clear();
}

bool UsbAudioEngine::SetSampleRate(double rate, std::wstring& error)
{
    if (!open_)
    {
        error = L"Open a console before setting its sample rate.";
        return false;
    }
    if (running_)
    {
        error = L"Stop the ASIO stream before changing the sample rate.";
        return false;
    }
    double actual = rate;
    if (!device_.SetSampleRate(layout_, rate, actual, error)) return false;
    sampleRate_ = actual;
    if (std::find(supportedRates_.begin(), supportedRates_.end(), sampleRate_) == supportedRates_.end())
        supportedRates_.push_back(sampleRate_);
    return true;
}

bool UsbAudioEngine::Start(AsioBufferSet* buffers, std::wstring& error)
{
    if (!open_)
    {
        error = L"No console is open.";
        return false;
    }
    if (!buffers || buffers->bufferSize <= 0 || !buffers->callbacks)
    {
        error = L"ASIO buffers are not ready.";
        return false;
    }
    if (running_) return true;
    if (captureThread_.joinable() || playbackThread_.joinable() ||
        feedbackThread_.joinable() || pumpThread_.joinable())
        Stop();

    buffers_ = buffers;
    bufferSize_ = (int)buffers->bufferSize;
    samplePosition_ = 0;
    feedbackFrames_ = 0.0;
    inputRing_.Clear();
    outputRing_.Clear();
    if (layout_.out.channels > 0)
        outputRing_.WriteSilence(bufferSize_ * 2);

    running_ = true;
    if (feedbackEp_ >= 0) feedbackThread_ = std::thread(&UsbAudioEngine::FeedbackLoop, this);
    if (layout_.out.channels > 0) playbackThread_ = std::thread(&UsbAudioEngine::PlaybackLoop, this);
    if (layout_.in.channels > 0) captureThread_ = std::thread(&UsbAudioEngine::CaptureLoop, this);
    pumpThread_ = std::thread(&UsbAudioEngine::PumpLoop, this);
    return true;
}

void UsbAudioEngine::Stop()
{
    const bool wasRunning = running_.exchange(false);
    const bool joinable = captureThread_.joinable() || playbackThread_.joinable() ||
                          feedbackThread_.joinable() || pumpThread_.joinable();
    if (!wasRunning && !joinable) return;

    if (captureInterface_ && captureEp_ >= 0) WinUsb_AbortPipe(captureInterface_, (UCHAR)captureEp_);
    if (playbackInterface_ && playbackEp_ >= 0) WinUsb_AbortPipe(playbackInterface_, (UCHAR)playbackEp_);
    if (playbackInterface_ && feedbackEp_ >= 0) WinUsb_AbortPipe(playbackInterface_, (UCHAR)feedbackEp_);

    auto join = [](std::thread& thread)
    {
        if (thread.joinable()) thread.join();
    };
    join(feedbackThread_);
    join(playbackThread_);
    join(captureThread_);
    join(pumpThread_);
    buffers_ = nullptr;
}

void UsbAudioEngine::CaptureLoop()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    const int packets = 8;
    const size_t length = (size_t)capturePacketBytes_ * packets;
    auto* buffer = (uint8_t*)_aligned_malloc(length, 4096);
    if (!buffer)
    {
        lastError_ = L"Out of memory for the USB capture buffer.";
        running_ = false;
        return;
    }

    WINUSB_ISOCH_BUFFER_HANDLE iso = nullptr;
    if (!WinUsb_RegisterIsochBuffer(captureInterface_, (UCHAR)captureEp_, buffer, (ULONG)length, &iso))
    {
        lastError_ = Format(L"WinUsb_RegisterIsochBuffer(capture) failed (error %lu).", GetLastError());
        _aligned_free(buffer);
        running_ = false;
        return;
    }

    std::vector<USBD_ISO_PACKET_DESCRIPTOR> descriptors(packets);
    std::vector<float> samples;
    bool continueStream = false;
    const int channels = layout_.in.channels;
    const int subslot = layout_.in.subslot;
    const int frameBytes = InputFrameBytes();

    while (running_)
    {
        if (!WinUsb_ReadIsochPipeAsap(iso, 0, (ULONG)length, continueStream,
                                      packets, descriptors.data(), nullptr))
        {
            if (running_)
                lastError_ = Format(L"WinUsb_ReadIsochPipeAsap failed (error %lu).", GetLastError());
            break;
        }
        continueStream = true;

        for (int p = 0; p < packets && running_; ++p)
        {
            const int actual = (int)descriptors[p].Length;
            if (actual < frameBytes || frameBytes <= 0) continue;
            const int frames = actual / frameBytes;
            samples.resize((size_t)frames * (size_t)channels);
            const uint8_t* src = buffer + descriptors[p].Offset;
            for (int f = 0; f < frames; ++f)
                for (int c = 0; c < channels; ++c)
                    samples[(size_t)f * channels + c] =
                        ReadSample(src + (size_t)(f * channels + c) * subslot, subslot, layout_.in.isFloat);
            inputRing_.Write(samples.data(), frames);
        }
    }

    WinUsb_AbortPipe(captureInterface_, (UCHAR)captureEp_);
    WinUsb_UnregisterIsochBuffer(iso);
    _aligned_free(buffer);
    if (running_ && lastError_.empty()) lastError_ = L"The USB capture stream stopped.";
    running_ = false;
}

void UsbAudioEngine::PlaybackLoop()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    const size_t length = (size_t)playbackPacketBytes_;
    auto* buffer = (uint8_t*)_aligned_malloc(length, 4096);
    if (!buffer)
    {
        lastError_ = L"Out of memory for the USB playback buffer.";
        running_ = false;
        return;
    }

    WINUSB_ISOCH_BUFFER_HANDLE iso = nullptr;
    if (!WinUsb_RegisterIsochBuffer(playbackInterface_, (UCHAR)playbackEp_, buffer, (ULONG)length, &iso))
    {
        lastError_ = Format(L"WinUsb_RegisterIsochBuffer(playback) failed (error %lu).", GetLastError());
        _aligned_free(buffer);
        running_ = false;
        return;
    }

    const int channels = layout_.out.channels;
    const int subslot = layout_.out.subslot;
    const int frameBytes = OutputFrameBytes();
    const int maxFrames = frameBytes > 0 ? (int)(length / (size_t)frameBytes) : 0;
    std::vector<float> samples;
    double accumulator = 0.0;
    bool continueStream = false;

    while (running_)
    {
        double perPacket = feedbackFrames_.load();
        if (perPacket <= 0.0) perPacket = sampleRate_ / 1000.0;
        accumulator += perPacket;
        int frames = (int)accumulator;
        accumulator -= frames;
        frames = std::clamp(frames, 1, std::max(1, maxFrames));

        samples.assign((size_t)frames * (size_t)channels, 0.0f);
        if (!outputRing_.Read(samples.data(), frames))
            std::fill(samples.begin(), samples.end(), 0.0f);

        const int bytes = frames * frameBytes;
        std::memset(buffer, 0, length);
        for (int f = 0; f < frames; ++f)
            for (int c = 0; c < channels; ++c)
                WriteSample(buffer + (size_t)(f * channels + c) * subslot, subslot, layout_.out.isFloat,
                            samples[(size_t)f * channels + c]);

        if (!WinUsb_WriteIsochPipeAsap(iso, 0, (ULONG)bytes, continueStream, nullptr))
        {
            if (running_)
                lastError_ = Format(L"WinUsb_WriteIsochPipeAsap failed (error %lu).", GetLastError());
            break;
        }
        continueStream = true;
    }

    WinUsb_AbortPipe(playbackInterface_, (UCHAR)playbackEp_);
    WinUsb_UnregisterIsochBuffer(iso);
    _aligned_free(buffer);
    if (running_ && lastError_.empty()) lastError_ = L"The USB playback stream stopped.";
    running_ = false;
}

void UsbAudioEngine::FeedbackLoop()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    uint8_t buffer[4]{};
    const double nominal = sampleRate_ / 1000.0;
    while (running_)
    {
        ULONG transferred = 0;
        if (!WinUsb_ReadPipe(playbackInterface_, (UCHAR)feedbackEp_, buffer, 4, &transferred, nullptr))
        {
            if (running_)
                lastError_ = Format(L"Reading the USB feedback endpoint failed (error %lu).", GetLastError());
            break;
        }
        if (transferred < 3) continue;

        const uint32_t raw = (uint32_t)buffer[0] | ((uint32_t)buffer[1] << 8) | ((uint32_t)buffer[2] << 16) |
                             (transferred >= 4 ? (uint32_t)buffer[3] << 24 : 0);
        double value = transferred >= 4 ? raw / 65536.0 : raw / 16384.0;
        if (highSpeed_) value *= 8.0;
        if (value > nominal * 0.5 && value < nominal * 1.5)
            feedbackFrames_ = value;
    }
    if (running_ && lastError_.empty()) lastError_ = L"The USB feedback stream stopped.";
    running_ = false;
}

void UsbAudioEngine::PumpLoop()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    int index = 0;
    const int channelsIn = layout_.in.channels;
    const int channelsOut = layout_.out.channels;
    auto next = std::chrono::steady_clock::now();
    std::vector<float> input;
    std::vector<float> output;

    while (running_)
    {
        const int block = std::max(1, bufferSize_);
        if (channelsIn > 0)
        {
            while (running_ && inputRing_.AvailableFrames() < block)
                Sleep(1);
            if (!running_) break;

            input.assign((size_t)block * (size_t)channelsIn, 0.0f);
            if (!inputRing_.Read(input.data(), block)) continue;

            for (const auto& channel : buffers_->channels)
            {
                if (!channel.input || channel.channel < 0 || channel.channel >= channelsIn) continue;
                float* dst = channel.buffers[index];
                for (int f = 0; f < block; ++f)
                    dst[f] = input[(size_t)f * channelsIn + channel.channel];
            }
        }
        else
        {
            const auto period = std::chrono::microseconds((long long)(block * 1000000.0 / sampleRate_));
            next += period;
            std::this_thread::sleep_until(next);
            if (next < std::chrono::steady_clock::now()) next = std::chrono::steady_clock::now();
        }

        {
            std::lock_guard lock(callbackMutex_);
            if (buffers_ && buffers_->callbacks && buffers_->callbacks->bufferSwitch)
                buffers_->callbacks->bufferSwitch(index, ASIOFalse);
        }

        if (channelsOut > 0)
        {
            output.assign((size_t)block * (size_t)channelsOut, 0.0f);
            for (const auto& channel : buffers_->channels)
            {
                if (channel.input || channel.channel < 0 || channel.channel >= channelsOut) continue;
                const float* src = channel.buffers[index];
                for (int f = 0; f < block; ++f)
                    output[(size_t)f * channelsOut + channel.channel] = src[f];
            }
            outputRing_.Write(output.data(), block);
        }

        samplePosition_ += (uint64_t)block;
        index ^= 1;
    }
}
