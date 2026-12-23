// Parallax Virtual Headset: a SteamVR driver that adds a headset and two controllers
// whose poses and buttons come from the Parallax launcher (touchpad, keyboard).
//
// The headset's display covers the main screen, like a real headset's display in
// extended mode, and shows one eye's view, so PC VR games can be played on a laptop
// without a headset. (SteamVR refuses a smaller window: "Headset Error -202".) The controllers use the Touch
// controller input profile that ships with SteamVR, so games use their existing
// bindings for it.

#include <windows.h>
#include <dxgi.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

#include "openvr_driver.h"
#include "vrlink.h"

using namespace vr;

namespace {

// --- shared memory -----------------------------------------------------------

class Link {
public:
    bool open() {
        if (state_) return true;
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(vrlink::State),
                                      vrlink::kName);
        if (!mapping_) return false;
        state_ = static_cast<vrlink::State*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(vrlink::State)));
        return state_ != nullptr;
    }
    void close() {
        if (state_) UnmapViewOfFile(state_);
        if (mapping_) CloseHandle(mapping_);
        state_ = nullptr;
        mapping_ = nullptr;
    }
    // A consistent copy of the launcher's latest state. False if the launcher isn't
    // running or its controls are off.
    bool read(vrlink::State& out) {
        if (!state_) return false;
        state_->driverTick = GetTickCount64();
        for (int attempt = 0; attempt < 8; ++attempt) {
            uint32_t before = state_->sequence;
            if (before & 1) continue;
            MemoryBarrier();
            std::memcpy(&out, state_, sizeof(out));
            MemoryBarrier();
            if (state_->sequence == before) {
                return out.magic == vrlink::kMagic && out.version == vrlink::kVersion && out.active &&
                       GetTickCount64() - out.launcherTick < 1000;
            }
        }
        return false;
    }
    void buzzed(int hand) {
        if (state_) state_->buzzes[hand] = state_->buzzes[hand] + 1;
    }

private:
    HANDLE mapping_ = nullptr;
    vrlink::State* state_ = nullptr;
};

Link gLink;

HmdQuaternion_t quat(const float r[4]) { return {r[0], r[1], r[2], r[3]}; }

DriverPose_t makePose(const vrlink::Pose& p, bool valid) {
    DriverPose_t pose = {};
    pose.qWorldFromDriverRotation = {1, 0, 0, 0};
    pose.qDriverFromHeadRotation = {1, 0, 0, 0};
    pose.qRotation = quat(p.rot);
    for (int i = 0; i < 3; ++i) pose.vecPosition[i] = p.pos[i];
    pose.result = TrackingResult_Running_OK;
    pose.poseIsValid = valid;
    pose.deviceIsConnected = true;
    return pose;
}

// Where things rest when the launcher isn't sending anything: standing, hands down.
vrlink::Pose restPose(int which) {
    vrlink::Pose p = {{0, 1.2f, 0}, {1, 0, 0, 0}};
    if (which >= 0) {
        p.pos[0] = which == 0 ? -0.25f : 0.25f;
        p.pos[1] = 0.8f;
        p.pos[2] = -0.25f;
    }
    return p;
}

// --- compiler compatibility ----------------------------------------------------
//
// SteamVR is built with Microsoft's compiler, this driver with GCC. They agree on almost
// everything, except member functions that return a struct: Microsoft passes `this`
// first and the return buffer second, GCC the other way round. Two such functions are
// called by SteamVR (GetPose and ComputeDistortion), so their vtable entries are
// replaced with plain functions that take their arguments in Microsoft's order.

constexpr int kSlotGetPose = 5;            // in ITrackedDeviceServerDriver
constexpr int kSlotComputeDistortion = 6;  // in IVRDisplayComponent

// Gives `object` (a polymorphic base subobject) its own copy of its vtable, with one
// entry replaced.
void patchVtable(void* object, int entries, int slot, void* function) {
    void** original = *static_cast<void***>(object);
    void** copy = new void*[size_t(entries) + 1];  // lives as long as the driver
    for (int i = -1; i < entries; ++i) copy[i + 1] = original[i];  // [-1] is the type info
    copy[slot + 1] = function;
    *static_cast<void***>(object) = copy + 1;
}

// The adapters call the real functions directly (T::Function), never through the
// patched vtable, which would call the adapter again.
template <class T>
DriverPose_t* msvcGetPose(ITrackedDeviceServerDriver* self, DriverPose_t* result) {
    *result = static_cast<T*>(self)->T::GetPose();
    return result;
}

template <class T>
DistortionCoordinates_t* msvcComputeDistortion(IVRDisplayComponent* self, DistortionCoordinates_t* result,
                                               EVREye eye, float u, float v) {
    *result = static_cast<T*>(self)->T::ComputeDistortion(eye, u, v);
    return result;
}

// --- the headset ---------------------------------------------------------------

// Laptops have two graphics chips. The main screen is wired to the built-in one,
// so without help SteamVR and games can end up on different chips (the game's
// frames are then rejected and it freezes on the loading screen). Point everyone
// at the strongest chip: the hardware adapter with the most dedicated video memory.
static uint64_t strongestAdapterLuid() {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return 0;
    uint64_t best = 0;
    SIZE_T bestMem = 0;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.VendorId != 0x1414 &&
            d.DedicatedVideoMemory > bestMem) {
            bestMem = d.DedicatedVideoMemory;
            best = (uint64_t(uint32_t(d.AdapterLuid.HighPart)) << 32) | d.AdapterLuid.LowPart;
        }
        a->Release();
    }
    factory->Release();
    return best;
}

class Headset : public ITrackedDeviceServerDriver, public IVRDisplayComponent {
public:
    Headset() {
        // Use the main screen's real size, position and refresh rate.
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmPelsWidth && mode.dmPelsHeight) {
            x_ = (mode.dmFields & DM_POSITION) ? mode.dmPosition.x : 0;
            y_ = (mode.dmFields & DM_POSITION) ? mode.dmPosition.y : 0;
            width_ = mode.dmPelsWidth;
            height_ = mode.dmPelsHeight;
            if (mode.dmDisplayFrequency > 1) hz_ = float(mode.dmDisplayFrequency);
        }
        patchVtable(static_cast<ITrackedDeviceServerDriver*>(this), 6, kSlotGetPose,
                    reinterpret_cast<void*>(&msvcGetPose<Headset>));
        patchVtable(static_cast<IVRDisplayComponent*>(this), 8, kSlotComputeDistortion,
                    reinterpret_cast<void*>(&msvcComputeDistortion<Headset>));
    }

    EVRInitError Activate(uint32_t id) override {
        id_ = id;
        PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(id);
        VRProperties()->SetStringProperty(c, Prop_ModelNumber_String, "Parallax Virtual Headset");
        VRProperties()->SetStringProperty(c, Prop_ManufacturerName_String, "Parallax");
        VRProperties()->SetStringProperty(c, Prop_TrackingSystemName_String, "parallax");
        VRProperties()->SetFloatProperty(c, Prop_UserIpdMeters_Float, 0.0f);  // one view for both eyes
        VRProperties()->SetFloatProperty(c, Prop_UserHeadToEyeDepthMeters_Float, 0.0f);
        VRProperties()->SetFloatProperty(c, Prop_DisplayFrequency_Float, hz_);
        VRProperties()->SetFloatProperty(c, Prop_SecondsFromVsyncToPhotons_Float, 0.0f);
        VRProperties()->SetBoolProperty(c, Prop_IsOnDesktop_Bool, true);
        VRProperties()->SetBoolProperty(c, Prop_DisplayDebugMode_Bool, true);
        VRProperties()->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, 0x50524C58);
        if (uint64_t luid = strongestAdapterLuid())
            VRProperties()->SetUint64Property(c, Prop_GraphicsAdapterLuid_Uint64, luid);
        return VRInitError_None;
    }
    void Deactivate() override { id_ = k_unTrackedDeviceIndexInvalid; }
    void EnterStandby() override {}
    void* GetComponent(const char* name) override {
        if (std::strcmp(name, IVRDisplayComponent_Version) == 0) return static_cast<IVRDisplayComponent*>(this);
        return nullptr;
    }
    void DebugRequest(const char*, char* response, uint32_t size) override {
        if (size) response[0] = 0;
    }
    DriverPose_t GetPose() override { return makePose(restPose(-1), true); }

    // The whole main screen. Both eyes are drawn over all of it, so it shows a single,
    // normal-looking view.
    void GetWindowBounds(int32_t* x, int32_t* y, uint32_t* w, uint32_t* h) override {
        *x = x_;
        *y = y_;
        *w = width_;
        *h = height_;
    }
    bool IsDisplayOnDesktop() override { return true; }
    bool IsDisplayRealDisplay() override { return false; }
    void GetRecommendedRenderTargetSize(uint32_t* w, uint32_t* h) override {
        *w = width_;
        *h = height_;
    }
    void GetEyeOutputViewport(EVREye, uint32_t* x, uint32_t* y, uint32_t* w, uint32_t* h) override {
        *x = 0;
        *y = 0;
        *w = width_;
        *h = height_;
    }
    void GetProjectionRaw(EVREye, float* left, float* right, float* top, float* bottom) override {
        // 100 degrees across, matching the window's shape.
        const float halfW = std::tan(50.0f * 3.14159265f / 180.0f);
        const float halfH = halfW * float(height_) / float(width_);
        *left = -halfW;
        *right = halfW;
        *top = -halfH;
        *bottom = halfH;
    }
    DistortionCoordinates_t ComputeDistortion(EVREye, float u, float v) override {
        DistortionCoordinates_t d;
        d.rfRed[0] = d.rfGreen[0] = d.rfBlue[0] = u;
        d.rfRed[1] = d.rfGreen[1] = d.rfBlue[1] = v;
        return d;
    }
    bool ComputeInverseDistortion(HmdVector2_t*, EVREye, uint32_t, float, float) override { return false; }

    void update(const vrlink::State* s) {
        if (id_ == k_unTrackedDeviceIndexInvalid) return;
        DriverPose_t pose = makePose(s ? s->head : restPose(-1), true);
        VRServerDriverHost()->TrackedDevicePoseUpdated(id_, pose, sizeof(pose));
    }

private:
    int32_t x_ = 0, y_ = 0;
    uint32_t width_ = 1920, height_ = 1080;
    float hz_ = 60.0f;
    uint32_t id_ = k_unTrackedDeviceIndexInvalid;
};

// --- the controllers -----------------------------------------------------------

class Controller : public ITrackedDeviceServerDriver {
public:
    bool owns(VRInputComponentHandle_t haptic) const { return haptic && haptic == haptic_; }
    explicit Controller(int hand) : hand_(hand) {
        patchVtable(static_cast<ITrackedDeviceServerDriver*>(this), 6, kSlotGetPose,
                    reinterpret_cast<void*>(&msvcGetPose<Controller>));
    }

    EVRInitError Activate(uint32_t id) override {
        id_ = id;
        const bool left = hand_ == 0;
        PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(id);
        VRProperties()->SetStringProperty(c, Prop_ModelNumber_String, left ? "Parallax Hand (Left)" : "Parallax Hand (Right)");
        VRProperties()->SetStringProperty(c, Prop_ManufacturerName_String, "Parallax");
        VRProperties()->SetStringProperty(c, Prop_TrackingSystemName_String, "parallax");
        VRProperties()->SetInt32Property(c, Prop_ControllerRoleHint_Int32,
                                         left ? TrackedControllerRole_LeftHand : TrackedControllerRole_RightHand);
        // Use the Touch controller profile that comes with SteamVR, so games already
        // have bindings for these controllers.
        VRProperties()->SetStringProperty(c, Prop_ControllerType_String, "oculus_touch");
        VRProperties()->SetStringProperty(c, Prop_InputProfilePath_String, "{oculus}/input/touch_profile.json");
        VRProperties()->SetStringProperty(c, Prop_RenderModelName_String,
                                          left ? "oculus_cv1_controller_left" : "oculus_cv1_controller_right");

        IVRDriverInput* in = VRDriverInput();
        in->CreateBooleanComponent(c, left ? "/input/x/click" : "/input/a/click", &primary_);
        in->CreateBooleanComponent(c, left ? "/input/x/touch" : "/input/a/touch", &primaryTouch_);
        in->CreateBooleanComponent(c, left ? "/input/y/click" : "/input/b/click", &secondary_);
        in->CreateBooleanComponent(c, left ? "/input/y/touch" : "/input/b/touch", &secondaryTouch_);
        in->CreateBooleanComponent(c, "/input/system/click", &menu_);
        in->CreateScalarComponent(c, "/input/trigger/value", &trigger_, VRScalarType_Absolute, VRScalarUnits_NormalizedOneSided);
        in->CreateBooleanComponent(c, "/input/trigger/click", &triggerClick_);
        in->CreateBooleanComponent(c, "/input/trigger/touch", &triggerTouch_);
        in->CreateScalarComponent(c, "/input/grip/value", &grip_, VRScalarType_Absolute, VRScalarUnits_NormalizedOneSided);
        in->CreateBooleanComponent(c, "/input/grip/touch", &gripTouch_);
        in->CreateScalarComponent(c, "/input/joystick/x", &stickX_, VRScalarType_Absolute, VRScalarUnits_NormalizedTwoSided);
        in->CreateScalarComponent(c, "/input/joystick/y", &stickY_, VRScalarType_Absolute, VRScalarUnits_NormalizedTwoSided);
        in->CreateBooleanComponent(c, "/input/joystick/click", &stickClick_);
        in->CreateBooleanComponent(c, "/input/joystick/touch", &stickTouch_);
        in->CreateHapticComponent(c, "/output/haptic", &haptic_);
        return VRInitError_None;
    }
    void Deactivate() override { id_ = k_unTrackedDeviceIndexInvalid; }
    void EnterStandby() override {}
    void* GetComponent(const char*) override { return nullptr; }
    void DebugRequest(const char*, char* response, uint32_t size) override {
        if (size) response[0] = 0;
    }
    DriverPose_t GetPose() override { return makePose(restPose(hand_), true); }

    void update(const vrlink::State* s) {
        if (id_ == k_unTrackedDeviceIndexInvalid) return;
        vrlink::Hand h = {};
        if (s) h = s->hands[hand_];
        else h.pose = restPose(hand_);
        DriverPose_t pose = makePose(h.pose, true);
        VRServerDriverHost()->TrackedDevicePoseUpdated(id_, pose, sizeof(pose));

        IVRDriverInput* in = VRDriverInput();
        auto b = [&](VRInputComponentHandle_t c, bool v) { in->UpdateBooleanComponent(c, v, 0); };
        auto f = [&](VRInputComponentHandle_t c, float v) { in->UpdateScalarComponent(c, v, 0); };
        const uint32_t bits = h.buttons;
        b(primary_, bits & vrlink::kPrimary);
        b(primaryTouch_, bits & vrlink::kPrimary);
        b(secondary_, bits & vrlink::kSecondary);
        b(secondaryTouch_, bits & vrlink::kSecondary);
        b(menu_, bits & vrlink::kMenu);
        const float trig = (bits & vrlink::kTrigger) ? 1.0f : h.trigger;
        const float grip = (bits & vrlink::kGrip) ? 1.0f : h.grip;
        f(trigger_, trig);
        b(triggerClick_, trig > 0.8f);
        b(triggerTouch_, trig > 0.05f);
        f(grip_, grip);
        b(gripTouch_, grip > 0.05f);
        f(stickX_, h.stick[0]);
        f(stickY_, h.stick[1]);
        b(stickClick_, bits & vrlink::kStickClick);
        b(stickTouch_, h.stick[0] != 0 || h.stick[1] != 0);
    }

private:
    int hand_;
    uint32_t id_ = k_unTrackedDeviceIndexInvalid;
    VRInputComponentHandle_t primary_{}, primaryTouch_{}, secondary_{}, secondaryTouch_{}, menu_{}, trigger_{},
        triggerClick_{}, triggerTouch_{}, grip_{}, gripTouch_{}, stickX_{}, stickY_{}, stickClick_{}, stickTouch_{},
        haptic_{};
};

// --- the provider ----------------------------------------------------------------

class Provider : public IServerTrackedDeviceProvider {
public:
    EVRInitError Init(IVRDriverContext* context) override {
        VR_INIT_SERVER_DRIVER_CONTEXT(context);
        gLink.open();
        VRServerDriverHost()->TrackedDeviceAdded("PRLX-HMD-0001", TrackedDeviceClass_HMD, &headset_);
        VRServerDriverHost()->TrackedDeviceAdded("PRLX-HAND-L", TrackedDeviceClass_Controller, &left_);
        VRServerDriverHost()->TrackedDeviceAdded("PRLX-HAND-R", TrackedDeviceClass_Controller, &right_);
        running_ = true;
        thread_ = std::thread([this] { poseLoop(); });
        return VRInitError_None;
    }
    void Cleanup() override {
        running_ = false;
        if (thread_.joinable()) thread_.join();
        gLink.close();
        VR_CLEANUP_SERVER_DRIVER_CONTEXT();
    }
    const char* const* GetInterfaceVersions() override { return k_InterfaceVersions; }
    void RunFrame() override {
        VREvent_t e;
        while (VRServerDriverHost()->PollNextEvent(&e, sizeof(e))) {
            if (e.eventType != VREvent_Input_HapticVibration) continue;
            if (left_.owns(e.data.hapticVibration.componentHandle)) gLink.buzzed(0);
            if (right_.owns(e.data.hapticVibration.componentHandle)) gLink.buzzed(1);
        }
    }
    bool ShouldBlockStandbyMode() override { return false; }
    void EnterStandby() override {}
    void LeaveStandby() override {}

private:
    void poseLoop() {
        while (running_) {
            vrlink::State s;
            const bool live = gLink.read(s);
            headset_.update(live ? &s : nullptr);
            left_.update(live ? &s : nullptr);
            right_.update(live ? &s : nullptr);
            Sleep(4);  // about 250 updates a second
        }
    }

    Headset headset_;
    Controller left_{0}, right_{1};
    std::atomic<bool> running_{false};
    std::thread thread_;
};

Provider gProvider;

} // namespace

extern "C" __declspec(dllexport) void* HmdDriverFactory(const char* interfaceName, int* returnCode) {
    if (std::strcmp(interfaceName, IServerTrackedDeviceProvider_Version) == 0) return &gProvider;
    if (returnCode) *returnCode = VRInitError_Init_InterfaceNotFound;
    return nullptr;
}
