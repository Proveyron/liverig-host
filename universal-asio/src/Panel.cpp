#include "Config.h"
#include "UsbDevice.h"

#include <windows.h>
#include <commctrl.h>

#include <algorithm>
#include <string>
#include <vector>

#pragma comment(lib, "comctl32.lib")

namespace
{
constexpr int kDeviceCombo = 1001;
constexpr int kRateCombo = 1002;
constexpr int kBufferCombo = 1003;
constexpr int kRefreshButton = 1004;
constexpr int kSaveButton = 1005;
constexpr int kCloseButton = 1006;
constexpr int kStatus = 1007;

const int kRates[] = {44100, 48000, 88200, 96000, 176400, 192000};
const int kBuffers[] = {64, 128, 256, 512, 1024, 2048};

class Panel
{
public:
    HWND window = nullptr;
    HWND deviceCombo = nullptr;
    HWND rateCombo = nullptr;
    HWND bufferCombo = nullptr;
    HWND status = nullptr;
    std::vector<UsbAudioDevice> devices;
    DriverConfig config;

    bool Create(HINSTANCE instance)
    {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"UniversalAsioPanel";
        RegisterClassExW(&wc);

        window = CreateWindowExW(0, wc.lpszClassName, L"Universal Console ASIO  -  Settings",
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 700, 470, nullptr, nullptr, instance, this);
        if (!window) return false;
        ShowWindow(window, SW_SHOWNORMAL);
        UpdateWindow(window);
        return true;
    }

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        Panel* self = reinterpret_cast<Panel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE)
        {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = reinterpret_cast<Panel*>(create->lpCreateParams);
            self->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        }
        if (self) return self->Handle(msg, wParam, lParam);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT Handle(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
            case WM_CREATE:
                BuildControls();
                return 0;
            case WM_COMMAND:
                switch (LOWORD(wParam))
                {
                    case kRefreshButton:
                        RefreshDevices();
                        return 0;
                    case kSaveButton:
                        Save();
                        return 0;
                    case kCloseButton:
                        DestroyWindow(window);
                        return 0;
                    case kDeviceCombo:
                        if (HIWORD(wParam) == CBN_SELCHANGE) UpdateDeviceInfo();
                        return 0;
                    default:
                        break;
                }
                break;
            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;
            default:
                break;
        }
        return DefWindowProcW(window, msg, wParam, lParam);
    }

    static HWND Child(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style,
                      int x, int y, int w, int h, int id = 0)
    {
        HWND control = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                                       x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
        SendMessageW(control, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        return control;
    }

    void BuildControls()
    {
        Child(window, L"STATIC", L"Console (USB Audio Class 2 over WinUSB)", 0, 20, 18, 640, 20);
        deviceCombo = Child(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 20, 40, 640, 200, kDeviceCombo);

        Child(window, L"STATIC", L"Sample rate", 0, 20, 88, 120, 20);
        rateCombo = Child(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 20, 108, 150, 200, kRateCombo);
        for (const int rate : kRates)
        {
            const std::wstring text = std::to_wstring(rate) + L" Hz";
            SendMessageW(rateCombo, CB_ADDSTRING, 0, (LPARAM)text.c_str());
        }

        Child(window, L"STATIC", L"ASIO buffer", 0, 196, 88, 120, 20);
        bufferCombo = Child(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 196, 108, 150, 200, kBufferCombo);
        for (const int size : kBuffers)
        {
            const std::wstring text = std::to_wstring(size) + L" samples";
            SendMessageW(bufferCombo, CB_ADDSTRING, 0, (LPARAM)text.c_str());
        }

        Child(window, L"BUTTON", L"Refresh", BS_PUSHBUTTON, 380, 106, 100, 28, kRefreshButton);
        Child(window, L"STATIC",
              L"1. Bind the console's audio interface to WinUSB (Zadig -> WinUSB, or install inf\\UniversalConsoleWinUSB.inf).\r\n"
              L"2. Refresh here, pick the console, choose rate/buffer and Save.\r\n"
              L"3. In the ASIO host, select \"Universal Console ASIO\".",
              0, 20, 150, 660, 58);
        status = Child(window, L"EDIT", L"", WS_BORDER | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
                       20, 218, 660, 150, kStatus);
        Child(window, L"BUTTON", L"Save", BS_DEFPUSHBUTTON, 20, 390, 110, 30, kSaveButton);
        Child(window, L"BUTTON", L"Close", BS_PUSHBUTTON, 140, 390, 110, 30, kCloseButton);

        config = LoadConfig();
        RefreshDevices();
    }

    void RefreshDevices()
    {
        const std::wstring previous = config.devicePath;
        devices = EnumerateUsbAudioDevices();
        SendMessageW(deviceCombo, CB_RESETCONTENT, 0, 0);
        for (const auto& device : devices)
        {
            const std::wstring text = device.DisplayName() + L"  ["
                                      + Format(L"%04X:%04X", device.vid, device.pid) + L"]";
            SendMessageW(deviceCombo, CB_ADDSTRING, 0, (LPARAM)text.c_str());
        }

        int selected = 0;
        if (!previous.empty())
        {
            for (size_t i = 0; i < devices.size(); ++i)
                if (devices[i].path == previous) { selected = (int)i; break; }
        }
        if (!devices.empty())
        {
            SendMessageW(deviceCombo, CB_SETCURSEL, selected, 0);
            config.devicePath = devices[(size_t)selected].path;
        }
        else
        {
            SendMessageW(deviceCombo, CB_SETCURSEL, (WPARAM)-1, 0);
        }

        int rateIndex = 1;
        for (int i = 0; i < (int)std::size(kRates); ++i)
            if (kRates[i] == config.sampleRate) rateIndex = i;
        SendMessageW(rateCombo, CB_SETCURSEL, rateIndex, 0);

        int bufferIndex = 2;
        for (int i = 0; i < (int)std::size(kBuffers); ++i)
            if (kBuffers[i] == config.bufferSize) bufferIndex = i;
        SendMessageW(bufferCombo, CB_SETCURSEL, bufferIndex, 0);

        UpdateDeviceInfo();
    }

    void UpdateDeviceInfo()
    {
        const int index = (int)SendMessageW(deviceCombo, CB_GETCURSEL, 0, 0);
        std::wstring text;
        if (index < 0 || index >= (int)devices.size())
        {
            text = L"No WinUSB UAC2 console found.\r\n\r\n"
                   L"The console must be bound to WinUSB instead of its vendor driver. "
                   L"Use Zadig (select the console's audio interface, choose WinUSB, Install Driver), "
                   L"or install the generated INF. Then press Refresh and Save here.";
        }
        else
        {
            const auto& device = devices[(size_t)index];
            config.devicePath = device.path;
            text = Format(L"%s\r\nVID:PID %04X:%04X\r\n%d inputs / %d outputs\r\nUSB address: %s",
                          device.DisplayName().c_str(), device.vid, device.pid,
                          device.layout.in.channels, device.layout.out.channels, device.path.c_str());
            if (device.layout.in.channels > 0 && device.layout.out.channels > 0)
                text += L"\r\n\r\nDuplex: capture drives the ASIO callback; playback follows the device clock.";
        }
        SetWindowTextW(status, text.c_str());
    }

    void Save()
    {
        const int deviceIndex = (int)SendMessageW(deviceCombo, CB_GETCURSEL, 0, 0);
        if (deviceIndex < 0 || deviceIndex >= (int)devices.size())
        {
            MessageBoxW(window, L"Select a WinUSB console first.", L"Universal Console ASIO", MB_OK | MB_ICONINFORMATION);
            return;
        }
        const int rateIndex = (int)SendMessageW(rateCombo, CB_GETCURSEL, 0, 0);
        const int bufferIndex = (int)SendMessageW(bufferCombo, CB_GETCURSEL, 0, 0);
        config.devicePath = devices[(size_t)deviceIndex].path;
        config.sampleRate = kRates[std::clamp(rateIndex, 0, (int)std::size(kRates) - 1)];
        config.bufferSize = kBuffers[std::clamp(bufferIndex, 0, (int)std::size(kBuffers) - 1)];
        if (!SaveConfig(config))
        {
            MessageBoxW(window, L"Could not write the configuration file.", L"Universal Console ASIO", MB_OK | MB_ICONERROR);
            return;
        }
        SetWindowTextW(status, L"Saved. The ASIO driver will open this console at the selected rate and buffer.\r\n\r\n"
                               L"Restart the audio engine in the host if it was already running.");
    }
};
}

int APIENTRY WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int)
{
    INITCOMMONCONTROLSEX common{};
    common.dwSize = sizeof(common);
    common.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&common);

    Panel panel;
    if (!panel.Create(instance)) return 1;

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
