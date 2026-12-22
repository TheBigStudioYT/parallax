#include "micoverlay.h"

#include <mmdeviceapi.h>
#include <endpointvolume.h>

// Not in MinGW's headers: the endpoint peak meter (endpointvolume.h in the Windows SDK).
struct __declspec(uuid("C02216F6-8C67-4B5B-9D00-D008E73E0064")) IAudioMeterInformation : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float* peak) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMeteringChannelCount(UINT* count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChannelsPeakValues(UINT32 count, float* peaks) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryHardwareSupport(DWORD* mask) = 0;
};
__CRT_UUID_DECL(IAudioMeterInformation, 0xC02216F6, 0x8C67, 0x4B5B, 0x9D, 0x00, 0xD0, 0x08, 0xE7, 0x3E, 0x00, 0x64)

#include <algorithm>
#include <cmath>

namespace {
constexpr int kW = 150, kH = 46;  // DIPs
constexpr UINT_PTR kTimer = 1;
constexpr int kHotkey = 0x5041;
}  // namespace

void MicOverlay::show(bool on) {
    if (!hwnd_) {
        if (!on) return;
        WNDCLASSW wc{};
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"ParallaxMicOverlay";
        wc.hCursor = LoadCursor(nullptr, IDC_HAND);
        RegisterClassW(&wc);
        HDC screen = GetDC(nullptr);
        dpi_ = GetDeviceCaps(screen, LOGPIXELSX);
        ReleaseDC(nullptr, screen);
        hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE, wc.lpszClassName,
                                L"Parallax mic", WS_POPUP, 0, 0, MulDiv(kW, dpi_, 96), MulDiv(kH, dpi_, 96), nullptr,
                                nullptr, wc.hInstance, this);
        if (!hwnd_) return;
        SetLayeredWindowAttributes(hwnd_, 0, 225, LWA_ALPHA);
        RegisterHotKey(hwnd_, kHotkey, MOD_CONTROL | MOD_NOREPEAT, 'M');
        device();
    }
    if (on) {
        place();
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        SetTimer(hwnd_, kTimer, 50, nullptr);
    } else {
        KillTimer(hwnd_, kTimer);
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void MicOverlay::place() {
    // Top-right corner of the main screen, clear of the edge.
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int w = MulDiv(kW, dpi_, 96), h = MulDiv(kH, dpi_, 96), m = MulDiv(12, dpi_, 96);
    SetWindowPos(hwnd_, HWND_TOPMOST, work.right - w - m, work.top + m, w, h, SWP_NOACTIVATE);
}

bool MicOverlay::device() {
    release();
    lastOpen_ = GetTickCount64();
    if (!enumerator_ && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator_))))
        return haveMic_ = false;
    IMMDevice* dev = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eCapture, eConsole, &dev)) || !dev) return haveMic_ = false;
    dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&volume_));
    dev->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&meter_));
    dev->Release();
    haveMic_ = volume_ != nullptr;
    return haveMic_;
}

void MicOverlay::release() {
    if (volume_) volume_->Release(), volume_ = nullptr;
    if (meter_) meter_->Release(), meter_ = nullptr;
}

void MicOverlay::destroy() {
    if (hwnd_) {
        UnregisterHotKey(hwnd_, kHotkey);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    release();
    if (enumerator_) enumerator_->Release(), enumerator_ = nullptr;
}

bool MicOverlay::muted() {
    BOOL m = FALSE;
    if (volume_ && SUCCEEDED(volume_->GetMute(&m))) muted_ = m != FALSE;
    return muted_;
}

void MicOverlay::toggleMute() {
    if (!volume_) device();
    if (!volume_) return;
    volume_->SetMute(muted() ? FALSE : TRUE, nullptr);
    muted();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void MicOverlay::paint(HDC out) {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    const int W = rc.right, H = rc.bottom;
    HDC dc = CreateCompatibleDC(out);
    HBITMAP bmp = CreateCompatibleBitmap(out, W, H);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    auto px = [&](float v) { return int(std::lround(v * dpi_ / 96.0f)); };
    auto brush = [&](COLORREF c) { return CreateSolidBrush(c); };

    HBRUSH bg = brush(RGB(24, 26, 34));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    // Mic button (left): green when on, red with a slash when muted, grey with no mic.
    const bool m = muted();
    const COLORREF micC = !haveMic_ ? RGB(120, 120, 130) : m ? RGB(235, 80, 70) : RGB(60, 200, 150);
    HBRUSH b = brush(micC);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, px(2.2f)), micC);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
    RoundRect(dc, px(17), px(9), px(27), px(27), px(10), px(10));  // capsule
    SelectObject(dc, GetStockObject(NULL_BRUSH));
    Arc(dc, px(13), px(14), px(31), px(32), px(31), px(23), px(13), px(23));  // stand
    MoveToEx(dc, px(22), px(32), nullptr);
    LineTo(dc, px(22), px(37));
    MoveToEx(dc, px(17), px(37), nullptr);
    LineTo(dc, px(28), px(37));
    if (m || !haveMic_) {
        HPEN slash = CreatePen(PS_SOLID, std::max(1, px(2.6f)), RGB(255, 255, 255));
        SelectObject(dc, slash);
        MoveToEx(dc, px(12), px(8), nullptr);
        LineTo(dc, px(33), px(38));
        SelectObject(dc, pen);
        DeleteObject(slash);
    }
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(pen);

    // Divider.
    HBRUSH dv = brush(RGB(60, 64, 78));
    RECT d = {px(44), px(9), px(45), px(37)};
    FillRect(dc, &d, dv);
    DeleteObject(dv);

    // Speaker (what the others hear) and its meter.
    const COLORREF spC = RGB(220, 222, 230);
    HBRUSH sb = brush(spC);
    HPEN sp = CreatePen(PS_SOLID, 1, spC);
    ob = SelectObject(dc, sb);
    op = SelectObject(dc, sp);
    POINT spk[6] = {{px(54), px(19)}, {px(59), px(19)}, {px(65), px(13)}, {px(65), px(33)}, {px(59), px(27)}, {px(54), px(27)}};
    Polygon(dc, spk, 6);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(sb);
    DeleteObject(sp);
    const int bars = 8;
    const int lit = int(std::ceil(level_ * bars - 0.05f));
    for (int i = 0; i < bars; ++i) {
        const float x0 = 74 + i * 8.5f, hgt = 6 + i * 2.6f;
        RECT r = {px(x0), px(36 - hgt), px(x0 + 5.5f), px(36)};
        COLORREF c = i < lit ? (i >= 6 ? RGB(240, 90, 70) : i >= 4 ? RGB(244, 185, 66) : RGB(60, 200, 150)) : RGB(55, 58, 70);
        HBRUSH bb = brush(c);
        FillRect(dc, &r, bb);
        DeleteObject(bb);
    }
    BitBlt(out, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

LRESULT CALLBACK MicOverlay::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<MicOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;  // clicking it doesn't take focus from the game
    case WM_LBUTTONDOWN:
        if (self) self->toggleMute();
        return 0;
    case WM_HOTKEY:
        if (self && wp == kHotkey) self->toggleMute();
        return 0;
    case WM_TIMER:
        if (self) {
            // Look for the default mic again now and then (it can change or be plugged in).
            if (!self->haveMic_ ? GetTickCount64() - self->lastOpen_ > 3000 : GetTickCount64() - self->lastOpen_ > 10000)
                self->device();
            float peak = 0;
            if (self->meter_ && !self->muted()) self->meter_->GetPeakValue(&peak);
            // Loudness-like scale: about -40 dB at the bottom, 0 dB at the top.
            const float db = peak > 1e-5f ? 20 * std::log10(peak) : -100;
            const float target = std::clamp((db + 40) / 40, 0.0f, 1.0f);
            self->level_ = target > self->level_ ? target : self->level_ * 0.85f + target * 0.15f;
            // Stay on top of a game that went full screen after us.
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (self) self->paint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
