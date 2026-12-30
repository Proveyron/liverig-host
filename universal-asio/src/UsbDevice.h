#pragma once

#include <windows.h>
#include <winusb.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "UsbDescriptors.h"

struct UsbAudioDevice
{
    std::wstring path;
    std::wstring name;
    uint16_t vid = 0;
    uint16_t pid = 0;
    uac::Layout layout;

    bool HasAudio() const
    {
        return layout.error == uac::Error::none && (layout.in.channels > 0 || layout.out.channels > 0);
    }

    std::wstring DisplayName() const;
};

std::vector<UsbAudioDevice> EnumerateUsbAudioDevices();

class UsbDevice
{
public:
    UsbDevice() = default;
    ~UsbDevice();
    UsbDevice(const UsbDevice&) = delete;
    UsbDevice& operator=(const UsbDevice&) = delete;

    bool Open(const std::wstring& path, std::wstring& error);
    void Close();
    bool IsOpen() const { return main_ != nullptr; }

    bool ReadConfiguration(std::vector<uint8_t>& configuration, uint16_t& vid, uint16_t& pid, std::wstring& error);
    bool SetAlt(int iface, int alt, std::wstring& error);
    bool Control(uint8_t requestType, uint8_t request, uint16_t value, uint16_t index, void* data, uint16_t length);
    bool GetSpeed(bool& highSpeed);

    bool ProbeRates(const uac::Layout& layout, std::vector<double>& rates);
    bool SetSampleRate(const uac::Layout& layout, double wanted, double& actual, std::wstring& error);

    WINUSB_INTERFACE_HANDLE MainHandle() const { return main_; }
    WINUSB_INTERFACE_HANDLE InterfaceHandle(int number) const;
    const std::wstring& Path() const { return path_; }

private:
    bool BuildInterfaceMap(std::wstring& error);
    bool ReadDescriptor(uint8_t type, uint8_t index, std::vector<uint8_t>& data, std::wstring& error);
    int ClockRequest(const uac::Layout& layout, int id) const;
    int ClockSource(const uac::Layout& layout, int id);
    std::vector<int> StreamClocks(const uac::Layout& layout);

    HANDLE file_ = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE main_ = nullptr;
    std::map<int, WINUSB_INTERFACE_HANDLE> interfaces_;
    std::wstring path_;
};
