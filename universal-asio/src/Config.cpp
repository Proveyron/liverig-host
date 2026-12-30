#include "Config.h"

#include <windows.h>
#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <vector>

namespace
{
std::wstring Env(const wchar_t* name, const wchar_t* fallback)
{
    wchar_t buffer[MAX_PATH * 2]{};
    const DWORD n = GetEnvironmentVariableW(name, buffer, (DWORD)std::size(buffer));
    if (n > 0 && n < std::size(buffer)) return buffer;
    return fallback;
}

std::string Utf8(const std::wstring& text)
{
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), n, nullptr, nullptr);
    return out;
}
}

std::wstring GetModuleDirectory()
{
    wchar_t path[MAX_PATH * 4]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, (DWORD)std::size(path));
    std::wstring result(path, n);
    const auto slash = result.find_last_of(L"\\/");
    return slash == std::wstring::npos ? result : result.substr(0, slash);
}

std::wstring GetConfigDirectory()
{
    std::wstring root = Env(L"ProgramData", L"C:\\ProgramData");
    std::wstring dir = root + L"\\UniversalAsio";
    CreateDirectoryW(dir.c_str(), nullptr);
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        std::wstring local = Env(L"LOCALAPPDATA", L"");
        if (!local.empty())
        {
            dir = local + L"\\UniversalAsio";
            CreateDirectoryW(dir.c_str(), nullptr);
        }
    }
    return dir;
}

std::wstring GetConfigPath() { return GetConfigDirectory() + L"\\config.ini"; }
std::wstring GetLogPath() { return GetConfigDirectory() + L"\\universal-asio.log"; }
std::wstring GetPanelPath() { return GetModuleDirectory() + L"\\UniversalAsioPanel.exe"; }

DriverConfig LoadConfig()
{
    DriverConfig c;
    const std::wstring path = GetConfigPath();
    wchar_t device[MAX_PATH * 4]{};
    GetPrivateProfileStringW(L"driver", L"device", L"", device, (DWORD)std::size(device), path.c_str());
    c.devicePath = device;
    c.sampleRate = (int)GetPrivateProfileIntW(L"driver", L"rate", 48000, path.c_str());
    c.bufferSize = (int)GetPrivateProfileIntW(L"driver", L"buffer", 256, path.c_str());
    if (c.sampleRate < 8000) c.sampleRate = 48000;
    if (c.bufferSize < 64) c.bufferSize = 256;
    return c;
}

bool SaveConfig(const DriverConfig& config)
{
    const std::wstring path = GetConfigPath();
    const std::wstring rate = std::to_wstring(config.sampleRate);
    const std::wstring buffer = std::to_wstring(config.bufferSize);
    bool ok = WritePrivateProfileStringW(L"driver", L"device", config.devicePath.c_str(), path.c_str()) != FALSE;
    ok = WritePrivateProfileStringW(L"driver", L"rate", rate.c_str(), path.c_str()) != FALSE && ok;
    ok = WritePrivateProfileStringW(L"driver", L"buffer", buffer.c_str(), path.c_str()) != FALSE && ok;
    return ok;
}

void LogLine(const std::wstring& text)
{
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t line[4096]{};
    _snwprintf_s(line, _TRUNCATE, L"%04u-%02u-%02u %02u:%02u:%02u  %s\r\n",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, text.c_str());

    const std::string utf8 = Utf8(line);
    HANDLE file = CreateFileW(GetLogPath().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
    {
        DWORD written = 0;
        WriteFile(file, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
        CloseHandle(file);
    }
}

std::wstring Format(const wchar_t* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    wchar_t buffer[4096]{};
    _vsnwprintf_s(buffer, _TRUNCATE, fmt, args);
    va_end(args);
    return buffer;
}
