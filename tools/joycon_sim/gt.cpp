// Gorilla Tag stroke: trigger held while swinging down/back, released while swinging forward.
#define private public
#include "vrcontrol.h"
#undef private
#include <cstdio>
#include <cmath>
int main(int argc, char** argv) {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    JoyCons j; j.running_ = true;
    VrControl vr; vr.setJoyCons(&j); vr.setGorillaMode(argc > 1);
    if (!vr.start(w)) return 1;
    for (int i = 0; i < 600; ++i) {  // 6 s, 10 ms steps; 2 s strokes
        float t = i * 0.01f, ph = std::fmod(t, 2.0f);
        bool down = ph < 1.0f;                                   // first half: press and pull back
        float a = down ? -15 - 55 * ph : -70 + 55 * (ph - 1);   // degrees below level
        a *= 3.14159265f / 180;
        {
            std::lock_guard<std::mutex> lock(j.mutex_);
            auto& st = j.states_[1];
            st.connected = true; st.time = GetTickCount64(); st.ps4 = true;
            st.rot[0] = std::cos(a / 2); st.rot[1] = std::sin(a / 2); st.rot[2] = st.rot[3] = 0;
            st.buttons = (down && i > 100) ? JoyCons::kZR : 0;
        }
        Sleep(10);
        auto& P = vr.shared_->hands[1];
        if (i > 200 && i % 5 == 0) printf("t=%.1f %-8s hand height %.2f m  forward %.2f m  grip %s\n", t, down ? "PRESS" : "release", P.pose.pos[1], -P.pose.pos[2], (P.buttons & vrlink::kGrip) ? "yes" : "no");
    }
    vr.stop();
}
