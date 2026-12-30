// Windows splash with a spinner on its own thread: the main thread can block while the engine and UI load
// and the arc keeps turning in its own window/message loop.
#if defined (_WIN32)

#include <windows.h>
#include <shellapi.h>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shell32.lib")
#include "BinaryData.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

namespace
{
class NativeSplash
{
public:
    explicit NativeSplash (std::wstring backgroundFile)
        : backgroundPath (std::move (backgroundFile))
    {
        thread = std::thread ([this] { run(); });
    }

    ~NativeSplash()
    {
        if (! thread.joinable()) return;
        for (int i = 0; i < 200 && ! ready.load(); ++i)
            std::this_thread::sleep_for (std::chrono::milliseconds (5));
        if (const auto h = window.load())
            PostMessageW (h, WM_CLOSE, 0, 0);
        thread.join();
    }

private:
    static constexpr const wchar_t* className = L"LiveRigSplashWindow";

    static LRESULT CALLBACK windowProc (HWND h, UINT m, WPARAM w, LPARAM l)
    {
        auto* self = reinterpret_cast<NativeSplash*> (GetWindowLongPtrW (h, GWLP_USERDATA));
        if (m == WM_NCCREATE)
        {
            auto* cs = reinterpret_cast<CREATESTRUCTW*> (l);
            self = reinterpret_cast<NativeSplash*> (cs->lpCreateParams);
            SetWindowLongPtrW (h, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (self));
        }
        if (m == WM_TIMER && self != nullptr)
        {
            self->angle += 0.12f;
            InvalidateRect (h, nullptr, FALSE);
            return 0;
        }
        if (m == WM_PAINT && self != nullptr)
        {
            self->paint (h);
            return 0;
        }
        if (m == WM_LBUTTONUP && self != nullptr)
        {
            POINT p { (LONG) (short) LOWORD (l), (LONG) (short) HIWORD (l) };
            if (PtInRect (&self->creditRect, p))
                ShellExecuteW (nullptr, L"open", L"https://www.instagram.com/lucas.silva.audio",
                               nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        if (m == WM_SETCURSOR && self != nullptr && LOWORD (l) == HTCLIENT)
        {
            POINT p;
            GetCursorPos (&p);
            ScreenToClient (h, &p);
            if (PtInRect (&self->creditRect, p))
            {
                SetCursor (LoadCursorW (nullptr, MAKEINTRESOURCEW (32649)));   // IDC_HAND
                return TRUE;
            }
        }
        if (m == WM_CLOSE) { DestroyWindow (h); return 0; }
        if (m == WM_DESTROY) { PostQuitMessage (0); return 0; }
        return DefWindowProcW (h, m, w, l);
    }

    void run()
    {
        Gdiplus::GdiplusStartupInput gdiplusInput;
        ULONG_PTR gdiplusToken = 0;
        Gdiplus::GdiplusStartup (&gdiplusToken, &gdiplusInput, nullptr);
        if (! backgroundPath.empty())
        {
            auto img = std::make_unique<Gdiplus::Image> (backgroundPath.c_str());
            if (img != nullptr && img->GetLastStatus() == Gdiplus::Ok)
                background = std::move (img);
            DeleteFileW (backgroundPath.c_str());
        }

        WNDCLASSEXW wc {};
        wc.cbSize = sizeof (wc);
        wc.lpfnWndProc = windowProc;
        wc.hInstance = GetModuleHandleW (nullptr);
        wc.hCursor = LoadCursorW (nullptr, MAKEINTRESOURCEW (32512));   // IDC_ARROW
        wc.lpszClassName = className;
        wc.hbrBackground = CreateSolidBrush (RGB (24, 25, 28));
        RegisterClassExW (&wc);   // already registered by a previous run: fine

        const int sw = GetSystemMetrics (SM_CXSCREEN), sh = GetSystemMetrics (SM_CYSCREEN);
        const int w = sw * 2 / 5 > 360 ? sw * 2 / 5 : 360;
        const int h = sh * 2 / 5 > 240 ? sh * 2 / 5 : 240;
        const HWND hwnd = CreateWindowExW (WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, className, L"LiveRig Host", WS_POPUP,
                                           (sw - w) / 2, (sh - h) / 2, w, h,
                                           nullptr, nullptr, wc.hInstance, this);
        window.store (hwnd);
        ready.store (true);
        if (hwnd == nullptr)
        {
            Gdiplus::GdiplusShutdown (gdiplusToken);
            return;
        }
        ShowWindow (hwnd, SW_SHOWNOACTIVATE);   // never steal activation from the app window
        UpdateWindow (hwnd);
        SetTimer (hwnd, 1, 16, nullptr);
        MSG msg;
        while (GetMessageW (&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage (&msg);
            DispatchMessageW (&msg);
        }
        KillTimer (hwnd, 1);
        background.reset();
        Gdiplus::GdiplusShutdown (gdiplusToken);
    }

    void paint (HWND h)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint (h, &ps);
        RECT rc;
        GetClientRect (h, &rc);
        HDC mem = CreateCompatibleDC (dc);
        HBITMAP bmp = CreateCompatibleBitmap (dc, rc.right, rc.bottom);
        const auto oldBitmap = SelectObject (mem, bmp);
        const int logoH = rc.bottom / 7 > 26 ? rc.bottom / 7 : 26;
        const int radius = (rc.bottom / 6 > 22 ? rc.bottom / 6 : 22) < 60 ? (rc.bottom / 6 > 22 ? rc.bottom / 6 : 22) : 60;
        const int cx = rc.right / 2, cy = rc.bottom / 2 + 12;
        {
            // GDI+ gives the arc and the type proper anti-aliasing
            Gdiplus::Graphics gfx (mem);
            gfx.SetSmoothingMode (Gdiplus::SmoothingModeAntiAlias);
            gfx.SetTextRenderingHint (Gdiplus::TextRenderingHintAntiAliasGridFit);
            Gdiplus::SolidBrush backdrop (Gdiplus::Color (255, 24, 25, 28));
            if (background != nullptr)
            {
                gfx.DrawImage (background.get(), 0, 0, rc.right, rc.bottom);
                Gdiplus::SolidBrush shade (Gdiplus::Color (70, 24, 25, 28));
                gfx.FillRectangle (&shade, 0, 0, rc.right, rc.bottom);
            }
            else
                gfx.FillRectangle (&backdrop, 0, 0, rc.right, rc.bottom);
            Gdiplus::StringFormat centre;
            centre.SetAlignment (Gdiplus::StringAlignmentCenter);
            centre.SetLineAlignment (Gdiplus::StringAlignmentCenter);
            Gdiplus::FontFamily family (L"Segoe UI");
            Gdiplus::Font logo (&family, (Gdiplus::REAL) logoH, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush blue (Gdiplus::Color (255, 47, 169, 224));
            Gdiplus::RectF logoRect (0.0f, (Gdiplus::REAL) (rc.bottom / 5), (Gdiplus::REAL) rc.right,
                                     (Gdiplus::REAL) logoH + 8.0f);
            gfx.DrawString (L"LIVERIG", -1, &logo, logoRect, &centre, &blue);
            Gdiplus::Pen pen (Gdiplus::Color (255, 47, 169, 224), 5.0f);
            pen.SetStartCap (Gdiplus::LineCapRound);
            pen.SetEndCap (Gdiplus::LineCapRound);
            gfx.DrawArc (&pen, (Gdiplus::REAL) (cx - radius), (Gdiplus::REAL) (cy - radius),
                         (Gdiplus::REAL) radius * 2.0f, (Gdiplus::REAL) radius * 2.0f,
                         angle * 57.2957795f, 110.0f);
            Gdiplus::Font smallFont (&family, 16.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush grey (Gdiplus::Color (255, 150, 154, 162));
            Gdiplus::RectF textRect (0.0f, (Gdiplus::REAL) (cy + radius + 16), (Gdiplus::REAL) rc.right, 26.0f);
            gfx.DrawString (L"Carregando...", -1, &smallFont, textRect, &centre, &grey);
            Gdiplus::Font creditFont (&family, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush creditInk (Gdiplus::Color (255, 47, 169, 224));
            Gdiplus::RectF creditRectF (0.0f, (Gdiplus::REAL) (rc.bottom - 28), (Gdiplus::REAL) rc.right, 20.0f);
            gfx.DrawString (L"criado por Lucas Silva  -  Instagram: @lucas.silva.audio",
                            -1, &creditFont, creditRectF, &centre, &creditInk);
            creditRect = { 0, rc.bottom - 28, rc.right, rc.bottom - 8 };
        }
        BitBlt (dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject (mem, oldBitmap);
        DeleteObject (bmp);
        DeleteDC (mem);
        EndPaint (h, &ps);
    }

    std::thread thread;
    std::atomic<HWND> window { nullptr };
    std::atomic<bool> ready { false };
    RECT creditRect {};
    std::wstring backgroundPath;
    std::unique_ptr<Gdiplus::Image> background;
    float angle = 0.0f;
};

std::unique_ptr<NativeSplash> splash;
}

void lrStartSplash()
{
    std::wstring path;
    if (BinaryData::splash_audio_pngSize > 0)
    {
        wchar_t folder[MAX_PATH] {};
        if (GetTempPathW (MAX_PATH, folder) > 0)
        {
            path = std::wstring (folder) + L"liverig-splash-bg.png";
            std::ofstream out (path, std::ios::binary | std::ios::trunc);
            out.write (BinaryData::splash_audio_png, (std::streamsize) BinaryData::splash_audio_pngSize);
            if (! out.good()) path.clear();
        }
    }
    splash = std::make_unique<NativeSplash> (std::move (path));
}
void lrStopSplash() { splash.reset(); }

#else

void lrStartSplash() {}
void lrStopSplash() {}

#endif
