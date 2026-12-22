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
float body[3], vel[3], last[2][3]; bool touch[2]; float hist[12][3]; int hi; float air;
float backMax, upMax;
void step(float dt) {
    float hp[2][3]; bool any = false; float mv[3] = {0, 0, 0}; int n = 0;
    float ground = 1.1f - vr.handDrop_ - vr.armDrop_;
    for (int h = 0; h < 2; ++h) {
        for (int i = 0; i < 3; ++i) hp[h][i] = vr.shared_->hands[h].pose.pos[i] + body[i];
        bool below = hp[h][1] - 2 * 9.8f * dt * dt < ground;  // the game looks a little further down too
        if (below && touch[h]) { for (int i = 0; i < 3; ++i) mv[i] += last[h][i] - hp[h][i]; n++; any = true; }
        else if (below) { mv[1] += ground - hp[h][1]; n++; any = true; }
    }
    if (n == 2) for (float& m : mv) m /= 2;
    float v[3];
    if (any) { for (int i = 0; i < 3; ++i) body[i] += mv[i], v[i] = mv[i] / dt; air = 0; }
    else { vel[1] -= 9.8f * dt; for (int i = 0; i < 3; ++i) body[i] += vel[i] * dt, v[i] = vel[i]; if (body[1] < 0) body[1] = 0, vel[1] = 0; }
    for (int i = 0; i < 3; ++i) hist[hi][i] = v[i]; hi = (hi + 1) % 12;
    for (int h = 0; h < 2; ++h) { for (int i = 0; i < 3; ++i) last[h][i] = vr.shared_->hands[h].pose.pos[i] + body[i];
        bool below = last[h][1] - 2 * 9.8f * dt * dt < ground; touch[h] = below; if (below) last[h][1] = ground; }
    if (any) { float a[3] = {0, 0, 0}; for (auto& x : hist) for (int i = 0; i < 3; ++i) a[i] += x[i] / 12;
        float m = std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]); for (int i = 0; i < 3; ++i) vel[i] = m > 0.4f ? std::min(1.1f*m, 6.5f) * a[i] / m : 0; }
    backMax = std::max(backMax, vel[2]); upMax = std::max(upMax, vel[1]);
}
int main(int, char** v) {
    const int side = atoi(v[2]); FILE* f = fopen(v[3], "rb"); const double T = atof(v[4]);
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; vr.setJoyCons(&j); vr.setGorillaMode(true);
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
