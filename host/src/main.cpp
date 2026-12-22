// Parallax Host — the Windows side of Parallax.
// Opens the launcher window (app library + settings).

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>

#include "launcher.h"
#include "quickstart.h"

namespace {

Launcher g_launcher;
bool g_tracking = false;

// Per-monitor DPI functions, looked up at runtime so older Windows still starts.
UINT windowDpi(HWND hwnd) {
    using Fn = UINT(WINAPI*)(HWND);
    static Fn fn = reinterpret_cast<Fn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    if (fn) return fn(hwnd);
    HDC dc = GetDC(hwnd);
    UINT dpi = UINT(GetDeviceCaps(dc, LOGPIXELSX));
    ReleaseDC(hwnd, dc);
    return dpi;
}

void enableDpiAwareness() {
    using Fn = BOOL(WINAPI*)(HANDLE);
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")));
    if (fn) fn(reinterpret_cast<HANDLE>(-4));  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    else SetProcessDPIAware();
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        if (!g_launcher.init(hwnd)) return -1;
        g_launcher.setDpi(windowDpi(hwnd));
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, 1, 1000, nullptr);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        g_launcher.paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;  // Direct2D paints the whole window

    case WM_SIZE:
        g_launcher.resize(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_DPICHANGED: {
        g_launcher.setDpi(HIWORD(wParam));
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    case WM_MOUSEMOVE:
        if (!g_tracking) {
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            g_tracking = true;
        }
        g_launcher.mouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_MOUSELEAVE:
        g_tracking = false;
        g_launcher.mouseLeave();
        return 0;
    case WM_LBUTTONUP:
        g_launcher.click(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), false);
        return 0;
    case WM_RBUTTONUP:
        g_launcher.click(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), true);
        return 0;
    case WM_MOUSEWHEEL:
        g_launcher.wheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(LoadCursor(nullptr, g_launcher.hoveringSomething() ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_DROPFILES:
        g_launcher.dropFiles(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE) g_launcher.refreshLibrary();  // pick up files added in Explorer
        return 0;
    case WM_TIMER:
        g_launcher.tick();
        return 0;

    case WM_INPUT:
        g_launcher.rawInput(lParam);
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    case Launcher::kWorkerMessage:  // the Quest import worker has news
        g_launcher.invalidateFromWorker();
        return 0;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        UINT dpi = windowDpi(hwnd);
        mmi->ptMinTrackSize.x = MulDiv(720, int(dpi), 96);
        mmi->ptMinTrackSize.y = MulDiv(520, int(dpi), 96);
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd, 1);
        g_launcher.shutdown();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmdLine, int showCmd) {
    // Restart / Update: wait for the old copy to close first.
    if (const wchar_t* w = cmdLine ? wcsstr(cmdLine, L"--wait-pid ") : nullptr) {
        if (HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, DWORD(_wtoi(w + 11)))) {
            WaitForSingleObject(old, 15000);
            CloseHandle(old);
        }
    }
    quick::cleanUpOldCopies();
    enableDpiAwareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // for the file dialog and Explorer

    const wchar_t className[] = L"ParallaxHostWindow";
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = className;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);

    HDC screen = GetDC(nullptr);
    int dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);

    HWND hwnd = CreateWindowExW(0, className, L"Parallax", WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT,
                                MulDiv(1280, dpi, 96), MulDiv(780, dpi, 96),
                                nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, showCmd);

    // Wait for messages when nothing moves; while the camera eases, draw every frame
    // (Present waits for the monitor's refresh, so this doesn't spin the CPU).
    MSG msg = {};
    for (;;) {
        if (g_launcher.animating() && !IsIconic(hwnd)) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) break;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (msg.message == WM_QUIT) break;
            g_launcher.paint();
        } else {
            if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CoUninitialize();
    return 0;
}
