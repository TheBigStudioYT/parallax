#define private public
#include "vrcontrol.h"
#include "mocap.h"
#undef private
#include <cstdio>
#include <cmath>
JoyCons j; VrControl vr; Mocap m;
void frame(float u, float v, bool press, float yawDeg, bool lit) {
    float y = yawDeg * 3.14159265f / 180;
    { std::lock_guard<std::mutex> l(j.mutex_); auto& st = j.states_[1];
      st.connected = true; st.time = GetTickCount64(); st.ps4 = true;
      st.rot[0] = std::cos(y / 2); st.rot[1] = 0; st.rot[2] = std::sin(y / 2); st.rot[3] = 0; st.buttons = press ? JoyCons::kZR : 0; }
    { std::lock_guard<std::mutex> l(m.mutex_); auto& L = m.lights_[1];
      if (lit) { L.seen = true; L.time = GetTickCount64(); L.u = u; L.v = v; L.size = 0.03f; } else L.seen = false; }
}
int main() {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; m.running_ = true; vr.setJoyCons(&j); vr.setMocap(&m); vr.setGorillaMode(true);
    if (!vr.start(w)) return 1;
    auto& H = vr.shared_->hands[1].pose;
    frame(0.5f, 0.3f, false, 0, true); Sleep(400);
    frame(0.5f, 0.3f, false, 0, true); Sleep(400);  // (connect + centre)
    const float ground = 1.1f - vr.handDrop_;
    auto show = [&](const char* what) {
        float f[3]; float q[4] = {H.rot[0], H.rot[1], H.rot[2], H.rot[3]};
        // forward of the hand rotation
        f[0] = -2 * (q[1] * q[3] + q[0] * q[2]); f[2] = -(1 - 2 * (q[1] * q[1] + q[2] * q[2]));
        printf("%-44s hand x %+.2f, height above ground %+.2f, forward %.2f; hand faces %+.0f deg\n", what, H.pos[0], H.pos[1] - ground, -H.pos[2], std::atan2(-f[0], -f[2]) * 57.3);
    };
    show("light high in the picture");
    for (int i = 0; i <= 30; ++i) { frame(0.5f, 0.3f + i * 0.015f, false, 0, true); Sleep(33); }
    show("light moved down, trigger NOT held");
    for (int i = 0; i <= 30; ++i) { frame(0.5f, 0.3f + i * 0.015f, true, 0, true); Sleep(33); }
    show("same, trigger held");
    for (int i = 0; i <= 20; ++i) { frame(0.5f - i * 0.01f, 0.4f, false, 30, true); Sleep(33); }
    show("light moved right in the picture, pad turned");
    frame(0.3f, 0.4f, false, 30, false); Sleep(500);
    show("light out of view (controller's own arm)");
    vr.stop();
}
