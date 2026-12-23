// Stands in for Valve's openvr_api.dll in tests: a pretend Quest whose hands walk by turns.
// C:\quest.txt: 0 = SteamVR isn't running, 1 = headset on, 2 = headset taken off.
#undef __WIN32
#include "openvr_capi.h"
#define __WIN32 1
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
static int mode() { int m = 0; if (FILE* f = fopen("C:\\quest.txt", "r")) { if (fscanf(f, "%d", &m) != 1) m = 0; fclose(f); } return m; }
static void set(HmdMatrix34_t& m, float x, float y, float z, float tip) {
    const float c = std::cos(tip), s = std::sin(tip); const float r[3][4] = {{1, 0, 0, x}, {0, c, s, y}, {0, -s, c, z}}; std::memcpy(m.m, r, sizeof(r));  // tip: nose down
}
static void OPENVR_FNTABLE_CALLTYPE poses(ETrackingUniverseOrigin, float, TrackedDevicePose_t* p, uint32_t n) {
    std::memset(p, 0, n * sizeof(*p)); LARGE_INTEGER a, f; QueryPerformanceCounter(&a); QueryPerformanceFrequency(&f); const float t = float(double(a.QuadPart) / double(f.QuadPart));
    for (int i = 0; i < 3; ++i) { p[i].bPoseIsValid = mode() == 1; p[i].eTrackingResult = ETrackingResult_TrackingResult_Running_OK; }
    set(p[0].mDeviceToAbsoluteTracking, 0, 1.6f, 0, 0);
    for (int h = 0; h < 2; ++h) { const float w = 6.2832f * t + 3.1416f * h; set(p[2 - h].mDeviceToAbsoluteTracking, h ? .2f : -.2f, 1.1f + .1f * std::cos(w), -.2f + .25f * std::sin(w), .5f * std::sin(w)); }
}
static TrackedDeviceIndex_t OPENVR_FNTABLE_CALLTYPE role(ETrackedControllerRole r) { return r == 1 ? 2 : 1; }
static uint32_t OPENVR_FNTABLE_CALLTYPE text(TrackedDeviceIndex_t, ETrackedDeviceProperty p, char* b, uint32_t n, ETrackedPropertyError*) { const char* s = p == 1000 ? "oculus" : "Pretend Quest 3"; strncpy(b, s, n); return uint32_t(strlen(s) + 1); }
static bool OPENVR_FNTABLE_CALLTYPE event(VREvent_t* e, uint32_t) { static bool told; if (mode() == 0 && !told) { told = true; e->eventType = 700; return true; } if (mode()) told = false; return false; }
static bool OPENVR_FNTABLE_CALLTYPE buttons(TrackedDeviceIndex_t i, VRControllerState_t* s, uint32_t) { s->rAxis[1].x = i == 2 ? .5f : 0; return true; }
static void OPENVR_FNTABLE_CALLTYPE bye() {}
static VR_IVRSystem_FnTable table;
extern "C" {
__declspec(dllexport) uint32_t VR_InitInternal2(EVRInitError* e, EVRApplicationType, const char*) { *e = mode() ? EVRInitError_VRInitError_None : EVRInitError_VRInitError_Init_NoServerForBackgroundApp; return 1; }
__declspec(dllexport) void VR_ShutdownInternal() {}
__declspec(dllexport) const char* VR_GetVRInitErrorAsEnglishDescription(EVRInitError) { return "pretend error"; }
__declspec(dllexport) intptr_t VR_GetGenericInterface(const char* n, EVRInitError* e) {
    *e = strcmp(n, "FnTable:IVRSystem_026") ? EVRInitError_VRInitError_Init_InterfaceNotFound : EVRInitError_VRInitError_None;
    table.GetDeviceToAbsoluteTrackingPose = poses; table.GetTrackedDeviceIndexForControllerRole = role; table.GetStringTrackedDeviceProperty = text; table.PollNextEvent = event; table.GetControllerState = buttons; table.AcknowledgeQuit_Exiting = bye; return *e ? 0 : reinterpret_cast<intptr_t>(&table);
}
}
