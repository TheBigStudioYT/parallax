// Real wrists: they roll while they swing, and tip past straight down. Runs with the triggers
// held for a while and watches where each hand ends up pointing. The left hand is easy, the
// right one tips further and rolls. usage: wrist_test.exe
#define private public
#include "vrcontrol.h"
#undef private
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
JoyCons j; VrControl vr;
#include "gtag_rules.h"
struct Wrist { float mid, swing, roll, rollSwing; };  // degrees
float turned(int h) {  // where the hand itself points when its controller is level and ahead (degrees, + = right)
    const auto& q = vr.shared_->hands[h].pose.rot; const float x = -2 * (q[1] * q[3] + q[0] * q[2]), z = -(1 - 2 * (q[1] * q[1] + q[2] * q[2])); return std::atan2(x, -z) * 57.3f;
}
void feed(const Wrist w[2], double t, bool run) {
    std::lock_guard<std::mutex> l(j.mutex_);
    for (int h = 0; h < 2; ++h) {
        const float a = float(6.2832 * 1.3 * t) + 3.1416f * h, tip = run ? w[h].mid - w[h].swing * std::cos(a) : 0, in = run ? w[h].roll - w[h].rollSwing * std::cos(a) : 0;
        const float p = -tip / 114.6f, r = (h ? 1 : -1) * in / 114.6f, cp = std::cos(p), sp = std::sin(p), cr = std::cos(r), sr = std::sin(r); auto& s = j.states_[h];
        s.rot[0] = cp * cr; s.rot[1] = sp * cr; s.rot[2] = -sp * sr; s.rot[3] = cp * sr;  // tip, then roll about where it points
        s.connected = true; s.time = GetTickCount64(); s.epoch = 1; s.buttons = run ? (h ? JoyCons::kZR : JoyCons::kZL) : 0;
    }
}
int main(int argc, char** argv) {
    const double T = argc > 1 ? atof(argv[1]) : 10; const int only = argc > 2 ? atoi(argv[2]) : -1;
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr); j.running_ = true;
    vr.setJoyCons(&j); vr.setGorillaMode(true); vr.setTurnArms(true, 1.5f, ArmLayers{}); if (!vr.start(w)) return 1;
    const struct { const char* name; Wrist w[2]; } cases[] = {
        {"both easy (tip 60, no roll)", {{25, 35, 0, 0}, {25, 35, 0, 0}}},
        {"right tips to 110", {{25, 35, 0, 0}, {50, 60, 0, 0}}},
        {"right rolls in 30", {{25, 35, 0, 0}, {25, 35, 30, 0}}},
        {"right tips to 110 and rolls in 30", {{25, 35, 0, 0}, {50, 60, 30, 0}}},
        {"both tip to 100, roll 20-40", {{45, 55, 30, 10}, {45, 55, 30, 10}}},
    };
    for (const auto& c : cases) {
        if (only >= 0 && &c != &cases[only]) continue;
        double last = JoyCons::nowSeconds(); const double begin = last; vr.recenter(); float err[2] = {0, 0}, sway[2] = {0, 0}; double told = 0;
        for (;;) { const double now = JoyCons::nowSeconds(), t = now - begin; if (t > T + 1.5) break;
            feed(c.w, t - 1, t > 1 && t < T + 1); if (t < .6) vr.recenter(), body[0] = body[1] = body[2] = 0; step(float(now - last)); last = now;
            if (t > 6 && t < T + 1) for (int h = 0; h < 2; ++h) sway[h] = std::max(sway[h], std::fabs(vr.armHeading(h)));
            if (t > T + 1.3) for (int h = 0; h < 2; ++h) err[h] = turned(h); (void)told; Sleep(3); }
        printf("%-36s after %.0f s of running, held level again the hands point: left %+4.0f, right %+4.0f deg | arms swayed up to %.0f / %.0f deg | ran %.0f m, %+.0f deg off\n", c.name, T, err[0], err[1], sway[0], sway[1], std::hypot(body[0], body[2]), std::atan2(body[0], -body[2]) * 57.3);
    }
    vr.stop();
}
