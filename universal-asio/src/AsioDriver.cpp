#include "AsioDriver.h"
#include "Config.h"
#include "UsbDevice.h"

#include <shellapi.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <new>

namespace
{
constexpr long kMinBuffer = 64;
constexpr long kMaxBuffer = 2048;

void CopyText(char* destination, size_t size, const std::wstring& text)
{
    if (!destination || size == 0) return;
    const int n = WideCharToMultiByte(CP_ACP, 0, text.c_str(), -1, destination, (int)size - 1, nullptr, nullptr);
    if (n <= 0) destination[0] = 0;
    else destination[size - 1] = 0;
}
}

AsioDriver::AsioDriver() = default;

AsioDriver::~AsioDriver()
{
    engine_.Stop();
    engine_.Close();
}

HRESULT STDMETHODCALLTYPE AsioDriver::QueryInterface(REFIID riid, void** ppvObject)
{
    if (!ppvObject) return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown))
    {
        *ppvObject = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE AsioDriver::AddRef() { return (ULONG)++refs_; }

ULONG STDMETHODCALLTYPE AsioDriver::Release()
{
    const long value = --refs_;
    if (value == 0) delete this;
    return (ULONG)value;
}

ASIOBool AsioDriver::init(void* sysHandle)
{
    sysHandle_ = (HWND)sysHandle;
    engine_.Stop();
    engine_.Close();
    error_.clear();

    if (!OpenConfiguredDevice())
    {
        if (error_.empty()) error_ = L"No console is available through WinUSB.";
        LogLine(L"ASIO init failed: " + error_);
        return ASIOFalse;
    }
    LogLine(Format(L"ASIO opened %s at %.0f Hz, %d in / %d out",
                   engine_.DeviceName().c_str(), engine_.CurrentSampleRate(),
                   engine_.ChannelsIn(), engine_.ChannelsOut()));
    return ASIOTrue;
}

bool AsioDriver::OpenConfiguredDevice()
{
    auto devices = EnumerateUsbAudioDevices();
    if (devices.empty())
    {
        SetError(L"No USB Audio Class 2 console is bound to WinUSB. "
                 L"Use the panel's instructions to bind the console to WinUSB first.");
        return false;
    }

    std::vector<UsbAudioDevice> ordered;
    if (!config_.devicePath.empty())
    {
        const auto it = std::find_if(devices.begin(), devices.end(),
                                     [&](const UsbAudioDevice& d) { return d.path == config_.devicePath; });
        if (it != devices.end()) ordered.push_back(*it);
    }
    for (const auto& device : devices)
        if (ordered.empty() || device.path != ordered.front().path)
            ordered.push_back(device);

    for (const auto& device : ordered)
    {
        std::wstring error;
        if (engine_.Open(device.path, config_.sampleRate, config_.bufferSize, error))
        {
            config_.devicePath = device.path;
            config_.sampleRate = (int)engine_.CurrentSampleRate();
            config_.bufferSize = std::clamp((int)config_.bufferSize, 64, 2048);
            SaveConfig(config_);
            return true;
        }
        SetError(Format(L"%s: %s", device.DisplayName().c_str(), error.c_str()));
        engine_.Close();
    }
    return false;
}

void AsioDriver::getDriverName(char* name) { CopyText(name, 32, L"Universal Console ASIO"); }
long AsioDriver::getDriverVersion() { return 1; }
void AsioDriver::getErrorMessage(char* string) { CopyText(string, 124, error_); }

ASIOError AsioDriver::start()
{
    std::wstring error;
    if (!engine_.Start(&buffers_, error))
    {
        SetError(error);
        return ASE_HWMalfunction;
    }
    return ASE_OK;
}

ASIOError AsioDriver::stop()
{
    engine_.Stop();
    return ASE_OK;
}

ASIOError AsioDriver::getChannels(long* numInputChannels, long* numOutputChannels)
{
    if (!numInputChannels || !numOutputChannels) return ASE_InvalidParameter;
    *numInputChannels = engine_.ChannelsIn();
    *numOutputChannels = engine_.ChannelsOut();
    return ASE_OK;
}

ASIOError AsioDriver::getLatencies(long* inputLatency, long* outputLatency)
{
    const long buffer = buffers_.bufferSize > 0 ? buffers_.bufferSize : config_.bufferSize;
    if (inputLatency) *inputLatency = buffer;
    if (outputLatency) *outputLatency = buffer * 2;
    return ASE_OK;
}

ASIOError AsioDriver::getBufferSize(long* minSize, long* maxSize, long* preferredSize, long* granularity)
{
    if (!minSize || !maxSize || !preferredSize || !granularity) return ASE_InvalidParameter;
    *minSize = kMinBuffer;
    *maxSize = kMaxBuffer;
    *preferredSize = std::clamp((long)config_.bufferSize, kMinBuffer, kMaxBuffer);
    *granularity = 1;
    return ASE_OK;
}

ASIOError AsioDriver::canSampleRate(ASIOSampleRate sampleRate)
{
    if (!engine_.IsOpen())
        return sampleRate == 44100.0 || sampleRate == 48000.0 || sampleRate == 96000.0
                   ? ASE_OK
                   : ASE_NoClock;
    for (const double rate : engine_.SupportedRates())
        if (std::abs(rate - sampleRate) < 0.5) return ASE_OK;
    return ASE_NoClock;
}

ASIOError AsioDriver::getSampleRate(ASIOSampleRate* sampleRate)
{
    if (!sampleRate) return ASE_InvalidParameter;
    *sampleRate = engine_.IsOpen() ? engine_.CurrentSampleRate() : (double)config_.sampleRate;
    return ASE_OK;
}

ASIOError AsioDriver::setSampleRate(ASIOSampleRate sampleRate)
{
    if (!engine_.IsOpen()) return ASE_NotPresent;
    std::wstring error;
    if (!engine_.SetSampleRate(sampleRate, error))
    {
        SetError(error);
        return ASE_NoClock;
    }
    config_.sampleRate = (int)engine_.CurrentSampleRate();
    SaveConfig(config_);
    return ASE_OK;
}

ASIOError AsioDriver::getClockSources(ASIOClockSource* clocks, long* numSources)
{
    if (!numSources) return ASE_InvalidParameter;
    if (clocks)
    {
        clocks[0] = {};
        clocks[0].index = 0;
        clocks[0].associatedChannel = -1;
        clocks[0].associatedGroup = -1;
        clocks[0].isCurrentSource = ASIOTrue;
        std::strncpy(clocks[0].name, "Internal", sizeof(clocks[0].name) - 1);
    }
    *numSources = 1;
    return ASE_OK;
}

ASIOError AsioDriver::setClockSource(long reference)
{
    return reference == 0 ? ASE_OK : ASE_InvalidParameter;
}

ASIOError AsioDriver::getSamplePosition(ASIOSamples* sPos, ASIOTimeStamp* tStamp)
{
    if (sPos)
    {
        const uint64_t position = engine_.SamplePosition();
        sPos->hi = (unsigned long)(position >> 32);
        sPos->lo = (unsigned long)(position & 0xFFFFFFFFu);
    }
    if (tStamp)
    {
        LARGE_INTEGER counter{}, frequency{};
        QueryPerformanceCounter(&counter);
        QueryPerformanceFrequency(&frequency);
        const uint64_t ns = frequency.QuadPart > 0
                                ? (uint64_t)((long double)counter.QuadPart * 1000000000.0L / frequency.QuadPart)
                                : 0;
        tStamp->hi = (unsigned long)(ns >> 32);
        tStamp->lo = (unsigned long)(ns & 0xFFFFFFFFu);
    }
    return ASE_OK;
}

ASIOError AsioDriver::getChannelInfo(ASIOChannelInfo* info)
{
    if (!info) return ASE_InvalidParameter;
    const long channels = info->isInput ? engine_.ChannelsIn() : engine_.ChannelsOut();
    if (info->channel < 0 || info->channel >= channels) return ASE_InvalidParameter;

    info->isActive = ASIOFalse;
    for (const auto& channel : buffers_.channels)
        if (channel.input == (info->isInput != 0) && channel.channel == info->channel)
        {
            info->isActive = ASIOTrue;
            break;
        }
    info->channelGroup = 0;
    info->type = ASIOSTFloat32LSB;
    _snprintf_s(info->name, sizeof(info->name), _TRUNCATE, info->isInput ? "USB In %ld" : "USB Out %ld",
                info->channel + 1);
    return ASE_OK;
}

ASIOError AsioDriver::createBuffers(ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize,
                                    ASIOCallbacks* callbacks)
{
    if (!bufferInfos || numChannels <= 0 || !callbacks) return ASE_InvalidParameter;
    if (bufferSize < kMinBuffer || bufferSize > kMaxBuffer) return ASE_InvalidParameter;

    disposeBuffers();
    buffers_.channels.clear();
    allocations_.clear();
    buffers_.bufferSize = bufferSize;
    buffers_.callbacks = callbacks;

    for (long i = 0; i < numChannels; ++i)
    {
        auto buffer = std::make_unique<float[]>((size_t)bufferSize * 2);
        bufferInfos[i].buffers[0] = buffer.get();
        bufferInfos[i].buffers[1] = buffer.get() + bufferSize;
        AsioChannelBuffer channel;
        channel.input = bufferInfos[i].isInput != 0;
        channel.channel = bufferInfos[i].channelNum;
        channel.buffers[0] = (float*)bufferInfos[i].buffers[0];
        channel.buffers[1] = (float*)bufferInfos[i].buffers[1];
        buffers_.channels.push_back(channel);
        allocations_.push_back(std::move(buffer));
    }
    return ASE_OK;
}

ASIOError AsioDriver::disposeBuffers()
{
    engine_.Stop();
    buffers_.channels.clear();
    buffers_.bufferSize = 0;
    buffers_.callbacks = nullptr;
    allocations_.clear();
    return ASE_OK;
}

ASIOError AsioDriver::controlPanel()
{
    const std::wstring panel = GetPanelPath();
    const HINSTANCE result = ShellExecuteW(sysHandle_, L"open", panel.c_str(), nullptr,
                                         GetModuleDirectory().c_str(), SW_SHOWNORMAL);
    if ((INT_PTR)result <= 32)
    {
        SetError(L"Cannot open UniversalAsioPanel.exe next to the driver.");
        return ASE_NotPresent;
    }
    return ASE_OK;
}

ASIOError AsioDriver::future(long selector, void* opt)
{
    switch (selector)
    {
        case kAsioCanTimeInfo:
        case kAsioCanTimeCode:
            return ASE_NotPresent;
        case kAsioResetRequest:
        case kAsioResyncRequest:
        case kAsioLatenciesChanged:
            return ASE_SUCCESS;
        default:
            return ASE_NotPresent;
    }
}

ASIOError AsioDriver::outputReady() { return ASE_OK; }

void AsioDriver::SetError(const std::wstring& text)
{
    error_ = text;
    LogLine(text);
}

HRESULT CreateAsioDriver(REFIID riid, void** ppv)
{
    if (!ppv) return E_POINTER;
    auto* driver = new (std::nothrow) AsioDriver();
    if (!driver) return E_OUTOFMEMORY;
    const HRESULT result = driver->QueryInterface(riid, ppv);
    driver->Release();
    return result;
}
