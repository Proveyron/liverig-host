#pragma once

#include <string>

struct DriverConfig
{
    std::wstring devicePath;
    int sampleRate = 48000;
    int bufferSize = 256;
};

std::wstring GetModuleDirectory();
std::wstring GetConfigDirectory();
std::wstring GetConfigPath();
std::wstring GetLogPath();
std::wstring GetPanelPath();

DriverConfig LoadConfig();
bool SaveConfig(const DriverConfig& config);
void LogLine(const std::wstring& text);
std::wstring Format(const wchar_t* fmt, ...);
