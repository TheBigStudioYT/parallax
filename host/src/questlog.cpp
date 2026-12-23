#include "questlog.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "joycon.h"
#include "library.h"
// (The header is meant for C: on Windows it would define its own bool.)
#pragma push_macro("__WIN32")
#undef __WIN32
#include "openvr_capi.h"
#pragma pop_macro("__WIN32")
#include "resource_ids.h"

namespace {
// openvr_api.dll (Valve, BSD 3-Clause) is embedded: it finds and talks to SteamVR.
struct Api {
    HMODULE dll = nullptr;
    uint32_t (*init)(EVRInitError*, EVRApplicationType, const char*) = nullptr;
    void (*shutdown)() = nullptr;
    intptr_t (*get)(const char*, EVRInitError*) = nullptr;
    const char* (*describe)(EVRInitError) = nullptr;

    bool load() {
        if (dll) return true;
        const std::wstring path = library::rootFolder() + L"\\openvr_api.dll";
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_OPENVR_API_DLL), RT_RCDATA);
        HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
        const void* bytes = g ? LockResource(g) : nullptr;
        const DWORD size = r ? SizeofResource(nullptr, r) : 0;
        if (!bytes) return false;
        HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {  // (in use = written before: fine)
            DWORD wrote = 0;
            WriteFile(f, bytes, size, &wrote, nullptr);
            CloseHandle(f);
        }
        dll = LoadLibraryW(path.c_str());
        if (!dll) return false;
        auto find = [&](auto& fn, const char* name) { fn = reinterpret_cast<std::decay_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(dll, name))); };
        find(init, "VR_InitInternal2");
        find(shutdown, "VR_ShutdownInternal");
        find(get, "VR_GetGenericInterface");
        find(describe, "VR_GetVRInitErrorAsEnglishDescription");
        return init && shutdown && get && describe;
    }
};

void put16(std::vector<uint8_t>& v, float x) {
    const int i = int(std::lround(std::clamp(x, -32767.0f, 32767.0f)));
    v.push_back(uint8_t(i & 255));
    v.push_back(uint8_t((i >> 8) & 255));
}

// Position and rotation out of SteamVR's 3x4 matrix.
void putPose(std::vector<uint8_t>& v, const HmdMatrix34_t& m) {
    for (int i = 0; i < 3; ++i) put16(v, m.m[i][3] * 10000.0f);
    float q[4] = {std::sqrt(std::max(0.0f, 1 + m.m[0][0] + m.m[1][1] + m.m[2][2])) / 2,
                  std::sqrt(std::max(0.0f, 1 + m.m[0][0] - m.m[1][1] - m.m[2][2])) / 2,
                  std::sqrt(std::max(0.0f, 1 - m.m[0][0] + m.m[1][1] - m.m[2][2])) / 2,
                  std::sqrt(std::max(0.0f, 1 - m.m[0][0] - m.m[1][1] + m.m[2][2])) / 2};
    q[1] = std::copysign(q[1], m.m[2][1] - m.m[1][2]);
    q[2] = std::copysign(q[2], m.m[0][2] - m.m[2][0]);
    q[3] = std::copysign(q[3], m.m[1][0] - m.m[0][1]);
    for (float x : q) put16(v, x * 32767.0f);
}
}  // namespace

void QuestLog::connect() {
    if (running_) return;
    if (thread_.joinable()) thread_.join();
    running_ = true;
    thread_ = std::thread([this] { run(); });
}

void QuestLog::disconnect() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    status_ = Status{};
}

QuestLog::Status QuestLog::status() {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void QuestLog::startRecording(double begin) {
    std::lock_guard<std::mutex> lock(mutex_);
    record_.clear();
    record_.reserve(kEntry * 60 * 400);
    begin_ = begin;
    recording_ = true;
}

std::vector<uint8_t> QuestLog::stopRecording() {
    std::lock_guard<std::mutex> lock(mutex_);
    recording_ = false;
    return std::exchange(record_, {});
}

void QuestLog::run() {
    static Api api;
    VR_IVRSystem_FnTable* vr = nullptr;
    auto problem = [&](const std::string& what) {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = Status{};
        status_.problem = what;
    };
    auto leave = [&] {
        if (vr) api.shutdown();
        vr = nullptr;
    };
    if (!api.load()) {
        problem("Couldn't load Valve's openvr_api.dll.");
        running_ = false;
        return;
    }
    double next = JoyCons::nowSeconds();
    while (running_) {
        if (!vr) {
            // As a background app: it never starts SteamVR, it only joins one that's running.
            EVRInitError error = EVRInitError_VRInitError_None;
            api.init(&error, EVRApplicationType_VRApplication_Background, nullptr);
            if (error == EVRInitError_VRInitError_None)
                vr = reinterpret_cast<VR_IVRSystem_FnTable*>(api.get((std::string("FnTable:") + IVRSystem_Version).c_str(), &error));
            if (!vr || error != EVRInitError_VRInitError_None) {
                if (vr || error == EVRInitError_VRInitError_None) api.shutdown();
                vr = nullptr;
                problem(error == EVRInitError_VRInitError_Init_NoServerForBackgroundApp ? "" : api.describe(error));
                for (int i = 0; i < 12 && running_; ++i) Sleep(100);
                continue;
            }
            std::lock_guard<std::mutex> lock(mutex_);
            status_ = Status{};
            status_.steamVr = true;
            char b[128] = {};
            vr->GetStringTrackedDeviceProperty(0, ETrackedDeviceProperty_Prop_TrackingSystemName_String, b, sizeof(b), nullptr);
            status_.parallax = std::strcmp(b, "parallax") == 0;
            vr->GetStringTrackedDeviceProperty(0, ETrackedDeviceProperty_Prop_ModelNumber_String, b, sizeof(b), nullptr);
            status_.name = b;
            next = JoyCons::nowSeconds();
        }
        VREvent_t event;
        bool quit = false;
        while (vr->PollNextEvent(&event, sizeof(event))) quit |= event.eventType == EVREventType_VREvent_Quit;
        if (quit) {  // SteamVR is closing: let go of it, or it waits for us
            vr->AcknowledgeQuit_Exiting();
            leave();
            problem("");
            for (int i = 0; i < 40 && running_; ++i) Sleep(100);
            continue;
        }

        TrackedDevicePose_t pose[k_unMaxTrackedDeviceCount];
        vr->GetDeviceToAbsoluteTrackingPose(ETrackingUniverseOrigin_TrackingUniverseStanding, 0, pose, k_unMaxTrackedDeviceCount);
        const double now = JoyCons::nowSeconds();
        const TrackedDeviceIndex_t index[3] = {0, vr->GetTrackedDeviceIndexForControllerRole(ETrackedControllerRole_TrackedControllerRole_LeftHand),
                                               vr->GetTrackedDeviceIndexForControllerRole(ETrackedControllerRole_TrackedControllerRole_RightHand)};
        bool seen[3];
        for (int i = 0; i < 3; ++i)
            seen[i] = index[i] < k_unMaxTrackedDeviceCount && pose[index[i]].bPoseIsValid &&
                      pose[index[i]].eTrackingResult == ETrackingResult_TrackingResult_Running_OK;
        uint8_t squeeze[4] = {0, 0, 0, 0};
        for (int h = 0; h < 2; ++h) {
            VRControllerState_t state{};
            if (seen[h + 1] && vr->GetControllerState(index[h + 1], &state, sizeof(state))) {
                squeeze[h * 2] = uint8_t(std::clamp(state.rAxis[1].x, 0.0f, 1.0f) * 255);
                squeeze[h * 2 + 1] = uint8_t(std::clamp(state.rAxis[2].x, 0.0f, 1.0f) * 255);
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            status_.headset = seen[0], status_.left = seen[1], status_.right = seen[2];
            if (recording_) {
                const uint32_t us = uint32_t(std::max(0.0, now - begin_) * 1e6);
                for (int i = 0; i < 4; ++i) record_.push_back(uint8_t(us >> (8 * i)));
                static const HmdMatrix34_t kNone{};
                for (int i = 0; i < 3; ++i) putPose(record_, seen[i] ? pose[index[i]].mDeviceToAbsoluteTracking : kNone);
                record_.push_back(uint8_t(seen[0] | seen[1] << 1 | seen[2] << 2));
                record_.insert(record_.end(), squeeze, squeeze + 4);
            }
        }
        next = std::max(next + 1 / 60.0, now - 0.05);
        while (running_ && JoyCons::nowSeconds() < next) Sleep(1);
    }
    leave();
}
