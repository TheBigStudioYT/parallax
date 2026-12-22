#define private public
#include "vrcontrol.h"
#undef private
#include <cstdio>
#include <cmath>
JoyCons j; VrControl vr;
void pose(float deg, bool press, int ms) {
    float a = deg * 3.14159265f / 180;
    for (int t = 0; t < ms; t += 5) {
        { std::lock_guard<std::mutex> l(j.mutex_); auto& st = j.states_[1];
          st.connected = true; st.time = GetTickCount64(); st.ps4 = true;
          st.rot[0] = std::cos(a / 2); st.rot[1] = std::sin(a / 2); st.rot[2] = st.rot[3] = 0;
          st.buttons = press ? JoyCons::kZR : 0; }
        Sleep(5);
    }
}
int main() {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; vr.setJoyCons(&j); vr.setArmDrop(0.35f);
    if (!vr.start(w)) return 1;
    auto& P = vr.shared_->hands[1].pose;
    pose(0, false, 400);  // connect pointing forward (recentres)
    for (int gt = 0; gt < 2; ++gt) {
        vr.setGorillaMode(gt);
        printf("%s (head at 1.10 m, shoulder at 0.45 m):\n", gt ? "Gorilla Tag mode" : "normal");
        for (float d : {-90.f, -60.f, -40.f, -20.f, 0.f, 20.f}) { pose(d, false, 400); printf("  controller %+4.0f deg: hand %.2f m out in front, %.2f m high\n", d, -P.pos[2], P.pos[1]); }
    }
    // press from hovering: vertical speed
    pose(-50, false, 500);
    LARGE_INTEGER fq, t; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&t);
    double lt = double(t.QuadPart) / fq.QuadPart; float y0 = P.pos[1], last = y0, vmax = 0;
    for (int i = 0; i < 80; ++i) { pose(-50, true, 5); QueryPerformanceCounter(&t); double nt = double(t.QuadPart) / fq.QuadPart; float y = P.pos[1]; if (nt - lt > 0.015) { vmax = std::max(vmax, float((last - y) / (nt - lt))); last = y; lt = nt; } }
    printf("press: from %.2f m to %.2f m, down at up to %.1f m/s\n", y0, P.pos[1], vmax);
    vr.stop();
}
