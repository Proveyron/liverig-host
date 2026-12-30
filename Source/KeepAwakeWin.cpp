// Windows: the machine never sleeps or blanks its screen while LiveRig runs, and Windows doesn't slow the process
// down (power throttling / EcoQoS puts a window that isn't in front on the efficient cores at a lower clock).
// Its own file, so <windows.h> stays out of the JUCE code.
#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>

void keepWindowsAwake()
{
    // continuous: holds for as long as this (the message) thread lives, i.e. the whole session
    SetThreadExecutionState (ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);

    // power throttling off (Windows 10 1709 and later; looked up, so older Windows simply skips it)
    using SetInfo = BOOL (WINAPI*) (HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
    if (auto* kernel = GetModuleHandleW (L"kernel32.dll"))
        if (auto set = reinterpret_cast<SetInfo> (reinterpret_cast<void*> (GetProcAddress (kernel, "SetProcessInformation"))))
        {
            PROCESS_POWER_THROTTLING_STATE state {};
            state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
            state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
           #ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
            state.ControlMask |= PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
           #endif
            state.StateMask = 0;   // controlled and off: full speed, timers as asked
            set (GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof (state));
        }
}
#endif
