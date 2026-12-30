#include "UsbDevice.h"
#include "Config.h"

#include <setupapi.h>
#include <winusbio.h>
#include <usbspec.h>

#include <algorithm>
#include <cstring>
#include <iterator>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "winusb.lib")

namespace
{
const GUID kUsbDeviceInterface =
    {0xA5DCBF10, 0x6530, 0x11D2, {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}};

uint32_t ReadU32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

std::wstring ReadRegistryString(HDEVINFO set, SP_DEVINFO_DATA& info, DWORD property)
{
    wchar_t buffer[1024]{};
    DWORD type = 0;
    DWORD size = sizeof(buffer);
    if (SetupDiGetDeviceRegistryPropertyW(set, &info, property, &type, (PBYTE)buffer, size, nullptr))
        return buffer;
    return {};
}
}

std::wstring UsbAudioDevice::DisplayName() const
{
    if (!name.empty()) return name;
    return Format(L"USB %04X:%04X", vid, pid);
}

UsbDevice::~UsbDevice() { Close(); }

bool UsbDevice::Open(const std::wstring& path, std::wstring& error)
{
    Close();
    path_ = path;
    file_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file_ == INVALID_HANDLE_VALUE)
    {
        error = Format(L"Cannot open %s (error %lu). Is the console bound to WinUSB?",
                       path.c_str(), GetLastError());
        return false;
    }

    if (!WinUsb_Initialize(file_, &main_))
    {
        error = Format(L"WinUsb_Initialize failed (error %lu). The device is not using the WinUSB driver.",
                       GetLastError());
        Close();
        return false;
    }

    if (!BuildInterfaceMap(error))
    {
        Close();
        return false;
    }
    return true;
}

void UsbDevice::Close()
{
    for (auto& item : interfaces_)
        if (item.second && item.second != main_) WinUsb_Free(item.second);
    interfaces_.clear();
    if (main_) { WinUsb_Free(main_); main_ = nullptr; }
    if (file_ != INVALID_HANDLE_VALUE) { CloseHandle(file_); file_ = INVALID_HANDLE_VALUE; }
    path_.clear();
}

bool UsbDevice::BuildInterfaceMap(std::wstring& error)
{
    interfaces_.clear();
    USB_INTERFACE_DESCRIPTOR descriptor{};
    if (!WinUsb_QueryInterfaceSettings(main_, 0, &descriptor))
    {
        error = L"Cannot read the WinUSB interface settings.";
        return false;
    }
    interfaces_[descriptor.bInterfaceNumber] = main_;

    for (UCHAR index = 0; index < 32; ++index)
    {
        WINUSB_INTERFACE_HANDLE handle = nullptr;
        if (!WinUsb_GetAssociatedInterface(main_, index, &handle))
            break;
        USB_INTERFACE_DESCRIPTOR associated{};
        if (WinUsb_QueryInterfaceSettings(handle, 0, &associated))
        {
            if (!interfaces_.count(associated.bInterfaceNumber))
                interfaces_[associated.bInterfaceNumber] = handle;
            else
                WinUsb_Free(handle);
        }
        else
        {
            WinUsb_Free(handle);
        }
    }
    return true;
}

bool UsbDevice::ReadDescriptor(uint8_t type, uint8_t index, std::vector<uint8_t>& data, std::wstring& error)
{
    data.resize(65536);
    ULONG transferred = 0;
    if (!WinUsb_GetDescriptor(main_, type, index, 0, data.data(), (ULONG)data.size(), &transferred))
    {
        error = Format(L"WinUsb_GetDescriptor(%u) failed (error %lu).", (unsigned)type, GetLastError());
        data.clear();
        return false;
    }
    data.resize(transferred);
    return true;
}

bool UsbDevice::ReadConfiguration(std::vector<uint8_t>& configuration, uint16_t& vid, uint16_t& pid,
                                  std::wstring& error)
{
    std::vector<uint8_t> device;
    if (!ReadDescriptor(USB_DEVICE_DESCRIPTOR_TYPE, 0, device, error)) return false;
    if (device.size() < sizeof(USB_DEVICE_DESCRIPTOR))
    {
        error = L"The USB device descriptor is too short.";
        return false;
    }
    USB_DEVICE_DESCRIPTOR descriptor{};
    std::memcpy(&descriptor, device.data(), sizeof(descriptor));
    vid = descriptor.idVendor;
    pid = descriptor.idProduct;

    return ReadDescriptor(USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, configuration, error);
}

bool UsbDevice::SetAlt(int iface, int alt, std::wstring& error)
{
    WINUSB_INTERFACE_HANDLE handle = InterfaceHandle(iface);
    if (!handle)
    {
        error = Format(L"Interface %d is not available through WinUSB.", iface);
        return false;
    }
    if (!WinUsb_SetCurrentAlternateSetting(handle, (UCHAR)alt))
    {
        error = Format(L"Setting interface %d alternate %d failed (error %lu).", iface, alt, GetLastError());
        return false;
    }
    return true;
}

bool UsbDevice::Control(uint8_t requestType, uint8_t request, uint16_t value, uint16_t index,
                        void* data, uint16_t length)
{
    WINUSB_INTERFACE_HANDLE handle = InterfaceHandle(index & 0xFF);
    if (!handle) handle = main_;
    WINUSB_SETUP_PACKET setup{};
    setup.RequestType = requestType;
    setup.Request = request;
    setup.Value = value;
    setup.Index = index;
    setup.Length = length;
    ULONG transferred = 0;
    return WinUsb_ControlTransfer(handle, setup, (PUCHAR)data, length, &transferred, nullptr) != FALSE;
}

bool UsbDevice::GetSpeed(bool& highSpeed)
{
    UCHAR speed = 0;
    ULONG length = sizeof(speed);
    if (!WinUsb_QueryDeviceInformation(main_, DEVICE_SPEED, &length, &speed))
        return false;
    highSpeed = speed >= HighSpeed;
    return true;
}

WINUSB_INTERFACE_HANDLE UsbDevice::InterfaceHandle(int number) const
{
    const auto it = interfaces_.find(number);
    return it == interfaces_.end() ? nullptr : it->second;
}

int UsbDevice::ClockRequest(const uac::Layout& layout, int id) const
{
    const auto it = layout.clocks.find(id);
    const int ac = it != layout.clocks.end() && it->second.ac >= 0 ? it->second.ac : layout.acIface;
    return (id << 8) | (ac >= 0 ? ac : 0);
}

int UsbDevice::ClockSource(const uac::Layout& layout, int id)
{
    for (int hops = 0; hops < 8 && layout.clocks.count(id); ++hops)
    {
        const auto& clock = layout.clocks.at(id);
        if (clock.kind == uac::Clock::source) return id;
        if (clock.inputs.empty()) break;
        int pin = 1;
        uint8_t value = 0;
        if (clock.kind == uac::Clock::selector &&
            Control(0xA1, 0x01, 0x0100, ClockRequest(layout, id), &value, 1) && value >= 1)
            pin = value;
        id = clock.inputs[(size_t)std::clamp(pin - 1, 0, (int)clock.inputs.size() - 1)];
    }
    return layout.clocks.count(id) && layout.clocks.at(id).kind == uac::Clock::source ? id : -1;
}

std::vector<int> UsbDevice::StreamClocks(const uac::Layout& layout)
{
    std::vector<int> ids;
    for (const auto* stream : {&layout.in, &layout.out})
    {
        if (stream->iface < 0) continue;
        const int id = ClockSource(layout, layout.clockFor(*stream));
        if (id >= 0 && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    }
    return ids;
}

bool UsbDevice::ProbeRates(const uac::Layout& layout, std::vector<double>& rates)
{
    rates.clear();
    const auto ids = StreamClocks(layout);
    if (ids.empty()) return false;

    const int request = ClockRequest(layout, ids[0]);
    uint8_t head[2]{};
    if (!Control(0xA1, 0x02, 0x0100, request, head, 2)) return false;
    const int count = head[0] | (head[1] << 8);
    std::vector<uint8_t> buffer((size_t)(2 + 12 * std::clamp(count, 1, 32)));
    if (!Control(0xA1, 0x02, 0x0100, request, buffer.data(), (uint16_t)buffer.size())) return false;

    const double standard[] = {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0};
    for (int i = 0; i < std::min(count, 32); ++i)
    {
        const size_t offset = 2 + (size_t)i * 12;
        const double lo = ReadU32(&buffer[offset]);
        const double hi = ReadU32(&buffer[offset + 4]);
        bool any = false;
        for (const double rate : standard)
            if (rate >= lo && rate <= hi)
            {
                if (std::find(rates.begin(), rates.end(), rate) == rates.end()) rates.push_back(rate);
                any = true;
            }
        if (!any && lo >= 8000.0 && lo <= 768000.0 &&
            std::find(rates.begin(), rates.end(), lo) == rates.end())
            rates.push_back(lo);
    }
    return !rates.empty();
}

bool UsbDevice::SetSampleRate(const uac::Layout& layout, double wanted, double& actual, std::wstring& error)
{
    actual = wanted;
    const auto ids = StreamClocks(layout);
    if (ids.empty())
        return true;   // fixed-rate device

    bool ok = false;
    for (const int id : ids)
    {
        const auto& clock = layout.clocks.at(id);
        const int request = ClockRequest(layout, id);
        const uint32_t value = (uint32_t)wanted;
        uint8_t data[4] = {(uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
        const bool set = (clock.controls & 3) != 1 &&
                         Control(0x21, 0x01, 0x0100, request, data, 4);

        for (int tries = 0; tries < 20; ++tries)
        {
            uint8_t valid = 1;
            if (!Control(0xA1, 0x01, 0x0200, request, &valid, 1) || valid != 0) break;
            Sleep(10);
        }

        uint8_t back[4]{};
        const uint32_t got = Control(0xA1, 0x01, 0x0100, request, back, 4) ? ReadU32(back) : 0;
        if (got >= 8000 && got <= 768000)
        {
            actual = (double)got;
            ok = true;
        }
        else
        {
            ok = ok || set;
        }
    }

    if (!ok)
        error = Format(L"The console did not accept %.0f Hz.", wanted);
    return ok;
}

std::vector<UsbAudioDevice> EnumerateUsbAudioDevices()
{
    std::vector<UsbAudioDevice> result;
    HDEVINFO set = SetupDiGetClassDevsW(&kUsbDeviceInterface, nullptr, nullptr,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return result;

    for (DWORD index = 0;; ++index)
    {
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &kUsbDeviceInterface, index, &interfaceData))
            break;

        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, nullptr, 0, &needed, nullptr);
        if (needed == 0) continue;

        std::vector<uint8_t> storage(needed);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA deviceInfo{};
        deviceInfo.cbSize = sizeof(deviceInfo);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, detail, needed, &needed, &deviceInfo))
            continue;

        std::wstring path = detail->DevicePath;
        if (std::find_if(result.begin(), result.end(), [&](const UsbAudioDevice& d) { return d.path == path; }) != result.end())
            continue;

        UsbDevice device;
        std::wstring error;
        if (!device.Open(path, error))
            continue;

        std::vector<uint8_t> configuration;
        uint16_t vid = 0, pid = 0;
        if (!device.ReadConfiguration(configuration, vid, pid, error))
            continue;

        const auto layout = uac::parse(configuration);
        if (layout.error != uac::Error::none ||
            (layout.in.channels == 0 && layout.out.channels == 0))
            continue;

        UsbAudioDevice info;
        info.path = path;
        info.vid = vid;
        info.pid = pid;
        info.layout = layout;
        info.name = ReadRegistryString(set, deviceInfo, SPDRP_FRIENDLYNAME);
        if (info.name.empty()) info.name = ReadRegistryString(set, deviceInfo, SPDRP_DEVICEDESC);
        result.push_back(std::move(info));
    }

    SetupDiDestroyDeviceInfoList(set);
    return result;
}
