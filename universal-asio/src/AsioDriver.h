#pragma once

#include <windows.h>
#include <unknwn.h>

#include <asio/iasiodrv.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "Config.h"
#include "UsbEngine.h"

class AsioDriver final : public IASIO
{
public:
    AsioDriver();
    ~AsioDriver();

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IASIO
    ASIOBool init(void* sysHandle) override;
    void getDriverName(char* name) override;
    long getDriverVersion() override;
    void getErrorMessage(char* string) override;
    ASIOError start() override;
    ASIOError stop() override;
    ASIOError getChannels(long* numInputChannels, long* numOutputChannels) override;
    ASIOError getLatencies(long* inputLatency, long* outputLatency) override;
    ASIOError getBufferSize(long* minSize, long* maxSize, long* preferredSize, long* granularity) override;
    ASIOError canSampleRate(ASIOSampleRate sampleRate) override;
    ASIOError getSampleRate(ASIOSampleRate* sampleRate) override;
    ASIOError setSampleRate(ASIOSampleRate sampleRate) override;
    ASIOError getClockSources(ASIOClockSource* clocks, long* numSources) override;
    ASIOError setClockSource(long reference) override;
    ASIOError getSamplePosition(ASIOSamples* sPos, ASIOTimeStamp* tStamp) override;
    ASIOError getChannelInfo(ASIOChannelInfo* info) override;
    ASIOError createBuffers(ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize,
                            ASIOCallbacks* callbacks) override;
    ASIOError disposeBuffers() override;
    ASIOError controlPanel() override;
    ASIOError future(long selector, void* opt) override;
    ASIOError outputReady() override;

private:
    void SetError(const std::wstring& text);
    bool OpenConfiguredDevice();

    std::atomic<long> refs_{1};
    HWND sysHandle_ = nullptr;
    DriverConfig config_;
    UsbAudioEngine engine_;
    AsioBufferSet buffers_;
    std::vector<std::unique_ptr<float[]>> allocations_;
    std::wstring error_;
};

HRESULT CreateAsioDriver(REFIID riid, void** ppv);
