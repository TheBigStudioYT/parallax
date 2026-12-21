// The Parallax home screen: sidebar, app library and settings, drawn with Direct2D
// over a pre-baked 3D sunset room (Direct3D 11, see scene.h).
#pragma once

#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <string>
#include <vector>

#include "library.h"
#include "scene.h"

class Launcher {
public:
    bool init(HWND hwnd);
    void shutdown();

    void paint();
    void resize(UINT width, UINT height);
    void setDpi(UINT dpi);

    void mouseMove(int x, int y);
    void mouseLeave();
    void click(int x, int y, bool rightButton);
    void wheel(int delta);
    void dropFiles(HDROP drop);
    void refreshLibrary();
    void tick();  // called once a second

    bool hoveringSomething() const { return hover_ != 0; }
    // True while the camera is still easing toward the mouse: keep drawing frames.
    bool animating() const;

private:
    enum Page { PageLibrary, PageStore, PageSettings };
    enum Id {
        IdNone = 0,
        IdNavLibrary, IdNavStore, IdNavSettings, IdOpenFolder, IdAddApk,
        IdSetPassthrough, IdSetRoom, IdSetControls, IdSetFolder, IdSetAbout,
        IdStore = 500,  // IdStore + index into the store list
        IdApp = 1000,  // IdApp + index into apps_
    };
    struct Hit { D2D1_RECT_F rect; int id; };

    // drawing helpers (all sizes in DIPs)
    void fill(const D2D1_RECT_F& r, UINT32 rgb, float radius = 0, float alpha = 1);
    void text(const std::wstring& s, const D2D1_RECT_F& r, IDWriteTextFormat* fmt, UINT32 rgb);
    void addHit(const D2D1_RECT_F& r, int id) { hits_.push_back({r, id}); }

    void drawSidebar(float h);
    void drawLibrary(float x0, float w, float h);
    void drawStore(float x0, float w, float h);
    void drawSettings(float x0, float w, float h);
    void drawToast(float w, float h);

    void pickFontFamily();
    bool createDeviceResources();
    void releaseDeviceResources();
    bool createSizeResources();
    void releaseSizeResources();
    void drawRoom();
    bool roomVisible() const { return room3d_ && sceneReady_; }
    IDWriteTextFormat* makeFormat(float size, DWRITE_FONT_WEIGHT weight,
                                  DWRITE_TEXT_ALIGNMENT align, bool singleLine = true);

    int hitTest(float x, float y) const;
    void onCommand(int id, bool rightButton);
    void addApkWithDialog();
    void showToast(const std::wstring& message);
    void invalidate() { InvalidateRect(hwnd_, nullptr, FALSE); }
    float toDip(int px) const { return px * 96.0f / dpi_; }

    void loadSettings();
    void saveSettings();

    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;

    ID2D1Factory1* d2d_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    IDXGISwapChain* swap_ = nullptr;
    ID2D1Device* d2dDevice_ = nullptr;
    ID2D1DeviceContext* target_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;

    // size-dependent
    ID3D11Texture2D* backBuffer_ = nullptr;
    ID2D1Bitmap1* targetBitmap_ = nullptr;
    ID3D11Texture2D* sceneColor_ = nullptr;
    ID3D11RenderTargetView* sceneRtv_ = nullptr;
    ID3D11DepthStencilView* sceneDsv_ = nullptr;
    UINT width_ = 0, height_ = 0, msaa_ = 1;

    Scene scene_;
    bool sceneReady_ = false;
    bool room3d_ = true;
    float lookX_ = 0, lookY_ = 0, lookTargetX_ = 0, lookTargetY_ = 0;
    ULONGLONG lastFrame_ = 0;

    std::wstring fontFamily_ = L"Segoe UI";
    IDWriteTextFormat* fLogo_ = nullptr;
    IDWriteTextFormat* fTitle_ = nullptr;
    IDWriteTextFormat* fHeading_ = nullptr;
    IDWriteTextFormat* fBody_ = nullptr;
    IDWriteTextFormat* fBodyStrong_ = nullptr;
    IDWriteTextFormat* fBodyCenter_ = nullptr;
    IDWriteTextFormat* fBodyRight_ = nullptr;
    IDWriteTextFormat* fSmall_ = nullptr;
    IDWriteTextFormat* fSmallWrap_ = nullptr;
    IDWriteTextFormat* fLetter_ = nullptr;
    IDWriteTextFormat* fPlus_ = nullptr;
    std::vector<IDWriteTextFormat*> formats_;

    Page page_ = PageLibrary;
    std::vector<ApkEntry> apps_;
    std::vector<Hit> hits_;
    int hover_ = IdNone;
    float scroll_ = 0;
    float maxScroll_ = 0;

    std::wstring toast_;
    ULONGLONG toastUntil_ = 0;

    int passthroughColor_ = 0;  // index into kPassthroughColors
};
