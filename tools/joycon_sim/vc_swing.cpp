// End to end, in real time: gen_swing.py reports -> JoyCons -> VrControl -> the hand poses the
// SteamVR driver reads -> a copy of Gorilla Tag's movement rules (see row.cpp).
// usage: vc_swing.exe name side reports.bin seconds
#define private public
#include "vrcontrol.h"
#undef private
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
JoyCons j; VrControl vr;
#include "gtag_rules.h"
int main(int, char** v) {
    const int side = atoi(v[2]); FILE* f = fopen(v[3], "rb"); const double T = atof(v[4]);
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; vr.setJoyCons(&j); vr.setGorillaMode(true); vr.setTurnArms(getenv("TURN") != nullptr, 1.5f, ArmLayers{});
    if (!vr.start(w)) return 1;
    uint8_t r[49]; double due = JoyCons::nowSeconds(), begin = due, lastStep = due; bool centred = false;
    float farthest = 0, rest[3] = {}, lastPos = 0; int changes = 0, loops = 0; float jump = 0;
    auto& P = vr.shared_->hands[side].pose;
    while (JoyCons::nowSeconds() - begin < T) {
        const double t = JoyCons::nowSeconds();
        if (t >= due) { if (fread(r, 1, 49, f) != 49) break; j.handleReport(side, r, 49); due += 0.015; }
        if (!centred && t - begin > 1) { vr.recenter(); centred = true; for (int i = 0; i < 3; ++i) body[i] = vel[i] = 0; backMax = upMax = 0; }
        if (t - lastStep >= 0.011) {  // a game at about 90 Hz
            const float x = P.pos[2]; if (x != lastPos) ++changes; ++loops; jump = std::max(jump, std::fabs(x - lastPos)); lastPos = x;
            step(float(t - lastStep)); lastStep = t;
            if (t - begin > 1.3 && !rest[1]) for (int i = 0; i < 3; ++i) rest[i] = P.pos[i];
            if (rest[1]) farthest = std::max(farthest, float(std::hypot(P.pos[0] - rest[0], P.pos[1] - rest[1], P.pos[2] - rest[2])));
        }
        Sleep(1);
    }
    printf("%-9s moved %5.1f m, heading %+4.0f deg, backward at most %.2f m/s, up at most %.2f m/s | hand strays up to %.2f m | hand moved in %d%% of frames\n",
           v[1], std::hypot(body[0], body[2]), std::atan2(-body[0], -body[2]) * 57.3, backMax, upMax, farthest, changes * 100 / std::max(1, loops));
    vr.stop();
}
