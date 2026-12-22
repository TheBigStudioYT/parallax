#include "joydialog.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>

namespace {

enum : int { IdCenterTime = 101, IdCenterMax, IdLaser, IdArmDrop, IdDeadZone, IdInvTurn, IdInvTilt, IdInvTwist, IdSave, IdCancel };

struct Ctx {
    JoySettings* s = nullptr;
    bool done = false, saved = false;
    HFONT font = nullptr;
    int dpi = 96;
};

int px(const Ctx& c, int v) { return MulDiv(v, c.dpi, 96); }

std::wstring num(float v) {
    wchar_t b[32];
    swprintf(b, 32, L"%g", v);
    return b;
}

float readNum(HWND dlg, int id, float fallback, float lo, float hi) {
    wchar_t b[64] = {};
    GetDlgItemTextW(dlg, id, b, 64);
    for (wchar_t& ch : b) if (ch == L',') ch = L'.';  // "2,5" typed the European way
    wchar_t* end = nullptr;
    const float v = std::wcstof(b, &end);
    if (end == b) return fallback;
    return std::clamp(v, lo, hi);
}

void add(HWND dlg, Ctx& c, const wchar_t* cls, const wchar_t* text, DWORD style, int id, int x, int y, int w, int h,
         DWORD ex = 0) {
    HWND ctl = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, px(c, x), px(c, y), px(c, w), px(c, h), dlg,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(ctl, WM_SETFONT, reinterpret_cast<WPARAM>(c.font), TRUE);
}

LRESULT CALLBACK Proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    Ctx* c = reinterpret_cast<Ctx*>(GetWindowLongPtrW(dlg, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        c = static_cast<Ctx*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(c));
        const JoySettings& s = *c->s;
        const DWORD edit = WS_TABSTOP | ES_AUTOHSCROLL, label = SS_LEFT, check = WS_TABSTOP | BS_AUTOCHECKBOX;
        int y = 16;
        add(dlg, *c, L"STATIC", L"Auto-centre: seconds to ease back to straight ahead (0 = off)", label, 0, 16, y, 420, 20);
        add(dlg, *c, L"EDIT", num(s.centerTime).c_str(), edit, IdCenterTime, 446, y - 3, 70, 24, WS_EX_CLIENTEDGE);
        y += 34;
        add(dlg, *c, L"STATIC", L"Auto-centre: fastest it eases back (degrees a second)", label, 0, 16, y, 420, 20);
        add(dlg, *c, L"EDIT", num(s.centerMax).c_str(), edit, IdCenterMax, 446, y - 3, 70, 24, WS_EX_CLIENTEDGE);
        y += 34;
        add(dlg, *c, L"STATIC", L"Laser angle: degrees up from the top end (-60 to 90)", label, 0, 16, y, 420, 20);
        add(dlg, *c, L"EDIT", std::to_wstring(s.laserAngle).c_str(), edit, IdLaser, 446, y - 3, 70, 24, WS_EX_CLIENTEDGE);
        y += 34;
        add(dlg, *c, L"STATIC", L"Arm lower offset, metres (more = hands reach lower; 0 to 1)", label, 0, 16, y, 420, 20);
        add(dlg, *c, L"EDIT", num(s.armDrop).c_str(), edit, IdArmDrop, 446, y - 3, 70, 24, WS_EX_CLIENTEDGE);
        y += 34;
        add(dlg, *c, L"STATIC", L"Stick dead zone, % (raise it if a stick drifts)", label, 0, 16, y, 420, 20);
        add(dlg, *c, L"EDIT", std::to_wstring(s.deadZone).c_str(), edit, IdDeadZone, 446, y - 3, 70, 24, WS_EX_CLIENTEDGE);
        y += 40;
        add(dlg, *c, L"STATIC", L"Invert (if a Joy-Con moves the opposite way):", label, 0, 16, y, 400, 20);
        y += 26;
        add(dlg, *c, L"BUTTON", L"Turn (left / right)", check, IdInvTurn, 28, y, 150, 22);
        add(dlg, *c, L"BUTTON", L"Tilt (up / down)", check, IdInvTilt, 200, y, 150, 22);
        add(dlg, *c, L"BUTTON", L"Twist", check, IdInvTwist, 370, y, 100, 22);
        CheckDlgButton(dlg, IdInvTurn, s.invTurn ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IdInvTilt, s.invTilt ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IdInvTwist, s.invTwist ? BST_CHECKED : BST_UNCHECKED);
        y += 40;
        add(dlg, *c, L"BUTTON", L"Save", WS_TABSTOP | BS_DEFPUSHBUTTON, IdSave, 326, y, 90, 28);
        add(dlg, *c, L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, IdCancel, 426, y, 90, 28);
        SetFocus(GetDlgItem(dlg, IdCenterTime));
        SendDlgItemMessageW(dlg, IdCenterTime, EM_SETSEL, 0, -1);  // typing replaces it
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IdSave || LOWORD(wp) == IDOK) {
            JoySettings& s = *c->s;
            s.centerTime = readNum(dlg, IdCenterTime, s.centerTime, 0, 600);
            s.centerMax = readNum(dlg, IdCenterMax, s.centerMax, 0, 180);
            s.laserAngle = int(std::lround(readNum(dlg, IdLaser, float(s.laserAngle), -60, 90)));
            s.armDrop = readNum(dlg, IdArmDrop, s.armDrop, 0, 1);
            s.deadZone = int(std::lround(readNum(dlg, IdDeadZone, float(s.deadZone), 0, 60)));
            s.invTurn = IsDlgButtonChecked(dlg, IdInvTurn) == BST_CHECKED;
            s.invTilt = IsDlgButtonChecked(dlg, IdInvTilt) == BST_CHECKED;
            s.invTwist = IsDlgButtonChecked(dlg, IdInvTwist) == BST_CHECKED;
            c->saved = true;
            DestroyWindow(dlg);
        } else if (LOWORD(wp) == IdCancel || LOWORD(wp) == IDCANCEL) {
            DestroyWindow(dlg);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(dlg);
        return 0;
    case WM_DESTROY:
        if (c) c->done = true;
        return 0;
    }
    return DefWindowProcW(dlg, msg, wp, lp);
}

}  // namespace

bool editJoySettings(HWND owner, JoySettings& s) {
    static bool registered = false;
    const wchar_t* cls = L"ParallaxJoySettings";
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = cls;
        registered = RegisterClassW(&wc) != 0;
    }
    JoySettings work = s;
    Ctx c;
    c.s = &work;
    using DpiFn = UINT(WINAPI*)(HWND);
    static auto dpiFn = reinterpret_cast<DpiFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    c.dpi = dpiFn ? int(dpiFn(owner)) : 96;
    c.font = CreateFontW(-MulDiv(10, c.dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                         L"Segoe UI");
    // Size the window so its inside is 532 x 304 (at 96 dpi), centred on the launcher.
    RECT r = {0, 0, px(c, 532), px(c, 304)};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT o{};
    GetWindowRect(owner, &o);
    const int w = r.right - r.left, h = r.bottom - r.top;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, cls, L"Joy-Con settings", style, (o.left + o.right - w) / 2,
                               (o.top + o.bottom - h) / 2, w, h, owner, nullptr, GetModuleHandleW(nullptr), &c);
    if (!dlg) {
        DeleteObject(c.font);
        return false;
    }
    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    MSG m;
    while (!c.done) {
        const BOOL got = GetMessageW(&m, nullptr, 0, 0);
        if (got <= 0) {  // the app is closing: pass that on to the main loop
            if (got == 0) PostQuitMessage(int(m.wParam));
            DestroyWindow(dlg);
            break;
        }
        if (IsDialogMessageW(dlg, &m)) continue;  // Tab, Enter and Esc
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    DeleteObject(c.font);
    if (c.saved) s = work;
    return c.saved;
}
