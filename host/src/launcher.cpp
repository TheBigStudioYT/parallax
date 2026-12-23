#include "launcher.h"

#include <shlobj.h>

#include <commdlg.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "quickstart.h"
#include "vrsetup.h"

namespace {

// Palette
constexpr UINT32 kBg         = 0x0E1116;
constexpr UINT32 kSidebar    = 0x141922;
constexpr UINT32 kPanel      = 0x1B2230;
constexpr UINT32 kPanelHover = 0x252F42;
constexpr UINT32 kInk        = 0xF2F4F8;
constexpr UINT32 kMuted      = 0x8C96A8;
constexpr UINT32 kTeal       = 0x2EC4B6;
constexpr UINT32 kCoral      = 0xFF6B57;

constexpr UINT32 kTileColors[] = {0x2EC4B6, 0xFF6B57, 0x7A6FF0, 0xF4B942, 0x3A86FF, 0xE25C9A};

struct PassthroughColor { const wchar_t* name; UINT32 rgb; };
constexpr PassthroughColor kPassthroughColors[] = {
    {L"Black", 0x000000},
    {L"Dark gray", 0x2B2B2B},
    {L"Midnight blue", 0x101A3A},
};
constexpr int kPassthroughCount = sizeof(kPassthroughColors) / sizeof(kPassthroughColors[0]);

// Layout (DIPs)
constexpr float kSidebarW = 232;
constexpr float kPad = 40;
constexpr float kTileW = 200;
constexpr float kTileH = 170;
constexpr float kGap = 20;
constexpr float kGridTop = 140;

const wchar_t* kVersion = L"v0.12.0";
// Lets Update read the version of a downloaded copy.
__attribute__((used)) volatile const char kVersionMark[] = "PARALLAX_VERSION=0.12.0";
const wchar_t* kRepoUrl = L"https://github.com/TheBigStudioYT/parallax";
const wchar_t* kDevModeHelpUrl = L"https://developers.meta.com/horizon/documentation/native/android/mobile-device-setup/";
const wchar_t* kToolsTermsUrl = L"https://developer.android.com/studio/terms";

// The Store page: official places to get VR games. Parallax only opens them in the
// person's own web browser; it never downloads anything from them.
struct StoreLink {
    const wchar_t* name;
    const wchar_t* about;
    const wchar_t* withParallax;
    const wchar_t* url;
    UINT32 color;
};
const StoreLink kStores[] = {
    {L"Meta Horizon Store",
     L"The official store for Quest games and apps, free and paid. Games you get here install to your Quest headset.",
     L"With Parallax: install the game on your Quest, then add its APK to your Library.",
     L"https://www.meta.com/experiences/", 0x3A86FF},
    {L"Steam VR games",
     L"PC VR games for Windows. They don't need Parallax: they run on your PC through SteamVR with a PC VR headset.",
     L"With Parallax: nothing to add. Play them straight from Steam.",
     L"https://store.steampowered.com/vr/", 0x7A6FF0},
    {L"itch.io: Quest games",
     L"Indie games, many free. Some developers offer the Quest APK as a direct download on the game's page.",
     L"With Parallax: download the APK the developer offers, then drag it into your Library.",
     L"https://itch.io/games/tag-oculus-quest", 0xFF6B57},
    {L"SideQuest",
     L"A community store of Quest apps, demos and early-access games from independent developers.",
     L"With Parallax: install through SideQuest, then add the APK you own to your Library.",
     L"https://sidequestvr.com/", 0x2EC4B6},
};
constexpr int kStoreCount = sizeof(kStores) / sizeof(kStores[0]);

constexpr float kVrSpeeds[] = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f};
constexpr int kVrSpeedCount = sizeof(kVrSpeeds) / sizeof(kVrSpeeds[0]);
// Laser tilt for resting hands, in degrees: the Touch profile's laser leaves the
// controller at an angle, so this lifts it back onto where you're looking.
constexpr int kVrAimTilts[] = {0, 10, 20, 30, 40, 50, 60};
constexpr int kVrAimCount = sizeof(kVrAimTilts) / sizeof(kVrAimTilts[0]);
// How far below your head a hand reaches the ground, in metres (roughly how tall you stand).
constexpr float kVrDrops[] = {0.35f, 0.45f, 0.55f, 0.65f, 0.8f, 1.0f};
constexpr int kVrDropCount = sizeof(kVrDrops) / sizeof(kVrDrops[0]);

// Webcam hands: how far the virtual hands move for a given real movement.
constexpr float kMocapGains[] = {0.6f, 0.8f, 1.0f, 1.25f, 1.5f, 2.0f};
constexpr int kMocapGainCount = sizeof(kMocapGains) / sizeof(kMocapGains[0]);

template <class T> void release(T*& p) { if (p) { p->Release(); p = nullptr; } }

D2D1_RECT_F rect(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }

bool inside(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

UINT32 colorFor(const std::wstring& s) {
    unsigned h = 2166136261u;
    for (wchar_t c : s) h = (h ^ static_cast<unsigned>(c)) * 16777619u;
    return kTileColors[h % (sizeof(kTileColors) / sizeof(kTileColors[0]))];
}

std::wstring formatSize(unsigned long long bytes) {
    wchar_t buf[64];
    if (bytes >= 1024ull * 1024 * 1024)
        std::swprintf(buf, 64, L"%.1f GB", bytes / (1024.0 * 1024 * 1024));
    else
        std::swprintf(buf, 64, L"%.1f MB", bytes / (1024.0 * 1024));
    return buf;
}

std::wstring clockText() {
    wchar_t buf[64] = {};
    GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, buf, 64);
    return buf;
}

} // namespace

// ---------------------------------------------------------------------------
// Setup

bool Launcher::init(HWND hwnd) {
    hwnd_ = hwnd;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr,
                                 reinterpret_cast<void**>(&d2d_)))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&dwrite_)))) return false;
    if (FAILED(d2d_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND),
                                       nullptr, 0, &round_))) return false;
    pickFontFamily();

    fLogo_       = makeFormat(22, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    fTitle_      = makeFormat(32, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    fHeading_    = makeFormat(20, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    fBody_       = makeFormat(15, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    fBodyStrong_ = makeFormat(15, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    fBodyCenter_ = makeFormat(15, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    fBodyRight_  = makeFormat(15, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    fSmall_      = makeFormat(13, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    fSmallWrap_  = makeFormat(13, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    fHeadingWrap_ = makeFormat(20, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    fLetter_     = makeFormat(56, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    fPlus_       = makeFormat(48, DWRITE_FONT_WEIGHT_LIGHT, DWRITE_TEXT_ALIGNMENT_CENTER);
    for (auto* f : formats_) if (!f) return false;

    loadSettings();
    refreshLibrary();
    return true;
}

// Use Segoe UI (every Windows 10/11 PC has it); fall back to whatever is installed.
void Launcher::pickFontFamily() {
    const wchar_t* preferred[] = {L"Segoe UI", L"Tahoma", L"Arial", L"Verdana", L"DejaVu Sans"};
    IDWriteFontCollection* fonts = nullptr;
    if (FAILED(dwrite_->GetSystemFontCollection(&fonts, FALSE)) || !fonts) return;
    for (const wchar_t* name : preferred) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(fonts->FindFamilyName(name, &index, &exists)) && exists) {
            fontFamily_ = name;
            release(fonts);
            return;
        }
    }
    // Last resort: the first family on the system.
    IDWriteFontFamily* family = nullptr;
    IDWriteLocalizedStrings* names = nullptr;
    wchar_t buf[128] = {};
    if (fonts->GetFontFamilyCount() > 0 && SUCCEEDED(fonts->GetFontFamily(0, &family)) &&
        SUCCEEDED(family->GetFamilyNames(&names)) && SUCCEEDED(names->GetString(0, buf, 128)))
        fontFamily_ = buf;
    release(names);
    release(family);
    release(fonts);
}

IDWriteTextFormat* Launcher::makeFormat(float size, DWRITE_FONT_WEIGHT weight,
                                        DWRITE_TEXT_ALIGNMENT align, bool singleLine) {
    IDWriteTextFormat* f = nullptr;
    dwrite_->CreateTextFormat(fontFamily_.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f);
    if (f) {
        f->SetTextAlignment(align);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (singleLine) {
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            IDWriteInlineObject* ellipsis = nullptr;
            dwrite_->CreateEllipsisTrimmingSign(f, &ellipsis);
            DWRITE_TRIMMING trim = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            f->SetTrimming(&trim, ellipsis);
            release(ellipsis);
        }
    }
    formats_.push_back(f);
    return f;
}

// Direct3D 11 draws the 3D room; Direct2D draws the interface on top, into the same frame.
bool Launcher::createDeviceResources() {
    if (target_) return true;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;  // needed for Direct2D
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3,
                                   D3D11_SDK_VERSION, &device_, nullptr, &context_);
    if (FAILED(hr))  // no usable GPU: fall back to Windows' software renderer
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 3,
                               D3D11_SDK_VERSION, &device_, nullptr, &context_);
    if (FAILED(hr)) return false;

    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory* factory = nullptr;
    bool ok = SUCCEEDED(device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice))) &&
              SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) &&
              SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory)));
    if (ok) {
        DXGI_SWAP_CHAIN_DESC sd = {};
        sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = hwnd_;
        sd.Windowed = TRUE;
        sd.BufferCount = 2;
        sd.SwapEffect = static_cast<DXGI_SWAP_EFFECT>(4);  // DXGI_SWAP_EFFECT_FLIP_DISCARD (Windows 10+)
        if (FAILED(factory->CreateSwapChain(device_, &sd, &swap_))) {
            sd.BufferCount = 1;
            sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;  // older Windows
            ok = SUCCEEDED(factory->CreateSwapChain(device_, &sd, &swap_));
        }
        if (ok) factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    }
    ok = ok && SUCCEEDED(d2d_->CreateDevice(dxgiDevice, &d2dDevice_)) &&
         SUCCEEDED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &target_)) &&
         SUCCEEDED(target_->CreateSolidColorBrush(D2D1::ColorF(kInk), &brush_));
    release(factory);
    release(adapter);
    release(dxgiDevice);
    if (!ok) {
        releaseDeviceResources();
        return false;
    }
    target_->SetDpi(float(dpi_), float(dpi_));

    UINT quality = 0;
    msaa_ = (SUCCEEDED(device_->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, 4, &quality)) && quality) ? 4 : 1;
    sceneReady_ = scene_.init(device_);
    return createSizeResources();
}

bool Launcher::createSizeResources() {
    if (backBuffer_) return true;
    if (FAILED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer_)))) return false;

    D3D11_TEXTURE2D_DESC bb;
    backBuffer_->GetDesc(&bb);
    width_ = bb.Width;
    height_ = bb.Height;

    // Direct2D draws into the back buffer.
    IDXGISurface* surface = nullptr;
    if (FAILED(backBuffer_->QueryInterface(__uuidof(IDXGISurface), reinterpret_cast<void**>(&surface)))) return false;
    auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                         float(dpi_), float(dpi_));
    HRESULT hr = target_->CreateBitmapFromDxgiSurface(surface, &props, &targetBitmap_);
    release(surface);
    if (FAILED(hr)) return false;
    target_->SetTarget(targetBitmap_);

    // The 3D room renders into a multisampled image, then gets resolved into the back buffer.
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = width_;
    td.Height = height_;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = msaa_;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &sceneColor_))) return false;
    if (FAILED(device_->CreateRenderTargetView(sceneColor_, nullptr, &sceneRtv_))) return false;
    td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D* depth = nullptr;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &depth))) return false;
    hr = device_->CreateDepthStencilView(depth, nullptr, &sceneDsv_);
    release(depth);
    return SUCCEEDED(hr);
}

void Launcher::releaseSizeResources() {
    if (target_) target_->SetTarget(nullptr);
    release(targetBitmap_);
    release(sceneRtv_);
    release(sceneDsv_);
    release(sceneColor_);
    release(backBuffer_);
    if (context_) {
        context_->ClearState();  // drop every reference to the old back buffer before resizing
        context_->Flush();
    }
}

void Launcher::releaseDeviceResources() {
    releaseSizeResources();
    scene_.release();
    sceneReady_ = false;
    release(brush_);
    release(target_);
    release(d2dDevice_);
    release(swap_);
    release(context_);
    release(device_);
}

void Launcher::shutdown() {
    vr_.stop();
    mocap_.stop();
    joycons_.stop();
    saveSettings();  // keeps a laser angle set from the Joy-Cons
    // An adb command may still be running; let it finish on its own while the app exits.
    if (worker_.joinable()) worker_.detach();
    releaseDeviceResources();
    for (auto*& f : formats_) release(f);
    release(round_);
    release(dwrite_);
    release(d2d_);
}

void Launcher::resize(UINT width, UINT height) {
    if (swap_ && width && height) {
        releaseSizeResources();
        if (FAILED(swap_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) releaseDeviceResources();
    }
    invalidate();
}

void Launcher::setDpi(UINT dpi) {
    dpi_ = dpi ? dpi : 96;
    if (target_) target_->SetDpi(float(dpi_), float(dpi_));
    if (targetBitmap_) releaseSizeResources();  // recreated at the new DPI
    invalidate();
}

bool Launcher::animating() const {
    if (page_ == PageImport) {
        // The progress bar moves while copying.
        std::lock_guard<std::mutex> lock(impMutex_);
        if (imp_.state == ImpDownloading || imp_.state == ImpImporting) return true;
    }
    if (page_ == PageVr && (vr_.running() || mocap_.running())) return true;  // the live views
    if (page_ == PagePoses) return true;
    if (page_ == PagePlay) {
        std::lock_guard<std::mutex> lock(impMutex_);
        if (busy_) return true;
    }
    return roomVisible() && (std::fabs(lookX_ - lookTargetX_) > 0.0005f || std::fabs(lookY_ - lookTargetY_) > 0.0005f);
}

void Launcher::invalidateFromWorker() {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(impMutex_);
        std::swap(changed, imp_.libraryChanged);
    }
    if (changed) refreshLibrary();  // show the imported game straight away
    invalidate();
}

// ---------------------------------------------------------------------------
// Drawing

void Launcher::fill(const D2D1_RECT_F& r, UINT32 rgb, float radius, float alpha) {
    // Over the 3D room, the dark interface colors become see-through.
    if (roomVisible() && (rgb == kBg || rgb == kSidebar || rgb == kPanel || rgb == kPanelHover))
        alpha *= rgb == kSidebar ? 0.80f : 0.82f;
    brush_->SetColor(D2D1::ColorF(rgb, alpha));
    if (radius > 0)
        target_->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush_);
    else
        target_->FillRectangle(r, brush_);
}

void Launcher::text(const std::wstring& s, const D2D1_RECT_F& r, IDWriteTextFormat* fmt, UINT32 rgb) {
    brush_->SetColor(D2D1::ColorF(rgb));
    target_->DrawText(s.c_str(), UINT32(s.size()), fmt, r, brush_, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Launcher::drawRoom() {
    // Ease the camera toward where the mouse points.
    ULONGLONG now = GetTickCount64();
    float dt = lastFrame_ ? std::min(0.1f, (now - lastFrame_) / 1000.0f) : 0.0f;
    lastFrame_ = now;
    float k = 1.0f - std::exp(-dt * 3.0f);
    lookX_ += (lookTargetX_ - lookX_) * k;
    lookY_ += (lookTargetY_ - lookY_) * k;

    D3D11_VIEWPORT vp = {0, 0, float(width_), float(height_), 0, 1};
    const float clear[4] = {0.05f, 0.03f, 0.03f, 1};
    context_->RSSetViewports(1, &vp);
    context_->OMSetRenderTargets(1, &sceneRtv_, sceneDsv_);
    context_->ClearRenderTargetView(sceneRtv_, clear);
    context_->ClearDepthStencilView(sceneDsv_, D3D11_CLEAR_DEPTH, 1.0f, 0);
    scene_.draw(context_, float(width_) / float(std::max(1u, height_)), lookX_, lookY_);
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    if (msaa_ > 1)
        context_->ResolveSubresource(backBuffer_, 0, sceneColor_, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
    else
        context_->CopyResource(backBuffer_, sceneColor_);
}

void Launcher::paint() {
    if (!createDeviceResources() || !createSizeResources()) return;

    if (pose_.open && page_ != PagePoses) closePoses();
    hits_.clear();
    if (roomVisible()) drawRoom();

    D2D1_SIZE_F size = target_->GetSize();
    const float w = size.width, h = size.height;

    target_->BeginDraw();
    target_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (!roomVisible()) target_->Clear(D2D1::ColorF(kBg));
    else {
        // A soft dark band behind the title, so it reads on top of the bright sky.
        D2D1_GRADIENT_STOP stops[] = {{0.0f, D2D1::ColorF(kBg, 0.55f)}, {1.0f, D2D1::ColorF(kBg, 0.0f)}};
        ID2D1GradientStopCollection* coll = nullptr;
        ID2D1LinearGradientBrush* scrim = nullptr;
        if (SUCCEEDED(target_->CreateGradientStopCollection(stops, 2, &coll)) &&
            SUCCEEDED(target_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 170)), coll, &scrim)))
            target_->FillRectangle(rect(kSidebarW, 0, w, 170), scrim);
        release(scrim);
        release(coll);
    }

    const float x0 = kSidebarW + kPad;
    const float contentW = std::max(0.0f, w - x0 - kPad);
    target_->PushAxisAlignedClip(rect(kSidebarW, 0, w, h), D2D1_ANTIALIAS_MODE_ALIASED);
    if (page_ == PageLibrary) drawLibrary(x0, contentW, h);
    else if (page_ == PageStore) drawStore(x0, contentW, h);
    else if (page_ == PageImport) drawImport(x0, contentW, h);
    else if (page_ == PagePlay) drawPlay(x0, contentW, h);
    else if (page_ == PageVr) drawVr(x0, contentW, h);
    else if (page_ == PagePoses) drawPoses(x0, contentW, h);
    else drawSettings(x0, contentW, h);
    target_->PopAxisAlignedClip();

    drawSidebar(h);
    drawToast(w, h);

    HRESULT hr = target_->EndDraw();
    if (SUCCEEDED(hr)) hr = swap_->Present(1, 0);
    if (hr == HRESULT(D2DERR_RECREATE_TARGET) || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        releaseDeviceResources();
        invalidate();
    }
}


void Launcher::drawSidebar(float h) {
    fill(rect(0, 0, kSidebarW, h), kSidebar);

    // Logo: two offset squares, for the parallax effect.
    fill(rect(24, 30, 46, 52), kTeal, 5);
    fill(rect(32, 22, 54, 44), kCoral, 5, 0.85f);
    text(L"Parallax", rect(66, 20, kSidebarW - 12, 56), fLogo_, kInk);

    struct Nav { const wchar_t* label; Page page; int id; };
    const Nav items[] = {
        {L"Library", PageLibrary, IdNavLibrary},
        {L"Store", PageStore, IdNavStore},
        {L"Virtual headset", PageVr, IdNavVr},
        {L"Settings", PageSettings, IdNavSettings},
    };
    float y = 96;
    for (const auto& item : items) {
        D2D1_RECT_F r = rect(12, y, kSidebarW - 12, y + 44);
        bool selected = page_ == item.page || ((page_ == PageImport || page_ == PagePlay) && item.page == PageLibrary) ||
                        (page_ == PagePoses && item.page == PageVr);
        if (selected) fill(r, kPanel, 10);
        else if (hover_ == item.id) fill(r, kPanel, 10, 0.6f);
        if (selected) fill(rect(r.left + 14, r.top + 17, r.left + 24, r.top + 27), kTeal, 5);
        text(item.label, rect(r.left + 38, r.top, r.right - 12, r.bottom),
             selected ? fBodyStrong_ : fBody_, selected ? kInk : kMuted);
        addHit(r, item.id);
        y += 52;
    }

    // Restart (reloads everything) and Update (from the Downloads folder).
    {
        const D2D1_RECT_F rs = rect(16, h - 92, 120, h - 58), up = rect(128, h - 92, kSidebarW - 16, h - 58);
        fill(rs, hover_ == IdRestart ? kPanelHover : kPanel, 10);
        fill(up, hover_ == IdUpdate ? kPanelHover : kPanel, 10);
        text(L"Restart", rs, fBodyCenter_, kInk);
        text(L"Update", up, fBodyCenter_, kInk);
        addHit(rs, IdRestart);
        addHit(up, IdUpdate);
    }
    text(std::wstring(kVersion) + L"  ·  Desktop mode", rect(24, h - 48, kSidebarW - 12, h - 20),
         fSmall_, kMuted);
}

void Launcher::drawLibrary(float x0, float w, float h) {
    const float top = -scroll_;

    text(L"Library", rect(x0, top + 28, x0 + w - 140, top + 76), fTitle_, kInk);
    text(clockText(), rect(x0 + w - 140, top + 28, x0 + w, top + 76), fBodyRight_, kMuted);

    std::wstring count = apps_.size() == 1 ? L"1 app" : std::to_wstring(apps_.size()) + L" apps";
    text(count + L"  ·  drag .apk files onto this window to add them",
         rect(x0, top + 76, x0 + w - 190, top + 108), fBody_, kMuted);

    D2D1_RECT_F folder = rect(x0 + w - 170, top + 74, x0 + w, top + 110);
    fill(folder, hover_ == IdOpenFolder ? kPanelHover : kPanel, 18);
    text(L"Open apps folder", folder, fBodyCenter_, kInk);
    addHit(folder, IdOpenFolder);

    // Tile grid: "Add APK" and "Import from Quest" first, then the apps.
    const int cols = std::max(1, int((w + kGap) / (kTileW + kGap)));
    const int kFixedTiles = 2;
    const int total = int(apps_.size()) + kFixedTiles;
    for (int i = 0; i < total; ++i) {
        float tx = x0 + (i % cols) * (kTileW + kGap);
        float ty = top + kGridTop + (i / cols) * (kTileH + kGap);
        D2D1_RECT_F r = rect(tx, ty, tx + kTileW, ty + kTileH);
        if (r.bottom < 0 || r.top > h) continue;

        if (i == 0) {
            bool hot = hover_ == IdAddApk;
            fill(r, hot ? kPanelHover : kPanel, 14);
            brush_->SetColor(D2D1::ColorF(hot ? kTeal : kMuted));
            target_->DrawRoundedRectangle(
                D2D1::RoundedRect(rect(r.left + 1, r.top + 1, r.right - 1, r.bottom - 1), 13, 13),
                brush_, 1.5f);
            text(L"+", rect(r.left, r.top + 18, r.right, r.top + 100), fPlus_, hot ? kTeal : kInk);
            text(L"Add APK", rect(r.left, r.top + 104, r.right, r.top + 134), fBodyCenter_, kInk);
            addHit(r, IdAddApk);
            continue;
        }
        if (i == 1) {
            bool hot = hover_ == IdImportTile;
            fill(r, hot ? kPanelHover : kPanel, 14);
            brush_->SetColor(D2D1::ColorF(hot ? kCoral : kMuted));
            target_->DrawRoundedRectangle(
                D2D1::RoundedRect(rect(r.left + 1, r.top + 1, r.right - 1, r.bottom - 1), 13, 13),
                brush_, 1.5f);
            // A small headset: visor with two lenses and a strap.
            const float cx = (r.left + r.right) / 2, cy = r.top + 60;
            const UINT32 c = hot ? kCoral : kInk;
            brush_->SetColor(D2D1::ColorF(c));
            target_->DrawRoundedRectangle(D2D1::RoundedRect(rect(cx - 34, cy - 18, cx + 34, cy + 18), 12, 12),
                                          brush_, 3);
            target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 14, cy), 7, 7), brush_);
            target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 14, cy), 7, 7), brush_);
            target_->DrawLine(D2D1::Point2F(cx - 34, cy - 4), D2D1::Point2F(cx - 46, cy - 10), brush_, 3);
            target_->DrawLine(D2D1::Point2F(cx + 34, cy - 4), D2D1::Point2F(cx + 46, cy - 10), brush_, 3);
            text(L"Import from Quest", rect(r.left, r.top + 104, r.right, r.top + 134), fBodyCenter_, kInk);
            addHit(r, IdImportTile);
            continue;
        }

        const ApkEntry& app = apps_[i - kFixedTiles];
        const int id = IdApp + (i - kFixedTiles);
        const bool hot = hover_ == id;
        fill(r, hot ? kPanelHover : kPanel, 14);
        D2D1_RECT_F art = rect(r.left + 8, r.top + 8, r.right - 8, r.bottom - 58);
        fill(art, colorFor(app.name), 9, hot ? 1.0f : 0.9f);
        std::wstring letter = app.name.empty() ? L"?" : app.name.substr(0, 1);
        CharUpperBuffW(&letter[0], 1);
        text(letter, art, fLetter_, 0xFFFFFF);
        text(app.name, rect(r.left + 14, r.bottom - 54, r.right - 14, r.bottom - 30), fBodyStrong_, kInk);
        text(formatSize(app.bytes), rect(r.left + 14, r.bottom - 32, r.right - 14, r.bottom - 10),
             fSmall_, kMuted);
        addHit(r, id);
    }

    const int rows = (total + cols - 1) / cols;
    float bottom = kGridTop + rows * (kTileH + kGap);
    if (apps_.empty()) {
        text(L"No apps yet. Add an APK you own (click Add APK, or drag the file onto this window), "
             L"or copy games from your headset with Import from Quest. "
             L"Click a game to run it in Android.",
             rect(x0, top + bottom + 4, x0 + std::min(w, 560.0f), top + bottom + 60), fSmallWrap_, kMuted);
        bottom += 70;
    }
    maxScroll_ = std::max(0.0f, bottom + kPad - h);
}

void Launcher::drawStore(float x0, float w, float h) {
    const float top = -scroll_;
    text(L"Store", rect(x0, top + 28, x0 + w - 140, top + 76), fTitle_, kInk);
    text(clockText(), rect(x0 + w - 140, top + 28, x0 + w, top + 76), fBodyRight_, kMuted);
    text(L"Get games the official way. Each one opens in your web browser.",
         rect(x0, top + 76, x0 + w, top + 108), fBody_, kMuted);

    const int cols = w >= 760 ? 2 : 1;
    const float cardW = (w - (cols - 1) * kGap) / cols, cardH = 196;
    for (int i = 0; i < kStoreCount; ++i) {
        const StoreLink& st = kStores[i];
        const int id = IdStore + i;
        const bool hot = hover_ == id;
        float cx = x0 + (i % cols) * (cardW + kGap);
        float cy = top + kGridTop + (i / cols) * (cardH + kGap);
        D2D1_RECT_F r = rect(cx, cy, cx + cardW, cy + cardH);
        fill(r, hot ? kPanelHover : kPanel, 14);
        fill(rect(r.left + 20, r.top + 24, r.left + 34, r.top + 38), st.color, 4);
        text(st.name, rect(r.left + 46, r.top + 14, r.right - 20, r.top + 48), fHeading_, kInk);
        text(st.about, rect(r.left + 20, r.top + 52, r.right - 20, r.top + 100), fSmallWrap_, kMuted);
        text(st.withParallax, rect(r.left + 20, r.top + 100, r.right - 20, r.top + 140), fSmallWrap_, kTeal);
        D2D1_RECT_F b = rect(r.right - 196, r.bottom - 52, r.right - 16, r.bottom - 16);
        fill(b, hot ? kTeal : kBg, 18);
        text(L"Open in browser", b, fBodyCenter_, hot ? 0x0E1116 : kInk);
        addHit(r, id);
    }

    const int rows = (kStoreCount + cols - 1) / cols;
    float bottom = kGridTop + rows * (cardH + kGap);
    D2D1_RECT_F note = rect(x0, top + bottom, x0 + std::min(w, 700.0f), top + bottom + 48);
    fill(note, kPanel, 12);
    text(L"Parallax never downloads games from stores. Get them officially, then add the APKs you own "
         L"to your Library.",
         rect(note.left + 16, note.top, note.right - 16, note.bottom), fSmallWrap_, kMuted);
    maxScroll_ = std::max(0.0f, bottom + 48 + kPad - h);
}

void Launcher::drawSettings(float x0, float w, float h) {
    (void)h;
    text(L"Settings", rect(x0, 28, x0 + w - 140, 76), fTitle_, kInk);
    text(clockText(), rect(x0 + w - 140, 28, x0 + w, 76), fBodyRight_, kMuted);

    struct Row { int id; const wchar_t* label; std::wstring detail; std::wstring value; };
    const Row rows[] = {
        {IdSetPassthrough, L"Passthrough background",
         L"Games that ask to see your real room get this color instead.",
         kPassthroughColors[passthroughColor_].name},
        {IdSetRoom, L"3D background",
         L"A pre-baked sunset room. Turn it off on very slow PCs.",
         room3d_ ? (sceneReady_ ? L"On" : L"Unavailable") : L"Off"},
        {IdSetControls, L"Controls",
         L"Keyboard and mouse stand in for the headset and controllers.",
         L"Keyboard and mouse"},
        {IdSetFolder, L"Apps folder", library::appsFolder(), L"Open folder"},
        {IdSetAbout, L"About",
         std::wstring(L"Parallax ") + kVersion + L". Apps run in Android; VR apps need the VR layer (coming next).",
         L"Source on GitHub"},
    };

    float y = 104;
    for (const auto& row : rows) {
        D2D1_RECT_F r = rect(x0, y, x0 + w, y + 76);
        fill(r, kPanel, 12);
        const float btnW = 210;
        text(row.label, rect(r.left + 20, r.top + 12, r.right - btnW - 40, r.top + 40), fBodyStrong_, kInk);
        text(row.detail, rect(r.left + 20, r.top + 38, r.right - btnW - 40, r.top + 64), fSmall_, kMuted);

        D2D1_RECT_F b = rect(r.right - btnW - 16, r.top + 18, r.right - 16, r.bottom - 18);
        fill(b, hover_ == row.id ? kPanelHover : kBg, 20);
        if (row.id == IdSetPassthrough) {
            D2D1_RECT_F sw = rect(b.left + 14, b.top + 11, b.left + 32, b.top + 29);
            fill(sw, kPassthroughColors[passthroughColor_].rgb, 4);
            brush_->SetColor(D2D1::ColorF(kMuted));
            target_->DrawRoundedRectangle(D2D1::RoundedRect(sw, 4, 4), brush_, 1);
            text(row.value, rect(b.left + 40, b.top, b.right - 12, b.bottom), fBody_, kInk);
        } else {
            text(row.value, b, fBodyCenter_, kInk);
        }
        addHit(b, row.id);
        y += 88;
    }
    maxScroll_ = 0;
}

void Launcher::drawToast(float w, float h) {
    if (toast_.empty()) return;
    const float tw = std::min(560.0f, w - kSidebarW - 2 * kPad);
    const float cx = kSidebarW + (w - kSidebarW) / 2;
    D2D1_RECT_F r = rect(cx - tw / 2, h - 84, cx + tw / 2, h - 36);
    fill(r, kPanelHover, 12);
    fill(rect(r.left, r.top, r.left + 6, r.bottom), kTeal, 0);
    text(toast_, rect(r.left + 22, r.top, r.right - 16, r.bottom), fBody_, kInk);
}

// ---------------------------------------------------------------------------
// Input

int Launcher::hitTest(float x, float y) const {
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
        if (inside(it->rect, x, y)) return it->id;
    return IdNone;
}

void Launcher::mouseMove(int x, int y) {
    if (width_ && height_) {
        lookTargetX_ = std::clamp(2.0f * x / float(width_) - 1.0f, -1.0f, 1.0f);
        lookTargetY_ = std::clamp(1.0f - 2.0f * y / float(height_), -1.0f, 1.0f);
    }
    int id = hitTest(toDip(x), toDip(y));
    if (id != hover_) {
        hover_ = id;
        invalidate();
    }
}

void Launcher::mouseLeave() {
    lookTargetX_ = lookTargetY_ = 0;
    if (hover_ != IdNone) {
        hover_ = IdNone;
        invalidate();
    }
}

void Launcher::click(int x, int y, bool rightButton) {
    int id = hitTest(toDip(x), toDip(y));
    if (id != IdNone) onCommand(id, rightButton);
}

void Launcher::wheel(int delta) {
    scroll_ = std::clamp(scroll_ - delta * 60.0f / WHEEL_DELTA, 0.0f, maxScroll_);
    invalidate();
}

void Launcher::onCommand(int id, bool rightButton) {
    if (id == IdNavLibrary || id == IdNavStore || id == IdNavVr || id == IdNavSettings || id == IdRestart || id == IdUpdate) leavePoses();
    if (id >= IdApp) {
        size_t index = size_t(id - IdApp);
        if (index >= apps_.size()) return;
        const ApkEntry app = apps_[index];
        if (rightButton) {
            std::wstring q = L"Remove " + app.name + L" from your library?\n\n"
                             L"This deletes the copy in the Parallax apps folder.";
            if (MessageBoxW(hwnd_, q.c_str(), L"Parallax", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                if (library::removeApk(app)) showToast(L"Removed " + app.name + L".");
                else showToast(L"Couldn't remove " + app.name + L".");
                refreshLibrary();
            }
        } else {
            startPlay(index);
        }
        return;
    }

    if (id >= IdImportPkg && id < IdApp) {
        startImport(size_t(id - IdImportPkg));
        return;
    }

    if ((id >= IdPoses && id <= IdTestTunnel) || (id >= IdPoseStep && id <= int(IdPoseStep) + int(PoseMap::kPoses))) {
        poseCommand(id);
        invalidate();
        return;
    }

    if (id >= IdStore && id < IdStore + kStoreCount) {
        const StoreLink& st = kStores[id - IdStore];
        ShellExecuteW(hwnd_, L"open", st.url, nullptr, nullptr, SW_SHOWNORMAL);
        showToast(std::wstring(L"Opened ") + st.name + L" in your browser.");
        return;
    }

    switch (id) {
    case IdNavLibrary:
        page_ = PageLibrary;
        scroll_ = 0;
        break;
    case IdNavStore:
        page_ = PageStore;
        scroll_ = 0;
        break;
    case IdNavVr:
        page_ = PageVr;
        scroll_ = 0;
        refreshVrStatus();
        break;
    case IdVrDriver: {
        std::wstring error;
        if (!vrHaveSteamVr_) {
            ShellExecuteW(hwnd_, L"open", L"steam://install/250820", nullptr, nullptr, SW_SHOWNORMAL);
            showToast(L"Opening SteamVR in Steam...");
        } else if (!vrInstalled_ || vrOutdated_) {
            if (vrOutdated_ && vrsetup::steamVrRunning())
                MessageBoxW(hwnd_, L"Close SteamVR first, then click Update driver again.", L"Parallax",
                            MB_OK | MB_ICONINFORMATION);
            else if (vrsetup::install(error))
                showToast(vrsetup::steamVrRunning() ? L"Driver installed. Restart SteamVR to use it."
                                                    : L"Driver installed.");
            else MessageBoxW(hwnd_, error.c_str(), L"Parallax", MB_OK | MB_ICONWARNING);
        } else if (MessageBoxW(hwnd_, L"Remove the virtual headset driver from SteamVR?", L"Parallax",
                               MB_YESNO | MB_ICONQUESTION) == IDYES) {
            if (vrsetup::uninstall(error)) showToast(L"Driver removed.");
            else MessageBoxW(hwnd_, error.c_str(), L"Parallax", MB_OK | MB_ICONWARNING);
        }
        refreshVrStatus();
        break;
    }
    case IdVrToggle:
        if (vr_.running()) vr_.stop();
        else if (!vr_.start(hwnd_)) showToast(L"Couldn't start the controls.");
        break;
    case IdVrLook:
        vrLook_ = (vrLook_ + 1) % kVrSpeedCount;
        vr_.setLookSpeed(kVrSpeeds[vrLook_]);
        saveSettings();
        break;
    case IdVrReach:
        vrReach_ = (vrReach_ + 1) % kVrSpeedCount;
        vr_.setReach(kVrSpeeds[vrReach_]);
        saveSettings();
        break;
    case IdCamToggle:
        if (mocap_.running()) {
            mocap_.stop();
        } else {
            cameraNames_ = Mocap::cameras();
            camerasListed_ = true;
            if (cameraNames_.empty()) showToast(L"No webcam found.");
            else if (!mocap_.start(mocapCamera_)) showToast(mocap_.status());
        }
        break;
    case IdCamPick:
        cameraNames_ = Mocap::cameras();
        camerasListed_ = true;
        if (!cameraNames_.empty()) {
            mocapCamera_ = (mocapCamera_ + 1) % int(cameraNames_.size());
            if (mocap_.running()) mocap_.start(mocapCamera_);
            saveSettings();
        }
        break;
    case IdCamFlip:
        mocapFlip_ = !mocapFlip_;
        mocap_.setFlip(mocapFlip_);
        saveSettings();
        break;
    case IdJoyAim: {
        int a = vr_.joyAim() + 10;
        a = a - ((a % 10) + 10) % 10;  // step in tens
        vr_.setJoyAim(a > VrControl::kJoyAimMax ? VrControl::kJoyAimMin : a);
        saveSettings();
        break;
    }
    case IdQuickStart:
        if (quickState_) {
            quickState_ = 0;
            showToast(L"Stopped looking for controllers.");
        } else {
            quickStart();
        }
        break;
    case IdMicOverlay:
        micOverlay_ = !micOverlay_;
        saveSettings();
        break;
    case IdGorilla:
        gorillaSetting_ = (gorillaSetting_ + 1) % 3;
        updateGorillaMode();
        saveSettings();
        break;
    case IdRestart:
        if (!quick::restart(hwnd_)) showToast(L"Couldn't restart Parallax.");
        break;
    case IdUpdate:
        checkForUpdate();
        break;
    case IdJoyKind: {
        // A small drop-down: which motion controllers to use.
        HMENU m = CreatePopupMenu();
        const int k = joycons_.kind();
        AppendMenuW(m, MF_STRING | (k == JoyCons::kKindJoyCon ? MF_CHECKED : 0), 1, L"Joy-Cons (Nintendo Switch)");
        AppendMenuW(m, MF_STRING | (k == JoyCons::kKindPs4 ? MF_CHECKED : 0), 2, L"PS4 controllers (DualShock 4)");
        POINT pt;
        GetCursorPos(&pt);
        const int pick = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        if (pick == 1 || pick == 2) {
            joycons_.setKind(pick == 2 ? JoyCons::kKindPs4 : JoyCons::kKindJoyCon);
            saveSettings();
            showToast(pick == 2 ? L"Using PS4 controllers. Connect them by USB or Bluetooth."
                                : L"Using Joy-Cons.");
        }
        break;
    }
    case IdJoySettings:
        joySet_.laserAngle = vr_.joyAim();  // SR / SL may have changed it
        joySet_.armDrop = vr_.armDrop();     // and the D-pad this
        if (editJoySettings(hwnd_, joySet_)) {
            applyJoySettings();
            saveSettings();
            showToast(L"Controller settings saved.");
        }
        break;
    case IdJoyRecord:
        toggleRecording();
        break;
    case IdJoyRecenter:
        vr_.recenter();
        showToast(L"Recentred. Point both controllers forward when you press it.");
        break;
    case IdCamSharp:
        mocapSharp_ = !mocapSharp_;
        mocap_.setSharp(mocapSharp_);
        if (mocap_.running()) mocap_.start(mocapCamera_);  // exposure is set when the camera starts
        saveSettings();
        break;
    case IdCamGain:
        mocapGain_ = (mocapGain_ + 1) % kMocapGainCount;
        vr_.setMocapGain(kMocapGains[mocapGain_]);
        saveSettings();
        break;
    case IdVrDrop:
        vrDrop_ = (vrDrop_ + 1) % kVrDropCount;
        vr_.setHandDrop(kVrDrops[vrDrop_]);
        saveSettings();
        break;
    case IdVrAim:
        vrAim_ = (vrAim_ + 1) % kVrAimCount;
        vr_.setAimTilt(kVrAimTilts[vrAim_] * 3.14159265f / 180.0f);
        saveSettings();
        break;
    case IdNavSettings:
        page_ = PageSettings;
        scroll_ = 0;
        break;
    case IdAddApk:
        addApkWithDialog();
        break;
    case IdImportTile:
        openImport();
        break;
    case IdImportRefresh:
        startImportCheck();
        break;
    case IdImportHelp:
        ShellExecuteW(hwnd_, L"open", kDevModeHelpUrl, nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case IdPlayBack:
        page_ = PageLibrary;
        scroll_ = 0;
        break;
    case IdPlayStop:
        runWorker(&Launcher::jobStop, 0);
        break;
    case IdPlayAction: {
        PlayStatus st = playSnapshot();
        if (st.busy) break;
        if (st.state == PlayNeedSetup) startSetup();
        else runWorker(&Launcher::jobPlay, 0);  // try again / open again
        break;
    }
    case IdImportAction: {
        ImportStatus st = importSnapshot();
        if (st.busy) break;
        if (st.state == ImpNeedTools) startToolsDownload();
        else if (st.state == ImpDone) {
            page_ = PageLibrary;
            scroll_ = 0;
        } else startImportCheck();
        break;
    }
    case IdOpenFolder:
    case IdSetFolder:
        ShellExecuteW(hwnd_, L"open", library::appsFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case IdSetPassthrough:
        passthroughColor_ = (passthroughColor_ + 1) % kPassthroughCount;
        saveSettings();
        break;
    case IdSetRoom:
        room3d_ = !room3d_;
        if (room3d_ && !sceneReady_) showToast(L"The 3D background couldn't start on this PC.");
        saveSettings();
        break;
    case IdSetControls:
        showToast(L"Keyboard and mouse is the only option for now.");
        break;
    case IdSetAbout:
        ShellExecuteW(hwnd_, L"open", kRepoUrl, nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    invalidate();
}

void Launcher::addApkWithDialog() {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Android apps (*.apk)\0*.apk\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Add an APK you own";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    std::wstring error;
    if (library::addApk(file, error)) showToast(L"Added to your library.");
    else showToast(error);
    refreshLibrary();
}

void Launcher::dropFiles(HDROP drop) {
    UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    int added = 0;
    std::wstring lastError;
    for (UINT i = 0; i < count; ++i) {
        wchar_t path[MAX_PATH];
        if (!DragQueryFileW(drop, i, path, MAX_PATH)) continue;
        std::wstring error;
        if (library::addApk(path, error)) ++added;
        else lastError = error;
    }
    DragFinish(drop);

    page_ = PageLibrary;
    if (added > 0) showToast(added == 1 ? L"Added 1 app." : L"Added " + std::to_wstring(added) + L" apps.");
    else if (!lastError.empty()) showToast(lastError);
    refreshLibrary();
}

void Launcher::refreshLibrary() {
    apps_ = library::scan();
    if (hover_ >= IdApp) hover_ = IdNone;
    invalidate();
}

void Launcher::showToast(const std::wstring& message) {
    toast_ = message;
    toastUntil_ = GetTickCount64() + 3500;
    invalidate();
}

namespace {
struct RecordStep { const wchar_t* text; ULONGLONG ms; };
constexpr RecordStep kRecordSteps[] = {
    {L"Get ready: hold both Joy-Cons like remotes, elbows bent.", 4000},
    {L"Hold both still.", 4000},
    {L"RIGHT hand: hold ZR and push back, let go and reach forward. Keep going, fast!", 6000},
    {L"LEFT hand: the same with ZL. Fast!", 6000},
    {L"BOTH hands: big fast Gorilla Tag strokes.", 6000},
    {L"Keep your arms still and only twist your wrists.", 5000},
    {L"Punch straight forward and pull back.", 5000},
};
constexpr ULONGLONG kRecordMs = [] {
    ULONGLONG sum = 0;
    for (const RecordStep& s : kRecordSteps) sum += s.ms;
    return sum;
}();
}  // namespace

std::wstring Launcher::recordPrompt() const {
    ULONGLONG at = GetTickCount64() - recordStart_;
    for (const RecordStep& s : kRecordSteps) {
        if (at < s.ms) return std::wstring(s.text) + L"  (" + std::to_wstring((s.ms - at) / 1000 + 1) + L")";
        at -= s.ms;
    }
    return L"Done.";
}

void Launcher::toggleRecording() {
    if (recordStart_) {
        joycons_.stopRecording();
        recordStart_ = 0;
        showToast(L"Recording stopped, nothing saved.");
        return;
    }
    if (!joycons_.state(0).connected && !joycons_.state(1).connected) {
        showToast(L"Connect your Joy-Cons first, then record.");
        return;
    }
    joycons_.startRecording();
    recordStart_ = GetTickCount64();
}

// Saved as text (one report a line, in hex) so it can be shared anywhere.
void Launcher::finishRecording() {
    recordStart_ = 0;
    const std::vector<uint8_t> data = joycons_.stopRecording();
    constexpr size_t kHeader = 8, kEntry = 54;
    std::string out = "Parallax Joy-Con recording 1\nsteps_ms";
    for (const RecordStep& s : kRecordSteps) out += ' ' + std::to_string(s.ms);
    out += '\n';
    static constexpr char kHex[] = "0123456789abcdef";
    for (size_t p = kHeader; p + kEntry <= data.size(); p += kEntry) {
        for (size_t i = 0; i < kEntry; ++i) out += kHex[data[p + i] >> 4], out += kHex[data[p + i] & 15];
        out += '\n';
    }
    PWSTR dl = nullptr;
    std::wstring name = L"joycon-recording.txt";
    bool ok = false;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl))) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t b[64];
        swprintf(b, 64, L"joycon-recording-%02d%02d-%02d%02d%02d.txt", t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        name = b;
        HANDLE f = CreateFileW((std::wstring(dl) + L"\\" + name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD wrote = 0;
            ok = WriteFile(f, out.data(), DWORD(out.size()), &wrote, nullptr) && wrote == out.size();
            CloseHandle(f);
        }
    }
    CoTaskMemFree(dl);
    showToast(ok ? L"Saved in Downloads: " + name : std::wstring(L"Couldn't save the recording in Downloads."));
}

void Launcher::tick() {
    if (!toast_.empty() && GetTickCount64() >= toastUntil_) toast_.clear();
    if (quickState_ && !quickBusy_) quickStep();
    if (recordStart_ && GetTickCount64() >= recordStart_ + kRecordMs) finishRecording();
    if (GetTickCount64() - lastGorillaCheck_ >= 2000) updateGorillaMode();
    if (const bool want = micOverlay_ && vr_.running() && !pose_.open; want != micShown_) {
        mic_.show(want);
        micShown_ = want;
    }
    if (page_ == PageVr) refreshVrStatus();
    // While waiting for a headset, look again every few seconds so plugging it in just works.
    if (page_ == PageImport && GetTickCount64() - lastDevicePoll_ >= 3000) {
        ImportStatus st = importSnapshot();
        if (!st.busy && (st.state == ImpNoDevice || st.state == ImpUnauthorized)) startImportCheck();
    }
    invalidate();  // keeps the clock current
}

// ---------------------------------------------------------------------------
// Quick start, update

namespace {
bool controllersOn(JoyCons& j) {
    for (int h = 0; h < 2; ++h) {
        const JoyCons::State st = j.state(h);
        if (st.connected && GetTickCount64() < st.time + 1500) return true;
    }
    return false;
}
const wchar_t* kindName(int k) { return k == 0 ? L"Joy-Con" : k == 1 ? L"PS4 controller" : L"controller"; }
}  // namespace

void Launcher::quickStart() {
    if (quickBusy_) return;
    refreshVrStatus();
    page_ = PageVr;
    if (!vrHaveSteamVr_) {
        if (MessageBoxW(hwnd_, L"SteamVR isn't installed. It's free on Steam.\n\nOpen Steam to install it?", L"Parallax",
                        MB_YESNO | MB_ICONINFORMATION) == IDYES)
            ShellExecuteW(hwnd_, L"open", L"steam://install/250820", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (!vrInstalled_ || vrOutdated_) {
        std::wstring error;
        if (vrOutdated_ && vrsetup::steamVrRunning()) {
            MessageBoxW(hwnd_, L"The driver needs an update. Close SteamVR, then click Launch & set up again.", L"Parallax",
                        MB_OK | MB_ICONINFORMATION);
            return;
        }
        if (!vrsetup::install(error)) {
            MessageBoxW(hwnd_, error.c_str(), L"Parallax", MB_OK | MB_ICONWARNING);
            return;
        }
        refreshVrStatus();
    }
    if (!vr_.running() && !vr_.start(hwnd_)) {
        showToast(L"Couldn't start the controls.");
        return;
    }
    if (controllersOn(joycons_)) {
        quickLaunch(true);
        return;
    }
    quickState_ = 1;
    quickSince_ = GetTickCount64();
    quickDeadline_ = 0;
    quickAsked_.clear();
    quickSettingsOpened_ = false;
    showToast(L"Looking for your controllers\u2026");
    invalidate();
}

void Launcher::quickLaunch(bool controllers) {
    quickState_ = 0;
    if (!vr_.running()) vr_.start(hwnd_);
    quick::launchSteamVr();
    showToast(controllers ? L"Controllers ready. Starting SteamVR\u2026 (point them forward and press recentre)"
                          : L"Starting SteamVR with the touchpad and keys\u2026");
    invalidate();
}

void Launcher::quickStep() {
    const ULONGLONG now = GetTickCount64();
    if (controllersOn(joycons_)) {
        quickLaunch(true);
        return;
    }
    if (now - quickSince_ < 3000) return;  // give the scanner a moment (it looks every 2 s)
    quickBusy_ = true;  // message boxes below keep the timer running
    if (quickState_ == 2) {
        if (now > quickDeadline_) {
            const int r = MessageBoxW(hwnd_,
                L"Your controller hasn't connected to Parallax yet.\n\n"
                L"Wake it up (PS4: press the PS button; Joy-Con: press any button). If Windows shows it as connected "
                L"but Parallax doesn't, DS4Windows or Steam may be holding it: close DS4Windows, or turn off Steam's "
                L"PlayStation / Switch controller support (Steam > Settings > Controller).\n\n"
                L"Yes: keep waiting\nNo: play with the touchpad only\nCancel: stop",
                L"Parallax", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (r == IDYES) quickDeadline_ = GetTickCount64() + 30000;
            else if (r == IDNO) quickLaunch(false);
            else quickState_ = 0;
        }
        quickBusy_ = false;
        return;
    }
    // Looking: offer each controller-like Bluetooth device once, the chosen kind first.
    auto found = quick::bluetoothControllers();
    std::stable_sort(found.begin(), found.end(), [&](const quick::BtController& a, const quick::BtController& b) {
        return (a.kind == joycons_.kind()) > (b.kind == joycons_.kind());
    });
    for (const auto& c : found) {
        if (std::find(quickAsked_.begin(), quickAsked_.end(), c.name) != quickAsked_.end()) continue;
        quickAsked_.push_back(c.name);
        std::wstring q = L"Found \u201C" + c.name + L"\u201D in Bluetooth (" +
                         (c.connected ? L"connected" : L"paired, not connected right now") + L").\n\nIs this the " +
                         kindName(c.kind) + L" you want to use?";
        if (MessageBoxW(hwnd_, q.c_str(), L"Parallax", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            if (c.kind >= 0 && c.kind != joycons_.kind()) {
                joycons_.setKind(c.kind);
                saveSettings();
            }
            if (!c.connected)
                MessageBoxW(hwnd_, c.kind == 0 ? L"Press any button on the Joy-Con to wake it up. Parallax connects as soon as Windows does."
                                               : L"Press the PS button on the controller to wake it up. Parallax connects as soon as Windows does.",
                            L"Parallax", MB_OK | MB_ICONINFORMATION);
            quickState_ = 2;
            quickDeadline_ = GetTickCount64() + 30000;
        }
        quickBusy_ = false;
        return;  // one question a tick
    }
    if (!quickSettingsOpened_ || now > quickDeadline_) {
        const int r = MessageBoxW(hwnd_,
            quickSettingsOpened_
                ? L"Still no controllers.\n\nYes: keep looking\nNo: play with the touchpad only\nCancel: stop"
                : L"No Joy-Cons or PS4 controllers found.\n\nTurn them on and pair them in Windows Bluetooth settings "
                  L"(Add device > Bluetooth). PS4: hold Share + PS until the light flashes fast. Joy-Con: hold the small "
                  L"button on its side rail until the lights run. A PS4 controller can also just be plugged in by USB.\n\n"
                  L"Yes: open Bluetooth settings (Parallax keeps looking)\nNo: play with the touchpad only\nCancel: stop",
            L"Parallax", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDYES) {
            if (!quickSettingsOpened_) ShellExecuteW(hwnd_, L"open", L"ms-settings:bluetooth", nullptr, nullptr, SW_SHOWNORMAL);
            quickSettingsOpened_ = true;
            quickDeadline_ = GetTickCount64() + 120000;
        } else if (r == IDNO) {
            quickLaunch(false);
        } else {
            quickState_ = 0;
        }
    }
    quickBusy_ = false;
}

void Launcher::updateGorillaMode() {
    lastGorillaCheck_ = GetTickCount64();
    bool running = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        for (BOOL ok = Process32FirstW(snap, &pe); ok && !running; ok = Process32NextW(snap, &pe))
            running = _wcsicmp(pe.szExeFile, L"Gorilla Tag.exe") == 0;
        CloseHandle(snap);
    }
    const bool was = vr_.gorillaMode();
    gorillaRunning_ = running;
    const bool on = pose_.open || gorillaSetting_ == 1 || (gorillaSetting_ == 0 && running);
    vr_.setGorillaMode(on);
    if (on != was && gorillaSetting_ == 0 && !pose_.open)
        showToast(on ? L"Gorilla Tag started: Gorilla Tag mode on."
                     : L"Gorilla Tag closed: Gorilla Tag mode off.");
}

void Launcher::checkForUpdate() {
    quick::Update u;
    std::wstring error;
    if (!quick::findUpdate(u, kVersion, error)) {
        MessageBoxW(hwnd_, error.c_str(), L"Parallax update", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const std::wstring ver = u.version.empty() ? L"an unknown version" : u.version;
    std::wstring q;
    UINT flags = MB_YESNO | MB_ICONQUESTION;
    if (u.newer) {
        q = L"Found Parallax " + ver + L" in your Downloads folder:\n" + u.path + L"\n\nThis copy is " + kVersion +
            L". Install the update and restart?";
    } else {
        q = L"The newest Parallax download is " + ver + L":\n" + u.path + L"\n\nThis copy is already " + kVersion +
            L", so it isn't newer. Install it anyway?";
        flags |= MB_DEFBUTTON2;
    }
    if (MessageBoxW(hwnd_, q.c_str(), L"Parallax update", flags) != IDYES) return;
    saveSettings();
    if (!quick::installUpdate(u, hwnd_, error)) MessageBoxW(hwnd_, error.c_str(), L"Parallax update", MB_OK | MB_ICONWARNING);
}

// ---------------------------------------------------------------------------
// Settings

void Launcher::loadSettings() {
    int v = GetPrivateProfileIntW(L"Passthrough", L"Color", 0, library::settingsFile().c_str());
    passthroughColor_ = (v >= 0 && v < kPassthroughCount) ? v : 0;
    room3d_ = GetPrivateProfileIntW(L"Background", L"Room", 1, library::settingsFile().c_str()) != 0;
    vrLook_ = std::clamp(int(GetPrivateProfileIntW(L"VR", L"Look", 2, library::settingsFile().c_str())), 0,
                         kVrSpeedCount - 1);
    vrReach_ = std::clamp(int(GetPrivateProfileIntW(L"VR", L"Reach", 2, library::settingsFile().c_str())), 0,
                          kVrSpeedCount - 1);
    vr_.setLookSpeed(kVrSpeeds[vrLook_]);
    vr_.setReach(kVrSpeeds[vrReach_]);
    vrAim_ = std::clamp(int(GetPrivateProfileIntW(L"VR", L"Aim", 2, library::settingsFile().c_str())), 0,
                        kVrAimCount - 1);
    vr_.setAimTilt(kVrAimTilts[vrAim_] * 3.14159265f / 180.0f);
    vrDrop_ = std::clamp(int(GetPrivateProfileIntW(L"VR", L"Drop", 2, library::settingsFile().c_str())), 0,
                         kVrDropCount - 1);
    vr_.setHandDrop(kVrDrops[vrDrop_]);
    mocapCamera_ = std::max(0, int(GetPrivateProfileIntW(L"Webcam", L"Camera", 0, library::settingsFile().c_str())));
    mocapGain_ = std::clamp(int(GetPrivateProfileIntW(L"Webcam", L"Gain", 2, library::settingsFile().c_str())), 0,
                            kMocapGainCount - 1);
    vr_.setMocapGain(kMocapGains[mocapGain_]);
    mocapFlip_ = GetPrivateProfileIntW(L"Webcam", L"Flip", 0, library::settingsFile().c_str()) != 0;
    mocap_.setFlip(mocapFlip_);
    mocapSharp_ = GetPrivateProfileIntW(L"Webcam", L"Sharp", 0, library::settingsFile().c_str()) != 0;
    mocap_.setSharp(mocapSharp_);
    vr_.setMocap(&mocap_);
    {
        wchar_t b[1024] = {};
        GetPrivateProfileStringW(L"Webcam", L"Poses", L"", b, 1024, library::settingsFile().c_str());
        std::string saved;
        for (const wchar_t* c = b; *c; ++c) saved += char(*c);  // numbers only
        posesOn_ = poses_.load(saved) && GetPrivateProfileIntW(L"Webcam", L"UsePoses", 1, library::settingsFile().c_str());
        vr_.setPoses(poses_, posesOn_);
    }
    vr_.setJoyAim(int(GetPrivateProfileIntW(L"JoyCon", L"Aim", 20, library::settingsFile().c_str())));
    {
        const std::wstring file = library::settingsFile();
        auto readF = [&](const wchar_t* key, float def) {
            wchar_t b[32] = {};
            GetPrivateProfileStringW(L"JoyCon", key, L"", b, 32, file.c_str());
            wchar_t* end = nullptr;
            const float v = std::wcstof(b, &end);
            return end == b ? def : v;
        };
        joySet_.laserAngle = vr_.joyAim();
        joySet_.deadZone = std::clamp(int(GetPrivateProfileIntW(L"JoyCon", L"StickDeadZone", 20, file.c_str())), 0, 60);
        joySet_.armDrop = std::clamp(readF(L"ArmLowerOffset", 0.35f), 0.0f, 1.0f);
        applyJoySettings();
    }
    turnArms_ = GetPrivateProfileIntW(L"JoyCon", L"TurnArms", 1, library::settingsFile().c_str()) != 0;
    turnGain_ = std::clamp(int(GetPrivateProfileIntW(L"JoyCon", L"TurnGain", 2, library::settingsFile().c_str())), 0, kTurnGainCount - 1);
    {
        const int on = int(GetPrivateProfileIntW(L"JoyCon", L"Layers", 15, library::settingsFile().c_str()));
        layers_ = {(on & 1) != 0, (on & 2) != 0, (on & 4) != 0, (on & 8) != 0};
    }
    vr_.setTurnArms(turnArms_, kTurnGains[turnGain_], layers_);
    joycons_.setKind(GetPrivateProfileIntW(L"JoyCon", L"Controller", 0, library::settingsFile().c_str()));
    micOverlay_ = GetPrivateProfileIntW(L"VR", L"MicOverlay", 1, library::settingsFile().c_str()) != 0;
    gorillaSetting_ = std::clamp(int(GetPrivateProfileIntW(L"JoyCon", L"GorillaMode", 0, library::settingsFile().c_str())), 0, 2);
    vr_.setJoyCons(&joycons_);
    joycons_.start();  // looks for paired Joy-Cons every few seconds
}

void Launcher::applyJoySettings() {
    vr_.setJoyAim(joySet_.laserAngle);
    joycons_.setDeadZone(joySet_.deadZone / 100.0f);
    vr_.setArmDrop(joySet_.armDrop);
}

void Launcher::saveSettings() {
    WritePrivateProfileStringW(L"Passthrough", L"Color", std::to_wstring(passthroughColor_).c_str(),
                               library::settingsFile().c_str());
    WritePrivateProfileStringW(L"Background", L"Room", room3d_ ? L"1" : L"0", library::settingsFile().c_str());
    WritePrivateProfileStringW(L"VR", L"Look", std::to_wstring(vrLook_).c_str(), library::settingsFile().c_str());
    WritePrivateProfileStringW(L"VR", L"Reach", std::to_wstring(vrReach_).c_str(), library::settingsFile().c_str());
    WritePrivateProfileStringW(L"VR", L"Aim", std::to_wstring(vrAim_).c_str(), library::settingsFile().c_str());
    WritePrivateProfileStringW(L"VR", L"Drop", std::to_wstring(vrDrop_).c_str(), library::settingsFile().c_str());
    WritePrivateProfileStringW(L"Webcam", L"Camera", std::to_wstring(mocapCamera_).c_str(), library::settingsFile().c_str());
    WritePrivateProfileStringW(L"Webcam", L"Gain", std::to_wstring(mocapGain_).c_str(), library::settingsFile().c_str());
    if (poses_.has(0, PoseMap::Rest)) {
        const std::string saved = poses_.save();
        WritePrivateProfileStringW(L"Webcam", L"Poses", std::wstring(saved.begin(), saved.end()).c_str(), library::settingsFile().c_str());
        WritePrivateProfileStringW(L"Webcam", L"UsePoses", posesOn_ ? L"1" : L"0", library::settingsFile().c_str());
    }
    WritePrivateProfileStringW(L"Webcam", L"Flip", mocapFlip_ ? L"1" : L"0", library::settingsFile().c_str());
    {
        const std::wstring file = library::settingsFile();
        wchar_t b[32];
        // Settings of the removed Joy-Con tracking (and older versions' keys).
        for (const wchar_t* old : {L"AutoCenter", L"CenterTime", L"CenterMax", L"AutoCentreSeconds", L"AutoCentreMaxSpeed",
                                   L"Motion", L"InvertTurn", L"InvertTilt", L"InvertTwist"})
            WritePrivateProfileStringW(L"JoyCon", old, nullptr, file.c_str());
        joySet_.armDrop = vr_.armDrop();  // the D-pad may have changed it
        swprintf(b, 32, L"%g", joySet_.armDrop);
        WritePrivateProfileStringW(L"JoyCon", L"ArmLowerOffset", b, file.c_str());
        WritePrivateProfileStringW(L"JoyCon", L"StickDeadZone", std::to_wstring(joySet_.deadZone).c_str(), file.c_str());
    }
    WritePrivateProfileStringW(L"JoyCon", L"Aim", std::to_wstring(vr_.joyAim()).c_str(), library::settingsFile().c_str());
    WritePrivateProfileStringW(L"JoyCon", L"TurnArms", turnArms_ ? L"1" : L"0", library::settingsFile().c_str());
    WritePrivateProfileStringW(L"JoyCon", L"Layers",
                               std::to_wstring(layers_.reach * 1 + layers_.jump * 2 + layers_.climb * 4 + layers_.power * 8).c_str(),
                               library::settingsFile().c_str());
    WritePrivateProfileStringW(L"JoyCon", L"TurnGain", std::to_wstring(turnGain_).c_str(), library::settingsFile().c_str());
    WritePrivateProfileStringW(L"VR", L"MicOverlay", micOverlay_ ? L"1" : L"0", library::settingsFile().c_str());
    WritePrivateProfileStringW(L"JoyCon", L"GorillaMode", std::to_wstring(gorillaSetting_).c_str(),
                               library::settingsFile().c_str());
    WritePrivateProfileStringW(L"JoyCon", L"Controller", std::to_wstring(joycons_.kind()).c_str(),
                               library::settingsFile().c_str());
    WritePrivateProfileStringW(L"Webcam", L"Sharp", mocapSharp_ ? L"1" : L"0", library::settingsFile().c_str());
}

// ---------------------------------------------------------------------------
// Import from Quest
//
// A worker thread runs adb (see quest.h) and records what it found in imp_. The UI
// thread only reads a copy of it, so drawing never waits on the headset.

void Launcher::setImport(const std::function<void(ImportStatus&)>& change) {
    {
        std::lock_guard<std::mutex> lock(impMutex_);
        change(imp_);
    }
    PostMessageW(hwnd_, kWorkerMessage, 0, 0);
}

Launcher::ImportStatus Launcher::importSnapshot() {
    std::lock_guard<std::mutex> lock(impMutex_);
    ImportStatus copy = imp_;
    copy.busy = busy_;
    return copy;
}

void Launcher::setPlay(const std::function<void(PlayStatus&)>& change) {
    {
        std::lock_guard<std::mutex> lock(impMutex_);
        change(play_);
    }
    PostMessageW(hwnd_, kWorkerMessage, 0, 0);
}

Launcher::PlayStatus Launcher::playSnapshot() {
    std::lock_guard<std::mutex> lock(impMutex_);
    PlayStatus copy = play_;
    copy.busy = busy_;
    return copy;
}

void Launcher::runWorker(void (Launcher::*job)(size_t), size_t arg) {
    {
        std::lock_guard<std::mutex> lock(impMutex_);
        if (busy_) return;
        busy_ = true;
    }
    if (worker_.joinable()) worker_.join();  // the last job has finished (busy was false)
    worker_ = std::thread([this, job, arg] {
        HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        (this->*job)(arg);
        if (SUCCEEDED(co)) CoUninitialize();
        {
            std::lock_guard<std::mutex> lock(impMutex_);
            busy_ = false;
        }
        PostMessageW(hwnd_, kWorkerMessage, 0, 0);
    });
}

void Launcher::openImport() {
    page_ = PageImport;
    scroll_ = 0;
    ImportStatus st = importSnapshot();
    if (!st.busy && st.state != ImpReady) startImportCheck();
}

void Launcher::startImportCheck() {
    lastDevicePoll_ = GetTickCount64();
    runWorker(&Launcher::jobCheck, 0);
}

void Launcher::startToolsDownload() {
    std::wstring q =
        L"To talk to your headset over USB, Parallax needs Android's adb tool.\n\n"
        L"It will download Google's Android SDK Platform-Tools (about 7 MB) from dl.google.com "
        L"into your Parallax folder. By downloading, you agree to the Android SDK terms:\n";
    q += kToolsTermsUrl;
    q += L"\n\nDownload now?";
    if (MessageBoxW(hwnd_, q.c_str(), L"Parallax", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    runWorker(&Launcher::jobDownload, 0);
}

void Launcher::startImport(size_t index) {
    ImportStatus st = importSnapshot();
    if (st.busy || st.state != ImpReady || index >= st.packages.size()) return;
    runWorker(&Launcher::jobImport, index);
}

void Launcher::jobCheck(size_t) {
    // Keep showing the list while refreshing it, rather than flashing "Checking".
    setImport([](ImportStatus& s) {
        if (s.state != ImpReady && s.state != ImpNoDevice && s.state != ImpUnauthorized) {
            s.state = ImpChecking;
            s.message.clear();
        }
    });

    std::wstring adb = quest::findAdb();
    if (adb.empty()) {
        setImport([](ImportStatus& s) { s.state = ImpNeedTools; });
        return;
    }

    std::wstring error;
    auto devices = quest::listDevices(adb, error);
    if (!error.empty()) {
        setImport([&](ImportStatus& s) { s.state = ImpError; s.message = error; });
        return;
    }
    const quest::Device* ready = nullptr;
    bool unauthorized = false;
    for (const auto& d : devices) {
        if (d.state == L"device") { ready = &d; break; }
        if (d.state == L"unauthorized") unauthorized = true;
    }
    if (!ready) {
        setImport([&](ImportStatus& s) {
            s.adb = adb;
            s.state = unauthorized ? ImpUnauthorized : ImpNoDevice;
            s.packages.clear();
        });
        return;
    }

    auto pkgs = quest::listPackages(adb, ready->serial, error);
    quest::Device dev = *ready;
    setImport([&](ImportStatus& s) {
        s.adb = adb;
        s.serial = dev.serial;
        s.model = dev.model.empty() ? L"Headset" : dev.model;
        if (!error.empty()) {
            s.state = ImpError;
            s.message = error;
            return;
        }
        s.state = ImpReady;
        s.packages = pkgs;
    });
}

void Launcher::jobDownload(size_t) {
    setImport([](ImportStatus& s) { s.state = ImpDownloading; s.progress = -1; s.message.clear(); });
    std::wstring error;
    std::wstring adb = quest::downloadTools(
        [this](float p, const std::wstring& m) {
            setImport([&](ImportStatus& s) { s.progress = p; s.message = m; });
        },
        error);
    if (adb.empty()) {
        setImport([&](ImportStatus& s) { s.state = ImpError; s.message = error; });
        return;
    }
    jobCheck(0);
}

void Launcher::jobImport(size_t index) {
    ImportStatus st = importSnapshot();
    if (index >= st.packages.size()) return;
    const quest::Package pkg = st.packages[index];
    setImport([&](ImportStatus& s) {
        s.state = ImpImporting;
        s.progress = -1;
        s.message = L"Starting...";
        s.imported = pkg.name;
    });
    std::wstring error;
    std::wstring name = quest::importPackage(
        st.adb, st.serial, pkg,
        [this](float p, const std::wstring& m) {
            setImport([&](ImportStatus& s) { s.progress = p; s.message = m; });
        },
        error);
    setImport([&](ImportStatus& s) {
        if (name.empty()) {
            s.state = ImpError;
            s.message = error;
        } else {
            s.state = ImpDone;
            s.imported = name;
            s.libraryChanged = true;
        }
    });
}

void Launcher::drawSteps(float x0, float y, float w, const wchar_t* const* steps, int count) {
    for (int i = 0; i < count; ++i) {
        D2D1_RECT_F dot = rect(x0, y + 2, x0 + 26, y + 28);
        fill(dot, kBg, 13);
        text(std::to_wstring(i + 1), dot, fBodyCenter_, kTeal);
        text(steps[i], rect(x0 + 40, y, x0 + w, y + 30), fSmallWrap_, kInk);
        y += 44;
    }
}

void Launcher::drawImport(float x0, float w, float h) {
    const ImportStatus st = importSnapshot();
    const float top = -scroll_;

    text(L"Import from Quest", rect(x0, top + 28, x0 + w - 140, top + 76), fTitle_, kInk);
    text(clockText(), rect(x0 + w - 140, top + 28, x0 + w, top + 76), fBodyRight_, kMuted);
    text(L"Copy games you own from your headset into your Library, over a USB cable.",
         rect(x0, top + 76, x0 + w, top + 108), fBody_, kMuted);

    // Status card: what is happening, and the one thing to do next.
    D2D1_RECT_F card = rect(x0, top + kGridTop - 16, x0 + w, top + kGridTop + 120);
    fill(card, kPanel, 14);
    UINT32 accent = kTeal;
    std::wstring heading, body, action;
    switch (st.state) {
    case ImpChecking:
        heading = L"Looking for your headset...";
        body = L"One moment.";
        break;
    case ImpNeedTools:
        heading = L"One-time setup: Android's USB tool";
        body = L"Parallax uses Google's free adb tool to talk to the headset. It's about 7 MB.";
        action = L"Get it";
        break;
    case ImpDownloading:
        heading = L"Getting Android's USB tool";
        body = st.message;
        break;
    case ImpNoDevice:
        heading = L"No headset found";
        body = L"Plug your Quest into this PC with a USB-C cable and follow the steps below. "
               L"Parallax keeps looking.";
        accent = kCoral;
        break;
    case ImpUnauthorized:
        heading = L"Allow this PC on your headset";
        body = L"Put the headset on. When it asks \"Allow USB debugging?\", tick \"Always allow from this "
               L"computer\" and tap Allow.";
        accent = kCoral;
        break;
    case ImpReady:
        heading = st.model + L" connected";
        body = st.packages.empty() ? L"No games found on the headset. Games from Meta itself can't be copied."
                                   : L"Pick a game to copy into your Library.";
        action = L"Refresh";
        break;
    case ImpImporting:
        heading = L"Copying " + st.imported;
        body = st.message;
        break;
    case ImpDone:
        heading = st.imported + L" is in your Library";
        body = L"Its APK and game data were copied. The game on your headset is untouched.";
        action = L"Go to Library";
        break;
    case ImpError:
        heading = L"Something went wrong";
        body = st.message.empty() ? L"Try again." : st.message;
        action = L"Try again";
        accent = kCoral;
        break;
    }
    fill(rect(card.left, card.top + 18, card.left + 5, card.bottom - 18), accent, 2);
    const float textRight = card.right - (action.empty() ? 24 : 200);
    text(heading, rect(card.left + 28, card.top + 20, textRight, card.top + 52), fHeading_, kInk);
    text(body, rect(card.left + 28, card.top + 56, textRight, card.top + 100), fSmallWrap_, kMuted);
    if (!action.empty()) {
        D2D1_RECT_F b = rect(card.right - 180, card.top + 26, card.right - 24, card.top + 64);
        bool hot = hover_ == IdImportAction && !st.busy;
        fill(b, hot ? kTeal : kBg, 19);
        text(action, b, fBodyCenter_, hot ? kBg : kInk);
        if (!st.busy) addHit(b, IdImportAction);
    }
    if (st.state == ImpDownloading || st.state == ImpImporting) {
        D2D1_RECT_F bar = rect(card.left + 28, card.bottom - 26, card.right - 28, card.bottom - 18);
        fill(bar, kBg, 4);
        float p = st.progress;
        if (p < 0) {  // unknown: a sliding segment
            float t = float(GetTickCount64() % 1600) / 1600.0f;
            float bw = (bar.right - bar.left) * 0.25f;
            float bx = bar.left + (bar.right - bar.left - bw) * t;
            fill(rect(bx, bar.top, bx + bw, bar.bottom), accent, 4);
        } else {
            fill(rect(bar.left, bar.top, bar.left + (bar.right - bar.left) * p, bar.bottom), accent, 4);
        }
    }

    float y = card.bottom - top + 24;  // layout position (unscrolled)
    if (st.state == ImpNoDevice || st.state == ImpUnauthorized || st.state == ImpNeedTools) {
        const float panelW = std::min(w, 760.0f);
        fill(rect(x0, top + y, x0 + panelW, top + y + 50 + 4 * 44 + 56), kPanel, 14);
        text(L"Set up your headset (once)", rect(x0 + 24, top + y + 12, x0 + panelW, top + y + 42),
             fBodyStrong_, kInk);
        y += 54;
        const wchar_t* steps[] = {
            L"Create a free developer organization at developers.meta.com with the account your headset uses.",
            L"On your phone, open the Meta Horizon app: Devices, your headset, Headset settings, "
            L"Developer mode. Turn it on.",
            L"Restart the headset, then connect it to this PC with a USB-C cable that carries data.",
            L"Put the headset on and allow USB debugging for this computer.",
        };
        drawSteps(x0 + 24, top + y, panelW - 48, steps, 4);
        y += 4 * 44;
        D2D1_RECT_F help = rect(x0 + 24, top + y, x0 + 24 + 220, top + y + 36);
        fill(help, hover_ == IdImportHelp ? kPanelHover : kBg, 18);
        text(L"Meta's setup guide", help, fBodyCenter_, kInk);
        addHit(help, IdImportHelp);
        y += 76;
    }

    if (!st.packages.empty() && (st.state == ImpReady || st.state == ImpImporting || st.state == ImpDone)) {
        text(L"On your headset", rect(x0, top + y, x0 + w, top + y + 30), fBodyStrong_, kInk);
        y += 38;
        for (size_t i = 0; i < st.packages.size(); ++i) {
            const auto& pkg = st.packages[i];
            const bool have = std::any_of(apps_.begin(), apps_.end(), [&](const ApkEntry& a) {
                return _wcsicmp(a.name.c_str(), pkg.name.c_str()) == 0;
            });
            const int id = IdImportPkg + int(i);
            const bool canClick = !have && !st.busy && st.state != ImpImporting;
            const bool hot = hover_ == id && canClick;
            D2D1_RECT_F r = rect(x0, top + y, x0 + w, top + y + 60);
            if (r.bottom > 0 && r.top < h) {
                fill(r, hot ? kPanelHover : kPanel, 12);
                D2D1_RECT_F icon = rect(r.left + 12, r.top + 10, r.left + 52, r.top + 50);
                fill(icon, colorFor(pkg.name), 8);
                std::wstring letter = pkg.name.empty() ? L"?" : pkg.name.substr(0, 1);
                CharUpperBuffW(&letter[0], 1);
                text(letter, icon, fBodyCenter_, 0xFFFFFF);
                text(pkg.name, rect(r.left + 66, r.top + 8, r.right - 170, r.top + 32), fBodyStrong_, kInk);
                text(pkg.id, rect(r.left + 66, r.top + 32, r.right - 170, r.top + 52), fSmall_, kMuted);
                D2D1_RECT_F b = rect(r.right - 150, r.top + 13, r.right - 14, r.bottom - 13);
                fill(b, hot ? kTeal : kBg, 17);
                text(have ? L"In Library" : L"Import", b, fBodyCenter_, hot ? kBg : (have ? kMuted : kInk));
                if (canClick) addHit(r, id);
            }
            y += 68;
        }
        y += 8;
    }

    D2D1_RECT_F note = rect(x0, top + y, x0 + std::min(w, 720.0f), top + y + 48);
    fill(note, kPanel, 12);
    text(L"Only import games you own. Parallax copies files from your own headset; it doesn't unlock "
         L"anything. Games that check your Meta account online may not run.",
         rect(note.left + 16, note.top, note.right - 16, note.bottom), fSmallWrap_, kMuted);
    y += 48;
    maxScroll_ = std::max(0.0f, y + kPad - h);
}

// ---------------------------------------------------------------------------
// Playing an app
//
// Step 1 of running Quest apps: the app runs in Google's Android Emulator, in its own
// window. Parallax sets Android up, starts it, installs the app and opens it.

void Launcher::startPlay(size_t index) {
    if (index >= apps_.size()) return;
    PlayStatus st = playSnapshot();
    page_ = PagePlay;
    scroll_ = 0;
    if (st.busy) {
        if (st.app.path != apps_[index].path) showToast(L"Wait for " + st.app.name + L" to finish first.");
        return;
    }
    const ApkEntry app = apps_[index];
    setPlay([&](PlayStatus& s) {
        if (s.app.path != app.path) s.haveInfo = false;
        s.app = app;
        s.state = PlayChecking;
        s.message.clear();
        s.progress = -1;
    });
    runWorker(&Launcher::jobPlay, 0);
}

void Launcher::startSetup() {
    PlayStatus st = playSnapshot();
    std::wstring size = st.plan.bytes ? formatSize(st.plan.bytes) : L"about 1.5 GB";
    std::wstring q =
        L"To run apps, Parallax needs Google's official Android Emulator and an Android system to run in it.\n\n"
        L"It will download " + st.plan.androidVersion + L" and the emulator from dl.google.com (" + size +
        L") into your Parallax folder, and use about 8 GB more disk space as apps are installed. "
        L"By downloading, you agree to the Android SDK terms:\n";
    q += kToolsTermsUrl;
    q += L"\n\nDownload now?";
    if (MessageBoxW(hwnd_, q.c_str(), L"Parallax", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    runWorker(&Launcher::jobSetup, 0);
}

void Launcher::jobSetup(size_t) {
    setPlay([](PlayStatus& s) { s.state = PlaySettingUp; s.progress = -1; s.message.clear(); });
    std::wstring error;
    bool ok = droid::setUp(
        [this](float p, const std::wstring& m) { setPlay([&](PlayStatus& s) { s.progress = p; s.message = m; }); },
        error);
    if (!ok) {
        setPlay([&](PlayStatus& s) { s.state = PlayError; s.message = error; });
        return;
    }
    jobPlay(0);
}

void Launcher::jobPlay(size_t) {
    const ApkEntry app = playSnapshot().app;
    auto progress = [this](float p, const std::wstring& m) {
        setPlay([&](PlayStatus& s) { s.progress = p; s.message = m; });
    };
    auto fail = [this](const std::wstring& error) {
        setPlay([&](PlayStatus& s) { s.state = PlayError; s.message = error; });
    };

    // Read the APK first, so the page can say what kind of app it is.
    ApkInfo info;
    std::wstring error;
    if (!apk::inspect(app.path, info, error)) return fail(error);
    setPlay([&](PlayStatus& s) { s.info = info; s.haveInfo = true; });

    if (!droid::isSetUp()) {
        setPlay([](PlayStatus& s) { s.state = PlayChecking; s.message = L"Checking what Android needs..."; });
        droid::SetupPlan plan;
        if (!droid::planSetup(plan, error)) return fail(error);
        setPlay([&](PlayStatus& s) { s.state = PlayNeedSetup; s.plan = plan; s.message.clear(); });
        return;
    }

    setPlay([](PlayStatus& s) { s.state = PlayStarting; s.progress = -1; });
    if (!droid::start(progress, error)) return fail(error);

    setPlay([](PlayStatus& s) { s.state = PlayInstalling; s.progress = -1; });
    if (!droid::installApp(app, info, progress, error)) return fail(error);

    setPlay([](PlayStatus& s) { s.state = PlayLaunching; s.message = L"Opening..."; });
    if (!droid::launch(info, error)) return fail(error);
    setPlay([](PlayStatus& s) { s.state = PlayRunning; s.message.clear(); });
}

void Launcher::jobStop(size_t) {
    droid::stop();
    setPlay([](PlayStatus& s) { s.state = PlayChecking; s.message = L"Android is shutting down."; });
    Sleep(1500);
    setPlay([](PlayStatus& s) { s.state = PlayStopped; s.message.clear(); });
}

void Launcher::drawPlay(float x0, float w, float h) {
    const PlayStatus st = playSnapshot();
    const float top = -scroll_;
    const std::wstring& name = st.app.name;

    D2D1_RECT_F back = rect(x0, top + 30, x0 + 110, top + 62);
    fill(back, hover_ == IdPlayBack ? kPanelHover : kPanel, 16);
    text(L"\u2039 Library", back, fBodyCenter_, kInk);
    addHit(back, IdPlayBack);
    text(name, rect(x0 + 128, top + 22, x0 + w - 140, top + 70), fTitle_, kInk);
    text(clockText(), rect(x0 + w - 140, top + 28, x0 + w, top + 76), fBodyRight_, kMuted);

    // What kind of app this is.
    std::wstring kind = st.state == PlayError ? L"Not a readable APK" : L"Reading the app...";
    if (st.haveInfo) {
        const ApkInfo& i = st.info;
        kind = i.vr ? (i.openxr ? L"Quest VR app (OpenXR)" : i.vrapi ? L"Quest VR app (Meta VrApi)" : L"VR app")
                    : L"Flat Android app";
        kind += L"  \u00B7  " + i.package;
        if (!i.versionName.empty()) kind += L"  \u00B7  version " + i.versionName;
    }
    text(kind, rect(x0, top + 76, x0 + w, top + 108), fBody_, kMuted);

    // Status card.
    D2D1_RECT_F card = rect(x0, top + kGridTop - 16, x0 + w, top + kGridTop + 120);
    UINT32 accent = kTeal;
    std::wstring heading, body = st.message, action;
    bool showBar = false, showStop = false;
    switch (st.state) {
    case PlayChecking:
        heading = L"Getting ready...";
        break;
    case PlayNeedSetup:
        heading = L"One-time setup: Android";
        body = L"Apps run inside Google's official Android Emulator. Parallax downloads it once (" +
               (st.plan.bytes ? formatSize(st.plan.bytes) : std::wstring(L"about 1.5 GB")) + L", " +
               st.plan.androidVersion + L").";
        action = L"Set up Android";
        break;
    case PlaySettingUp:
        heading = L"Setting up Android";
        showBar = true;
        break;
    case PlayStarting:
        heading = L"Starting Android";
        showBar = true;
        break;
    case PlayInstalling:
        heading = L"Installing " + name;
        showBar = true;
        break;
    case PlayLaunching:
        heading = L"Opening " + name;
        showBar = true;
        break;
    case PlayRunning:
        heading = name + L" is running";
        body = L"It's open in the Android Emulator window. Use the mouse there to tap and the keyboard to type.";
        action = L"Open again";
        showStop = true;
        break;
    case PlayStopped:
        heading = L"Android stopped";
        body = L"The emulator is shutting down. Run the app again any time.";
        action = L"Run again";
        break;
    case PlayError:
        heading = L"Couldn't run " + name;
        action = L"Try again";
        accent = kCoral;
        break;
    }
    const float textRight = card.right - (action.empty() ? 24 : 200);
    // Errors can be long (they include the emulator's own words): grow the card to fit.
    float bodyBottom = card.top + 100;
    if (st.state == PlayError) {
        IDWriteTextLayout* layout = nullptr;
        if (SUCCEEDED(dwrite_->CreateTextLayout(body.c_str(), UINT32(body.size()), fSmallWrap_,
                                                textRight - card.left - 28, 1000, &layout))) {
            DWRITE_TEXT_METRICS m;
            layout->GetMetrics(&m);
            bodyBottom = std::max(bodyBottom, card.top + 60 + m.height);
            layout->Release();
        }
        card.bottom = std::max(card.bottom, bodyBottom + 20);
    }
    fill(card, kPanel, 14);
    fill(rect(card.left, card.top + 18, card.left + 5, card.bottom - 18), accent, 2);
    text(heading, rect(card.left + 28, card.top + 20, textRight, card.top + 52), fHeading_, kInk);
    text(body, rect(card.left + 28, card.top + 56, textRight, bodyBottom), fSmallWrap_, kMuted);
    if (!action.empty()) {
        D2D1_RECT_F b = rect(card.right - 180, card.top + 26, card.right - 24, card.top + 64);
        bool hot = hover_ == IdPlayAction && !st.busy;
        fill(b, hot ? kTeal : kBg, 19);
        text(action, b, fBodyCenter_, hot ? kBg : kInk);
        if (!st.busy) addHit(b, IdPlayAction);
    }
    if (showStop && !st.busy) {
        D2D1_RECT_F b = rect(card.right - 180, card.top + 72, card.right - 24, card.top + 106);
        fill(b, hover_ == IdPlayStop ? kPanelHover : kBg, 17);
        text(L"Stop Android", b, fBodyCenter_, kMuted);
        addHit(b, IdPlayStop);
    }
    if (showBar) {
        D2D1_RECT_F bar = rect(card.left + 28, card.bottom - 26, card.right - 28, card.bottom - 18);
        fill(bar, kBg, 4);
        if (st.progress < 0) {
            float t = float(GetTickCount64() % 1600) / 1600.0f;
            float bw = (bar.right - bar.left) * 0.25f;
            float bx = bar.left + (bar.right - bar.left - bw) * t;
            fill(rect(bx, bar.top, bx + bw, bar.bottom), accent, 4);
        } else {
            fill(rect(bar.left, bar.top, bar.left + (bar.right - bar.left) * st.progress, bar.bottom), accent, 4);
        }
    }

    // What to expect, for this kind of app.
    float y = card.bottom - top + 24;
    std::vector<std::wstring> notes;
    if (st.haveInfo && st.info.vr) {
        notes.push_back(L"This is a VR app. Parallax's VR layer (the next step) isn't built yet, so for now it will "
                        L"most likely show a black screen or close straight away. That's expected: this step checks "
                        L"that it installs and starts.");
    }
    if (st.haveInfo && st.info.platformSdk) {
        notes.push_back(L"This app uses Meta's account check (Platform SDK). It will probably refuse to run outside "
                        L"a real Quest, even later.");
    }
    if (st.haveInfo && !st.info.vr) {
        notes.push_back(L"Flat Android apps should run normally in the emulator window.");
    }
    notes.push_back(L"Android runs in its own window for now. Later it will run inside Parallax.");
    for (const auto& note : notes) {
        D2D1_RECT_F r = rect(x0, top + y, x0 + std::min(w, 760.0f), top + y + 62);
        fill(r, kPanel, 12);
        text(note, rect(r.left + 18, r.top + 8, r.right - 18, r.bottom - 8), fSmallWrap_, kMuted);
        y += 72;
    }
    maxScroll_ = std::max(0.0f, y + kPad - h);
}

// ---------------------------------------------------------------------------
// Virtual headset: Parallax's SteamVR driver plus touchpad controls, for playing PC VR
// games without a headset.

void Launcher::refreshVrStatus() {
    vrHaveSteamVr_ = !vrsetup::steamVrFolder().empty();
    vrInstalled_ = vrsetup::isInstalled();
    vrOutdated_ = vrInstalled_ && !vrsetup::isUpToDate();
    vrSteamRunning_ = vrsetup::steamVrRunning();
}

// The webcam picture, like a mirror, with the hands it sees.
void Launcher::drawCamera(const D2D1_RECT_F& view, bool groundLine) {
    const float boxW = view.right - view.left, boxH = view.bottom - view.top;
    std::vector<uint8_t> px;
    int pw = 0, ph = 0;
    Mocap::Hand seen[2];
    mocap_.hands(seen);
    if (mocap_.running() && mocap_.preview(px, pw, ph)) {
        // Shown like a mirror, so moving your right hand moves the picture's right side.
        for (int r = 0; r < ph; ++r) {
            uint32_t* row = reinterpret_cast<uint32_t*>(px.data()) + size_t(r) * pw;
            std::reverse(row, row + pw);
        }
        ID2D1Bitmap* bmp = nullptr;
        const D2D1_BITMAP_PROPERTIES props =
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (SUCCEEDED(target_->CreateBitmap(D2D1::SizeU(pw, ph), px.data(), pw * 4, props, &bmp))) {
            // Fit the picture in the box, keeping its shape.
            const float sc = std::min(boxW / pw, boxH / ph);
            const float dw = pw * sc, dh = ph * sc;
            D2D1_RECT_F img = rect(view.left + (boxW - dw) / 2, view.top + (boxH - dh) / 2,
                                   view.left + (boxW + dw) / 2, view.top + (boxH + dh) / 2);
            target_->DrawBitmap(bmp, img);
            bmp->Release();
            if (groundLine) {  // below this line is the ground (see vrcontrol.cpp)
            const float gy = img.top + 0.6f * dh;
            brush_->SetColor(D2D1::ColorF(0xF4B942, 0.85f));
            target_->DrawLine(D2D1::Point2F(img.left, gy), D2D1::Point2F(img.right, gy), brush_, 2.0f);
            text(L"ground", rect(img.left + 8, gy + 2, img.left + 90, gy + 22), fSmallWrap_, 0xF4B942);
            }
            static const int bones[21][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {0, 5}, {5, 6}, {6, 7}, {7, 8},
                                             {5, 9}, {9, 10}, {10, 11}, {11, 12}, {9, 13}, {13, 14}, {14, 15},
                                             {15, 16}, {13, 17}, {0, 17}, {17, 18}, {18, 19}, {19, 20}};
            for (int hnd = 0; hnd < 2; ++hnd) {
                if (!seen[hnd].seen) continue;
                brush_->SetColor(D2D1::ColorF(hnd == 0 ? kTeal : kCoral));
                auto at = [&](int k) {
                    return D2D1::Point2F(img.left + (1.0f - seen[hnd].pts[k][0]) * dw, img.top + seen[hnd].pts[k][1] * dh);
                };
                for (const auto& b : bones) target_->DrawLine(at(b[0]), at(b[1]), brush_, 2.5f);
                for (int k = 0; k < 21; ++k) target_->FillEllipse(D2D1::Ellipse(at(k), 3.5f, 3.5f), brush_);
            }
        }
    } else {
        text(L"Camera off", view, fBodyCenter_, kMuted);
    }
}

void Launcher::drawVr(float x0, float w, float h) {
    const float top = -scroll_;
    text(L"Virtual headset", rect(x0, top + 28, x0 + w - 140, top + 76), fTitle_, kInk);
    text(clockText(), rect(x0 + w - 140, top + 28, x0 + w, top + 76), fBodyRight_, kMuted);
    text(L"Play PC VR games from Steam without a headset. Your touchpad becomes your hands.",
         rect(x0, top + 76, x0 + w, top + 108), fBody_, kMuted);

    auto button = [&](const D2D1_RECT_F& b, const std::wstring& label, int id, bool primary) {
        const bool hot = hover_ == id;
        fill(b, hot ? (primary ? kTeal : kPanelHover) : kBg, 18);
        text(label, b, fBodyCenter_, hot && primary ? kBg : kInk);
        addHit(b, id);
    };
    auto card = [&](float y, float height, const std::wstring& heading, const std::wstring& body, UINT32 accent) {
        D2D1_RECT_F r = rect(x0, top + y, x0 + w, top + y + height);
        fill(r, kPanel, 14);
        fill(rect(r.left, r.top + 16, r.left + 5, r.bottom - 16), accent, 2);
        text(heading, rect(r.left + 26, r.top + 14, r.right - 220, r.top + 44), fHeading_, kInk);
        text(body, rect(r.left + 26, r.top + 46, r.right - 220, r.bottom - 10), fSmallWrap_, kMuted);
        return r;
    };

    // Quick start: everything below in one click.
    float y = kGridTop - 16;
    {
        std::wstring qt;
        UINT32 qa = kTeal;
        if (quickState_ == 1) qt = L"Looking for your controllers\u2026 (turn them on; pair them in Bluetooth if they're new)", qa = 0xF4B942;
        else if (quickState_ == 2) qt = L"Waiting for your controller to connect\u2026 (press its PS / any button to wake it)", qa = 0xF4B942;
        else qt = L"Installs the driver if needed, turns on the controls and touchpad, finds your Joy-Cons or PS4 "
                  L"controllers (helping you connect them), then starts SteamVR.";
        D2D1_RECT_F cq = card(y, 96, L"Quick start", qt, qa);
        button(rect(cq.right - 196, cq.top + 28, cq.right - 24, cq.top + 66),
               quickState_ ? L"Cancel" : L"Launch & set up", IdQuickStart, quickState_ == 0);
        y += 108;
    }

    // 1. The driver.
    std::wstring driverText, driverButton;
    UINT32 driverAccent = kCoral;
    if (!vrHaveSteamVr_) {
        driverText = L"Needs SteamVR (free on Steam). Install it, start it once, then come back.";
        driverButton = L"Get SteamVR";
    } else if (!vrInstalled_) {
        driverText = L"SteamVR found. Install Parallax's driver so SteamVR sees a headset and two controllers.";
        driverButton = L"Install driver";
    } else if (vrOutdated_) {
        driverText = L"A new version of the driver is ready. Close SteamVR, then click Update driver.";
        driverButton = L"Update driver";
    } else {
        driverText = vrSteamRunning_
                         ? L"Installed. If SteamVR was already open when you installed, restart it once."
                         : L"Installed. Start SteamVR: the game fills your screen (Alt+Tab to come back here).";
        driverButton = L"Remove";
        driverAccent = kTeal;
    }
    D2D1_RECT_F c1 = card(y, 96, L"1.  SteamVR driver", driverText, driverAccent);
    button(rect(c1.right - 196, c1.top + 28, c1.right - 24, c1.top + 66), driverButton, IdVrDriver, !vrInstalled_ || vrOutdated_);
    y += 108;

    // 2. Controls.
    std::wstring controlText;
    UINT32 controlAccent = kCoral;
    if (!vr_.running()) {
        controlText = L"Off. Turn on before playing; keep Parallax open (minimized is fine).";
    } else if (vr_.aiming()) {
        controlText = L"Aim mode: slide on the touchpad to turn the right laser, click the touchpad to select. R cancels.";
        controlAccent = 0xF4B942;
    } else if (vr_.driverConnected()) {
        controlText = L"On, and SteamVR is connected. Your touchpad and keys now move the headset and hands.";
        controlAccent = kTeal;
    } else {
        controlText = L"On. Waiting for SteamVR to start...";
        controlAccent = 0xF4B942;
    }
    D2D1_RECT_F c2 = card(y, 124, L"2.  Controls",
                          controlText + L"\n\nMic overlay: a mic button and a level meter (how loud the others hear you) in "
                                        L"the top-right corner while the controls are on. Click it or press Ctrl+M to mute.",
                          controlAccent);
    button(rect(c2.right - 196, c2.top + 22, c2.right - 24, c2.top + 58), vr_.running() ? L"Turn off" : L"Turn on",
           IdVrToggle, !vr_.running());
    button(rect(c2.right - 196, c2.top + 68, c2.right - 24, c2.top + 104), micOverlay_ ? L"Mic overlay: on" : L"Mic overlay: off",
           IdMicOverlay, false);
    y += 136;

    // 3. The touchpad, live.
    const float padW = std::min(w, 640.0f), padH = padW * 0.42f;
    D2D1_RECT_F c3 = rect(x0, top + y, x0 + w, top + y + padH + 104);
    fill(c3, kPanel, 14);
    text(L"3.  Your touchpad", rect(c3.left + 26, c3.top + 14, c3.right - 24, c3.top + 44), fHeading_, kInk);
    D2D1_RECT_F pad = rect(c3.left + 26, c3.top + 54, c3.left + 26 + padW - 52, c3.top + 54 + padH);
    fill(pad, kBg, 12);
    const float third = (pad.right - pad.left) / 3;
    const wchar_t* zoneNames[3] = {L"Left hand", L"Right hand", L"Look"};
    const UINT32 zoneColors[3] = {kTeal, kCoral, 0x7A6FF0};
    for (int z = 0; z < 3; ++z) {
        D2D1_RECT_F zr = rect(pad.left + third * z, pad.top, pad.left + third * (z + 1), pad.bottom);
        if (z > 0) fill(rect(zr.left - 0.5f, zr.top + 10, zr.left + 0.5f, zr.bottom - 10), kPanelHover);
        text(zoneNames[z], rect(zr.left, zr.bottom - 30, zr.right, zr.bottom - 6), fBodyCenter_, zoneColors[z]);
    }
    for (const auto& f : vr_.fingers()) {
        const float fx = pad.left + f.x * (pad.right - pad.left), fy = pad.top + f.y * (pad.bottom - pad.top);
        brush_->SetColor(D2D1::ColorF(zoneColors[std::clamp(f.zone, 0, 2)]));
        target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fx, fy), 13, 13), brush_);
    }
    std::wstring padNote;
    if (!vr_.running()) padNote = L"Turn the controls on, then touch the touchpad to see your fingers here.";
    else if (!vr_.hasTouchpad()) padNote = L"Touch the touchpad. If nothing shows, this PC has no Precision Touchpad; the keys still work.";
    else padNote = L"Hands: touch to put the hand down, swipe down fast to launch forward, lift to raise it. Look up to climb walls.";
    text(padNote, rect(c3.left + 26, pad.bottom + 10, c3.right - 24, pad.bottom + 46), fSmallWrap_, kMuted);
    const float bx = pad.right + 24;
    if (c3.right - bx >= 180) {
        wchar_t look[64], reach[64], aim[64];
        swprintf(aim, 64, L"Laser tilt %d\u00B0", kVrAimTilts[vrAim_]);
        swprintf(look, 64, L"Look speed %.2gx", kVrSpeeds[vrLook_]);
        swprintf(reach, 64, L"Arm reach %.2gx", kVrSpeeds[vrReach_]);
        button(rect(bx, pad.top, c3.right - 24, pad.top + 38), look, IdVrLook, false);
        button(rect(bx, pad.top + 50, c3.right - 24, pad.top + 88), reach, IdVrReach, false);
        button(rect(bx, pad.top + 100, c3.right - 24, pad.top + 138), aim, IdVrAim, false);
        wchar_t drop[64];
        swprintf(drop, 64, L"Stand height %.2g m", kVrDrops[vrDrop_]);
        button(rect(bx, pad.top + 150, c3.right - 24, pad.top + 188), drop, IdVrDrop, false);
        text(L"Stand height: how far below your head a hand touches down. Lower it if touching "
             L"down throws you up; raise it if your hands don't reach the ground.",
             rect(bx, pad.top + 198, c3.right - 24, pad.bottom), fSmallWrap_, kMuted);
    }
    y += padH + 116;

    // 4. Webcam hands.
    {
        const float camW = std::min(320.0f, w * 0.45f), camH = camW * 0.75f;
        const float inner = std::max(camH, 400.0f);  // room for the buttons on the right
        D2D1_RECT_F c4 = rect(x0, top + y, x0 + w, top + y + inner + 112);
        fill(c4, kPanel, 14);
        text(L"4.  Webcam hands (beta)", rect(c4.left + 26, c4.top + 14, c4.right - 24, c4.top + 44), fHeading_, kInk);
        D2D1_RECT_F view = rect(c4.left + 26, c4.top + 54, c4.left + 26 + camW, c4.top + 54 + camH);
        fill(view, kBg, 12);
        drawCamera(view, !(posesOn_ && poses_.has(0, PoseMap::Rest)));
        std::wstring camNote;
        if (mocap_.running()) {
            wchar_t fps[32];
            swprintf(fps, 32, L"  (%.0f fps)", double(mocap_.fps()));
            camNote = mocap_.status() + fps;
        } else {
            camNote = mocap_.status().empty() || mocap_.status().rfind(L"Tracking", 0) == 0 ||
                              mocap_.status().rfind(L"Looking", 0) == 0
                          ? L"Turn on to move the virtual hands with your real hands. Teal = left, coral = right."
                          : mocap_.status();
        }
        text(camNote, rect(c4.left + 26, view.bottom + 10, view.right, c4.bottom - 10), fSmallWrap_, kMuted);
        const float cx = view.right + 24;
        if (c4.right - cx >= 180) {
            button(rect(cx, view.top, c4.right - 24, view.top + 38), mocap_.running() ? L"Turn off camera" : L"Turn on camera",
                   IdCamToggle, !mocap_.running());
            if (!camerasListed_) {
                cameraNames_ = Mocap::cameras();
                camerasListed_ = true;
            }
            std::wstring camName = cameraNames_.empty() ? L"No camera"
                                                        : cameraNames_[std::min<size_t>(mocapCamera_, cameraNames_.size() - 1)];
            if (camName.size() > 22) camName = camName.substr(0, 21) + L"\u2026";
            button(rect(cx, view.top + 50, c4.right - 24, view.top + 88), camName, IdCamPick, false);
            wchar_t gain[64];
            swprintf(gain, 64, L"Hand movement %.2gx", kMocapGains[mocapGain_]);
            button(rect(cx, view.top + 100, c4.right - 24, view.top + 138), gain, IdCamGain, false);
            button(rect(cx, view.top + 150, c4.right - 24, view.top + 188),
                   mocapFlip_ ? L"Flip camera: on" : L"Flip camera: off", IdCamFlip, false);
            button(rect(cx, view.top + 200, c4.right - 24, view.top + 238),
                   mocapSharp_ ? L"Sharp camera: on" : L"Sharp camera: off", IdCamSharp, false);
            button(rect(cx, view.top + 250, c4.right - 24, view.top + 288),
                   poses_.has(0, PoseMap::Rest) ? L"Change my poses\u2026" : L"Set up my poses\u2026", IdPoses, !posesOn_);
            if (poses_.has(0, PoseMap::Rest))
                button(rect(cx, view.top + 300, c4.right - 24, view.top + 338), posesOn_ ? L"My poses: on" : L"My poses: off",
                       IdPosesUse, false);
            text(posesOn_ ? L"Your hands follow the poses you set up. Moved your chair or camera? Hold your rest pose and "
                            L"click Recenter in card 5. Pinch = trigger, fist = grip, Space jumps. Gorilla Tag: a hand grabs the "
                            L"ground while you pull it back."
                          : L"Right hand should be coral; if it's teal, click Flip camera. Below the yellow line = the "
                 L"ground: pull your hands down through it to walk, fast to launch. Pinch = trigger, fist = grip, "
                 L"Space jumps. Sharp camera: less blur on fast moves, needs a bright room. Card 2 on too.",
                 rect(cx, view.top + 346, c4.right - 24, c4.bottom - 10), fSmallWrap_, kMuted);
        }
        y += inner + 124;
    }

    // 5. Motion controllers: Joy-Cons or PS4 controllers.
    {
        const bool ps4 = joycons_.kind() == JoyCons::kKindPs4;
        D2D1_RECT_F c5 = rect(x0, top + y, x0 + w, top + y + (ps4 ? 328 : 372));
        fill(c5, kPanel, 14);
        const JoyCons::State L = joycons_.state(0), R = joycons_.state(1);
        const bool any = L.connected || R.connected;
        fill(rect(c5.left, c5.top + 16, c5.left + 5, c5.bottom - 16), any ? kTeal : kCoral, 2);
        text(L"5.  Motion controllers", rect(c5.left + 26, c5.top + 14, c5.left + 300, c5.top + 44), fHeading_, kInk);
        button(rect(c5.left + 300, c5.top + 12, c5.left + 540, c5.top + 46),
               ps4 ? L"Using: PS4 controllers  \u25BC" : L"Using: Joy-Cons  \u25BC", IdJoyKind, false);
        {
            const bool gOn = vr_.gorillaMode();
            std::wstring g = gorillaSetting_ == 1 ? L"Gorilla Tag mode: on" : gorillaSetting_ == 2 ? L"Gorilla Tag mode: off"
                             : gOn ? L"Gorilla Tag mode: auto (on)" : L"Gorilla Tag mode: auto";
            button(rect(c5.left + 552, c5.top + 12, c5.left + 800, c5.top + 46), g, IdGorilla, gOn);
        }
        auto line = [](const wchar_t* name, const JoyCons::State& st) {
            if (!st.connected) return std::wstring(name) + L": not connected";
            if (GetTickCount64() > st.time + 1000)  // open, but no motion data: it reconnects itself
                return std::wstring(name) + L": not sending, reconnecting\u2026";
            return std::wstring(name) + L": connected, battery " + std::to_wstring(st.battery * 25) + L"%";
        };
        text(ps4 ? line(L"Left hand (green light)", L) + L"\n" + line(L"Right hand (magenta light)", R)
                 : line(L"Left Joy-Con", L) + L"\n" + line(L"Right Joy-Con", R),
             rect(c5.left + 26, c5.top + 54, c5.right - 220, c5.top + 98), fSmallWrap_, any ? kInk : kMuted);
        if (turnArms_ && !(recordStart_ && !ps4))
            text(L"Only turning counts: your hand swings around your shoulder like the end of an arm. Hold it level: the hand "
                 L"is in front. Tip it down: the hand is on the ground. Tip it further, toward you: the hand is behind you. To "
                 L"run, hold both triggers and swing by turns, faster = harder. Punch to reach further, slam both hands down to jump, "
                 L"press a trigger while pointing up to climb. Try each one in Test my arms.",
                 rect(c5.left + 26, c5.top + 100, c5.right - 220, c5.top + 184), fSmallWrap_, kInk);
        if (recordStart_ && !ps4)
            text(recordPrompt(), rect(c5.left + 26, c5.top + 104, c5.right - 220, c5.bottom - 10), fHeadingWrap_, kInk);
        else text(ps4 ? L"Plug them in by USB, or pair: hold Share + PS until the light flashes, then Windows Settings > "
                   L"Bluetooth > Add device. Close DS4Windows, and turn off Steam's PlayStation controller support "
                   L"(Steam > Settings > Controller) if they don't show up. Hold each like a remote, light bar "
                   L"facing the screen. Webcam hands on: the camera follows the lights, so moving a pad moves its hand. R2/L2 trigger, R1/L1 grip, Cross and "
                   L"Triangle buttons, Options = game menu (either side), right stick turns and looks, touchpad click recentres, Share "
                   L"swaps hands, Circle/Square tilt the laser, D-pad down/up lowers/raises the arms. Gorilla Tag mode: R2/L2 grab, and a hand only touches the "
                   L"ground while you hold its trigger."
                 : L"Pair each one in Windows Settings > Bluetooth > Add device (hold the small button on its side "
                   L"rail until the lights run). Hold them like remotes, top end forward. ZL/ZR trigger, "
                   L"L/R grip, left stick moves, right stick turns and looks, Home = game menu (hold: recentre), "
                   L"Capture recentres, SR/SL laser up/down, left D-pad down/right: arms lower/higher. Gorilla Tag "
                   L"mode: hold ZR/ZL and swing back to push off.",
             rect(c5.left + 26, c5.top + (turnArms_ ? 166 : 100), c5.right - 220, c5.bottom - 10), fSmallWrap_, kMuted);
        button(rect(c5.right - 196, c5.top + 56, c5.right - 24, c5.top + 92), L"Recenter", IdJoyRecenter, false);
        wchar_t jaim[64];
        swprintf(jaim, 64, L"Laser angle %d\u00B0", vr_.joyAim());
        button(rect(c5.right - 196, c5.top + 100, c5.right - 24, c5.top + 136), jaim, IdJoyAim, false);
        button(rect(c5.right - 196, c5.top + 144, c5.right - 24, c5.top + 180), L"Settings\u2026", IdJoySettings, false);
        button(rect(c5.right - 196, c5.top + 188, c5.right - 24, c5.top + 224),
               turnArms_ ? L"Arms: turning" : ps4 ? L"Arms: classic" : L"Arms: copy moves", IdArmStyle, false);
        wchar_t turnText[64];
        swprintf(turnText, 64, L"Arm turn %.4gx", kTurnGains[turnGain_]);
        button(rect(c5.right - 196, c5.top + 232, c5.right - 24, c5.top + 268), turnText, IdArmTurn, false);
        button(rect(c5.right - 196, c5.top + 276, c5.right - 24, c5.top + 312), L"Test my arms", IdArmTest, true);
        if (!ps4)
            button(rect(c5.right - 196, c5.top + 320, c5.right - 24, c5.top + 356),
                   recordStart_ ? L"Stop recording" : L"Record motion", IdJoyRecord, recordStart_ != 0);
        y += ps4 ? 340 : 384;
    }

    // Keys, and a fair-play note.
    D2D1_RECT_F keys = rect(x0, top + y, x0 + w, top + y + 92);
    fill(keys, kPanel, 12);
    text(L"Keys:  Look = arrow keys.  Left hand: Q trigger, A grip, Z and X buttons, Tab menu.  "
         L"Right hand: E trigger, D grip, C and V buttons, Enter menu.  Esc: SteamVR menu.  R: aim mode (slide to aim, click the touchpad to select).  Space: slam both hands to jump where you look.",
         rect(keys.left + 20, keys.top + 10, keys.right - 20, keys.top + 50), fSmallWrap_, kInk);
    text(L"Try a private lobby first, and check each game's rules: some online games may treat unusual "
         L"controllers as cheating.",
         rect(keys.left + 20, keys.top + 50, keys.right - 20, keys.bottom - 8), fSmallWrap_, kMuted);
    y += 104;
    maxScroll_ = std::max(0.0f, y + kPad - h);
}
