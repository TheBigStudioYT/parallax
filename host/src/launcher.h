// The Parallax home screen: sidebar, app library and settings, drawn with Direct2D
// over a pre-baked 3D sunset room (Direct3D 11, see scene.h).
#pragma once

#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <functional>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

#include "android.h"
#include "apkinfo.h"
#include "joycon.h"
#include "joydialog.h"
#include "library.h"
#include "mocap.h"
#include "quest.h"
#include "scene.h"
#include "vrcontrol.h"
#include "micoverlay.h"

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
    void rawInput(LPARAM lParam) { vr_.onRawInput(lParam); }  // WM_INPUT

    bool hoveringSomething() const { return hover_ != 0; }
    // True while the camera is still easing toward the mouse: keep drawing frames.
    bool animating() const;

    // Posted to the window by the import worker thread.
    static constexpr UINT kWorkerMessage = WM_APP + 1;
    void invalidateFromWorker();

private:
    enum Page { PageLibrary, PageStore, PageSettings, PageImport, PagePlay, PageVr };
    enum Id {
        IdNone = 0,
        IdNavLibrary, IdNavStore, IdNavSettings, IdOpenFolder, IdAddApk,
        IdSetPassthrough, IdSetRoom, IdSetControls, IdSetFolder, IdSetAbout,
        IdImportTile, IdImportAction, IdImportRefresh, IdImportHelp,
        IdPlayAction, IdPlayStop, IdPlayBack,
        IdNavVr, IdVrDriver, IdVrToggle, IdVrLook, IdVrReach, IdVrAim, IdVrDrop,
        IdCamToggle, IdCamPick, IdCamGain, IdCamFlip, IdCamSharp, IdJoyRecenter, IdJoyAim, IdJoySettings, IdJoyKind,
        IdQuickStart, IdRestart, IdUpdate, IdGorilla, IdMicOverlay, IdJoyRecord,
        IdImportPkg = 700,  // IdImportPkg + index into the headset's app list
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
    void drawVr(float x0, float w, float h);
    void refreshVrStatus();
    void drawImport(float x0, float w, float h);
    void drawSteps(float x0, float y, float w, const wchar_t* const* steps, int count);

    // Quest import. The worker thread runs adb and fills imp_ under impMutex_.
    enum ImportState {
        ImpChecking, ImpNeedTools, ImpDownloading, ImpNoDevice, ImpUnauthorized,
        ImpReady, ImpImporting, ImpDone, ImpError,
    };
    struct ImportStatus {
        ImportState state = ImpChecking;
        std::wstring adb, serial, model;
        std::vector<quest::Package> packages;
        float progress = -1;
        std::wstring message;   // progress text or error
        std::wstring imported;  // library name of the last import
        bool busy = false;
        bool libraryChanged = false;  // an import finished: rescan the apps folder
    };
    // Playing an app in Android (step 1: Google's emulator in its own window).
    enum PlayState {
        PlayChecking, PlayNeedSetup, PlaySettingUp, PlayStarting, PlayInstalling, PlayLaunching, PlayRunning,
        PlayStopped, PlayError,
    };
    struct PlayStatus {
        PlayState state = PlayChecking;
        ApkEntry app{};
        ApkInfo info;
        bool haveInfo = false;
        droid::SetupPlan plan;
        float progress = -1;
        std::wstring message;
        bool busy = false;
    };
    void drawPlay(float x0, float w, float h);
    void startPlay(size_t index);
    void startSetup();
    void jobPlay(size_t);
    void jobSetup(size_t);
    void jobStop(size_t);
    void setPlay(const std::function<void(PlayStatus&)>& change);
    PlayStatus playSnapshot();

    void openImport();
    void startImportCheck();
    void startToolsDownload();
    void startImport(size_t index);
    void runWorker(void (Launcher::*job)(size_t), size_t arg);
    void jobCheck(size_t);
    void jobDownload(size_t);
    void jobImport(size_t index);
    void setImport(const std::function<void(ImportStatus&)>& change);
    ImportStatus importSnapshot();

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
    void applyJoySettings();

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
    IDWriteTextFormat* fHeadingWrap_ = nullptr;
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

    JoyCons joycons_;  // before vr_ too
    Mocap mocap_;  // before vr_: vr_'s thread reads it, so vr_ must stop first
    VrControl vr_;
    std::vector<std::wstring> cameraNames_;
    bool camerasListed_ = false;
    int mocapCamera_ = 0;
    int mocapGain_ = 2;  // index into kMocapGains
    bool mocapFlip_ = false, mocapSharp_ = false;
    // "Launch & set up": 0 = idle, 1 = looking for controllers, 2 = waiting for the one
    // you confirmed to connect.
    void quickStart();
    void quickStep();
    void quickLaunch(bool controllers);
    int quickState_ = 0;
    ULONGLONG quickSince_ = 0, quickDeadline_ = 0;
    bool quickBusy_ = false;              // a question is open (the timer keeps ticking)
    std::vector<std::wstring> quickAsked_; // Bluetooth names already offered
    bool quickSettingsOpened_ = false;
    void checkForUpdate();
    // Gorilla Tag mode: 0 = on while Gorilla Tag runs (auto), 1 = always on, 2 = off.
    int gorillaSetting_ = 0;
    bool gorillaRunning_ = false;
    ULONGLONG lastGorillaCheck_ = 0;
    void updateGorillaMode();
    // Records about 30 s of Joy-Con motion, telling you what to do, into Downloads.
    ULONGLONG recordStart_ = 0;  // 0 = not recording
    void toggleRecording();
    void finishRecording();
    std::wstring recordPrompt() const;
    MicOverlay mic_;            // mic button + level, in the corner while you play
    bool micOverlay_ = true;    // the setting
    bool micShown_ = false;
    JoySettings joySet_;             // Joy-Cons: auto-centre, laser angle, invert
    bool vrHaveSteamVr_ = false, vrInstalled_ = false, vrOutdated_ = false, vrSteamRunning_ = false;
    int vrLook_ = 2, vrReach_ = 2;  // indexes into kVrSpeeds
    int vrAim_ = 2;                  // index into kVrAimTilts
    int vrDrop_ = 2;                 // index into kVrDrops

    mutable std::mutex impMutex_;
    ImportStatus imp_;
    PlayStatus play_;
    bool busy_ = false;  // the worker thread is running a job (one at a time)
    std::thread worker_;
    ULONGLONG lastDevicePoll_ = 0;
};
