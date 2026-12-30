// The plugin windows streamed to a remote controller (RemoteLink.cpp): grabbing one window's pixels and giving it
// mouse and keyboard input, with the Win32 API. Windows only; the rest of the app never includes <windows.h>.
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <vector>
#include <cstdint>

namespace wingui
{
// the window's pixels (BGRA, top-down) at its physical size, as the compositor has them: works for GDI, Direct2D,
// Direct3D and OpenGL editors (PW_RENDERFULLCONTENT), even when covered
bool capture (void* window, int& w, int& h, std::vector<uint32_t>& pixels)
{
    auto hwnd = (HWND) window;
    RECT rc;
    if (! GetClientRect (hwnd, &rc)) return false;
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    HDC wdc = GetDC (hwnd);
    HDC mem = CreateCompatibleDC (wdc);
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof (BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection (mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bmp != nullptr)
    {
        auto old = SelectObject (mem, bmp);
        ok = PrintWindow (hwnd, mem, PW_CLIENTONLY | 0x00000002 /* PW_RENDERFULLCONTENT */) != FALSE;
        if (! ok) ok = BitBlt (mem, 0, 0, w, h, wdc, 0, 0, SRCCOPY) != FALSE;
        if (ok)
        {
            GdiFlush();
            pixels.resize ((size_t) w * (size_t) h);
            memcpy (pixels.data(), bits, pixels.size() * 4);
        }
        SelectObject (mem, old);
        DeleteObject (bmp);
    }
    DeleteDC (mem);
    ReleaseDC (hwnd, wdc);
    return ok;
}

// the window's client area on the screen, in physical pixels
void clientOrigin (void* window, int& x, int& y)
{
    POINT p { 0, 0 };
    ClientToScreen ((HWND) window, &p);
    x = p.x;
    y = p.y;
}

void makeTopmost (void* window)
{
    SetWindowPos ((HWND) window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// ---- messages: the window gets them as if the mouse were there, the real mouse doesn't move
static HWND target = nullptr;   // the child window under the press (the drag and the keys go to it)

static HWND deepestChild (HWND top, POINT screen)
{
    HWND h = top;
    for (;;)
    {
        POINT local = screen;
        ScreenToClient (h, &local);
        HWND c = ChildWindowFromPointEx (h, local, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
        if (c == nullptr || c == h) return h;
        h = c;
    }
}

static LPARAM localPoint (HWND h, POINT screen)
{
    ScreenToClient (h, &screen);
    return MAKELPARAM ((short) screen.x, (short) screen.y);
}

// kind: 1 press, 2 drag, 3 release, 4 wheel (value = notches x 120), 5 double click, 6 right click, 7 move
void postMouse (void* window, int kind, int x, int y, int value)
{
    auto top = (HWND) window;
    POINT screen { x, y };
    ClientToScreen (top, &screen);
    if (kind == 1 || kind == 5 || kind == 6 || kind == 7 || target == nullptr || ! IsWindow (target))
        target = deepestChild (top, screen);
    const LPARAM lp = localPoint (target, screen);
    switch (kind)
    {
        case 1: PostMessage (target, WM_MOUSEMOVE, 0, lp); PostMessage (target, WM_LBUTTONDOWN, MK_LBUTTON, lp); break;
        case 2: PostMessage (target, WM_MOUSEMOVE, MK_LBUTTON, lp); break;
        case 3: PostMessage (target, WM_LBUTTONUP, 0, lp); break;
        case 4: PostMessage (target, WM_MOUSEWHEEL, MAKEWPARAM (0, (short) value), MAKELPARAM ((short) screen.x, (short) screen.y)); break;
        case 5:
            PostMessage (target, WM_LBUTTONDOWN, MK_LBUTTON, lp); PostMessage (target, WM_LBUTTONUP, 0, lp);
            PostMessage (target, WM_LBUTTONDBLCLK, MK_LBUTTON, lp); PostMessage (target, WM_LBUTTONUP, 0, lp);
            break;
        case 6: PostMessage (target, WM_RBUTTONDOWN, MK_RBUTTON, lp); PostMessage (target, WM_RBUTTONUP, 0, lp); break;
        case 7: PostMessage (target, WM_MOUSEMOVE, 0, lp); break;
        default: break;
    }
}

// ---- the real mouse: for editors that read the cursor themselves (endless knob drags). The press goes where it was
// tapped; a drag moves the mouse by the finger's movement (an editor may put the cursor back meanwhile)
static void send (DWORD flags, LONG dx = 0, LONG dy = 0, DWORD data = 0)
{
    INPUT in {};
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.mouseData = data;
    in.mi.dwFlags = flags;
    SendInput (1, &in, sizeof (INPUT));
}

static void moveTo (POINT screen)
{
    const int vx = GetSystemMetrics (SM_XVIRTUALSCREEN), vy = GetSystemMetrics (SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics (SM_CXVIRTUALSCREEN), vh = GetSystemMetrics (SM_CYVIRTUALSCREEN);
    send (MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK,
          (LONG) (((screen.x - vx) * 65535LL) / (vw > 1 ? vw - 1 : 1)), (LONG) (((screen.y - vy) * 65535LL) / (vh > 1 ? vh - 1 : 1)));
}

static POINT lastDrag { 0, 0 };

void realMouse (void* window, int kind, int x, int y, int value)
{
    auto top = (HWND) window;
    POINT screen { x, y };
    ClientToScreen (top, &screen);
    switch (kind)
    {
        case 1: SetForegroundWindow (top); moveTo (screen); send (MOUSEEVENTF_LEFTDOWN); lastDrag = screen; break;
        case 2: send (MOUSEEVENTF_MOVE, screen.x - lastDrag.x, screen.y - lastDrag.y); lastDrag = screen; break;
        case 3: send (MOUSEEVENTF_LEFTUP); break;
        case 4: moveTo (screen); send (MOUSEEVENTF_WHEEL, 0, 0, (DWORD) value); break;
        case 5: moveTo (screen); send (MOUSEEVENTF_LEFTDOWN); send (MOUSEEVENTF_LEFTUP); send (MOUSEEVENTF_LEFTDOWN); send (MOUSEEVENTF_LEFTUP); break;
        case 6: moveTo (screen); send (MOUSEEVENTF_RIGHTDOWN); send (MOUSEEVENTF_RIGHTUP); break;
        case 7: moveTo (screen); break;
        default: break;
    }
}

// the controller's Shift/Alt latches: hold the key down on this PC while the remote window is being used
void setModifiers (bool shift, bool alt)
{
    static bool shiftDown = false, altDown = false;
    auto key = [] (WORD vk, bool down)
    {
        INPUT in {};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
        SendInput (1, &in, sizeof (INPUT));
    };
    if (shift != shiftDown) { key (VK_LSHIFT, shift); shiftDown = shift; }
    if (alt != altDown) { key (VK_LMENU, alt); altDown = alt; }
}

// typed text (a value into a field): to the window last pressed, or as keystrokes with the real mouse
void typeText (void* window, const wchar_t* text, bool real)
{
    for (const wchar_t* c = text; *c != 0; ++c)
    {
        if (real)
        {
            INPUT in[2] {};
            in[0].type = in[1].type = INPUT_KEYBOARD;
            if (*c == L'\n')
            {
                in[0].ki.wVk = in[1].ki.wVk = VK_RETURN;
                in[1].ki.dwFlags = KEYEVENTF_KEYUP;
            }
            else
            {
                in[0].ki.wScan = in[1].ki.wScan = *c;
                in[0].ki.dwFlags = KEYEVENTF_UNICODE;
                in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            }
            SendInput (2, in, sizeof (INPUT));
        }
        else
        {
            HWND t = target != nullptr && IsWindow (target) ? target : (HWND) window;
            if (*c == L'\n')
            {
                PostMessage (t, WM_KEYDOWN, VK_RETURN, 1);
                PostMessage (t, WM_CHAR, L'\r', 1);
                PostMessage (t, WM_KEYUP, VK_RETURN, 0xC0000001);
            }
            else
                PostMessage (t, WM_CHAR, *c, 1);
        }
    }
}
}
#endif

#ifdef _WIN32
namespace wingui
{
// a plain dark child window over a plugin's window while it opens: what the plugin shows before it has drawn (white,
// or the last plugin's picture) is never seen. x, y, w, h: physical pixels in the parent's client area
static LRESULT CALLBACK coverProc (HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW (h, m, w, l);
}

void* coverShow (void* parent, void* existing, int x, int y, int w, int h, unsigned rgb)
{
    static ATOM cls = 0;
    static HBRUSH brush = nullptr;
    if (cls == 0)
    {
        brush = CreateSolidBrush (RGB ((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255));
        WNDCLASSW wc {};
        wc.lpfnWndProc = coverProc;
        wc.hInstance = GetModuleHandleW (nullptr);
        wc.hbrBackground = brush;
        wc.lpszClassName = L"LiveRigCover";
        cls = RegisterClassW (&wc);
    }
    HWND c = (HWND) existing;
    if (c == nullptr)
        c = CreateWindowExW (0, L"LiveRigCover", L"", WS_CHILD | WS_CLIPSIBLINGS, x, y, w, h, (HWND) parent, nullptr, GetModuleHandleW (nullptr), nullptr);
    if (c != nullptr)
        SetWindowPos (c, HWND_TOP, x, y, w, h, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    return c;
}

void coverHide (void* cover)
{
    if (cover != nullptr) DestroyWindow ((HWND) cover);
}
}
#endif

#ifdef _WIN32
#include <winsock2.h>
namespace wingui
{
// tests: a tiny send buffer, so big frames go out in parts (as over a busy Wi-Fi)
void setSendBuffer (int socketHandle, int bytes)
{
    setsockopt ((SOCKET) socketHandle, SOL_SOCKET, SO_SNDBUF, (const char*) &bytes, sizeof (bytes));
}
}
#endif

#ifdef _WIN32
namespace wingui
{
// a child window showing a picture (the app as it looked a moment ago) over the whole window while a plugin opens
// under it: nothing changes on screen until the plugin has drawn, then the dialog appears whole
static LRESULT CALLBACK pictureProc (HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint (h, &ps);
        if (auto bmp = (HBITMAP) GetWindowLongPtrW (h, GWLP_USERDATA))
        {
            HDC mem = CreateCompatibleDC (dc);
            auto old = SelectObject (mem, bmp);
            BITMAP b {};
            GetObject (bmp, sizeof (b), &b);
            BitBlt (dc, 0, 0, b.bmWidth, b.bmHeight, mem, 0, 0, SRCCOPY);
            SelectObject (mem, old);
            DeleteDC (mem);
        }
        EndPaint (h, &ps);
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_DESTROY)
        if (auto bmp = (HBITMAP) GetWindowLongPtrW (h, GWLP_USERDATA)) DeleteObject (bmp);
    return DefWindowProcW (h, m, w, l);
}

void* pictureShow (void* parent, int x, int y, int w, int h, const uint32_t* bgra)
{
    static ATOM cls = 0;
    if (cls == 0)
    {
        WNDCLASSW wc {};
        wc.lpfnWndProc = pictureProc;
        wc.hInstance = GetModuleHandleW (nullptr);
        wc.lpszClassName = L"LiveRigPicture";
        cls = RegisterClassW (&wc);
    }
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof (BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC (nullptr);
    HBITMAP bmp = CreateDIBSection (screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC (nullptr, screen);
    if (bmp == nullptr) return nullptr;
    memcpy (bits, bgra, (size_t) w * (size_t) h * 4);
    HWND c = CreateWindowExW (0, L"LiveRigPicture", L"", WS_CHILD | WS_CLIPSIBLINGS, x, y, w, h, (HWND) parent, nullptr, GetModuleHandleW (nullptr), nullptr);
    if (c == nullptr) { DeleteObject (bmp); return nullptr; }
    SetWindowLongPtrW (c, GWLP_USERDATA, (LONG_PTR) bmp);
    SetWindowPos (c, HWND_TOP, x, y, w, h, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    UpdateWindow (c);
    return c;
}
}
#endif

#ifdef _WIN32
namespace wingui
{
void raiseToTop (void* w) { if (w != nullptr) SetWindowPos ((HWND) w, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }


}
#endif

#ifdef _WIN32
#ifdef LIVERIG_TURBOJPEG
#include <turbojpeg.h>
namespace wingui
{
// one changed rectangle of the window, straight from the captured BGRA pixels: no copy and no per-pixel loop.
// 4:4:4 keeps text and coloured edges crisp when still; 4:2:0 + fast DCT is cheaper while a finger moves.
bool encodeJpeg (const uint32_t* pixels, int stride, int x, int y, int w, int h,
                 int quality, bool fullChroma, bool fastDct, std::vector<uint8_t>& out)
{
    out.clear();
    if (pixels == nullptr || w <= 0 || h <= 0 || stride < x + w) return false;
    static thread_local tjhandle enc = tjInitCompress();
    if (enc == nullptr) return false;
    unsigned char* buf = nullptr;
    unsigned long size = 0;
    const auto* src = reinterpret_cast<const unsigned char*> (pixels + (size_t) y * (size_t) stride + (size_t) x);
    const int q = quality < 1 ? 1 : quality > 100 ? 100 : quality;
    if (tjCompress2 (enc, src, w, stride * 4, h, TJPF_BGRX, &buf, &size,
                     fullChroma ? TJSAMP_444 : TJSAMP_420, q, fastDct ? TJFLAG_FASTDCT : 0) != 0)
        return false;
    out.assign (buf, buf + size);
    tjFree (buf);
    return size > 0;
}
}
#endif
#endif

