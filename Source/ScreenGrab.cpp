// Grabs what is really on screen inside a window's client area. Plugin editors that draw with
// OpenGL/Direct3D (Waves, many others) can't be captured through the window itself, so this
// copies the screen pixels, but only when the window is the one visible at its own centre.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#include <cstdint>
#include <vector>

// x, y, w, h: an area of the window's client area, in physical pixels
bool grabWindowArea (void* window, int x, int y, int w, int h, std::vector<uint32_t>& pixels, int& width, int& height)
{
    auto hwnd = static_cast<HWND> (window);
    RECT rc {};
    if (hwnd == nullptr || ! GetClientRect (hwnd, &rc))
        return false;
    POINT origin { 0, 0 };
    ClientToScreen (hwnd, &origin);
    x = x < 0 ? 0 : x;
    y = y < 0 ? 0 : y;
    width = (x + w > rc.right ? rc.right - x : w);
    height = (y + h > rc.bottom ? rc.bottom - y : h);
    origin.x += x;
    origin.y += y;
    if (width < 40 || height < 40)
        return false;

    POINT centre { origin.x + width / 2, origin.y + height / 2 };
    HWND atCentre = WindowFromPoint (centre);
    if (atCentre == nullptr || GetAncestor (atCentre, GA_ROOT) != GetAncestor (hwnd, GA_ROOT))
        return false;   // covered by another window

    HDC screen = GetDC (nullptr);
    HDC mem = CreateCompatibleDC (screen);
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof (bi.bmiHeader);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height;   // top-down rows
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection (screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bmp != nullptr)
    {
        HGDIOBJ old = SelectObject (mem, bmp);
        ok = BitBlt (mem, 0, 0, width, height, screen, origin.x, origin.y, SRCCOPY | CAPTUREBLT) != 0;
        GdiFlush();
        if (ok)
        {
            auto* p = static_cast<const uint32_t*> (bits);
            pixels.assign (p, p + (size_t) width * (size_t) height);
        }
        SelectObject (mem, old);
        DeleteObject (bmp);
    }
    DeleteDC (mem);
    ReleaseDC (nullptr, screen);
    return ok;
}

bool grabWindowClient (void* window, std::vector<uint32_t>& pixels, int& width, int& height)
{
    RECT rc {};
    if (window == nullptr || ! GetClientRect (static_cast<HWND> (window), &rc))
        return false;
    return grabWindowArea (window, 0, 0, rc.right, rc.bottom, pixels, width, height);
}

// Process stats for the stress test: private memory in MB, and CPU time used by all threads in seconds.
double processMemoryMB()
{
    PROCESS_MEMORY_COUNTERS_EX pmc {};
    if (! GetProcessMemoryInfo (GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*> (&pmc), sizeof (pmc)))
        return 0.0;
    return (double) pmc.PrivateUsage / (1024.0 * 1024.0);
}

double processCpuSeconds()
{
    FILETIME created, exited, kernel, user;
    if (! GetProcessTimes (GetCurrentProcess(), &created, &exited, &kernel, &user))
        return 0.0;
    auto secs = [] (FILETIME f) { return (double) ((ULONGLONG (f.dwHighDateTime) << 32) | f.dwLowDateTime) / 1.0e7; };
    return secs (kernel) + secs (user);
}
#else
// Other platforms (Android): no screen grabs (stills come from the PC) and no process stats.
#include <cstdint>
#include <vector>
bool grabWindowArea (void*, int, int, int, int, std::vector<uint32_t>&, int&, int&) { return false; }
bool grabWindowClient (void*, std::vector<uint32_t>&, int&, int&) { return false; }
double processMemoryMB() { return 0.0; }
double processCpuSeconds() { return 0.0; }
#endif
