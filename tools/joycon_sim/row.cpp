// Rowing strokes through a copy of GorillaLocomotion's rules on flat ground:
// a hand below the ground sticks; the body moves by minus its motion; leaving the
// ground with fast average body speed launches (jumpMultiplier 1.1, velocityLimit 0.4).
#define private public
#include "vrcontrol.h"
#undef private
#include <cstdio>
#include <cstdlib>
#include <cmath>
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
void pose(float tipDeg, float yawDeg, bool press, int ms) {
    for (int t = 0; t < ms; t += 5) {
        float p = -tipDeg * 3.14159265f / 180, y = yawDeg * 3.14159265f / 180;
        float qy[4] = {std::cos(y / 2), 0, std::sin(y / 2), 0}, qp[4] = {std::cos(p / 2), std::sin(p / 2), 0, 0};
        float q[4] = {qy[0]*qp[0], qy[0]*qp[1], qy[2]*qp[0], -qy[2]*qp[1]};
        { std::lock_guard<std::mutex> l(j.mutex_); for (int h = 0; h < 2; ++h) { auto& st = j.states_[h];
          st.connected = true; st.time = GetTickCount64(); st.ps4 = true;
          for (int i = 0; i < 4; ++i) st.rot[i] = q[i]; st.buttons = press ? (h ? JoyCons::kZR : JoyCons::kZL) : 0; } }
        Sleep(5); step(0.005f);
    }
}
void sweep(float from, float to, float yaw, bool press, int ms) { for (int t = 0; t < ms; t += 20) pose(from + (to - from) * t / ms, yaw, press, 20); }
int main() {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; vr.setJoyCons(&j); vr.setGorillaMode(true); vr.setTurnArms(getenv("TURN") != nullptr, 1.5f, ArmLayers{});
    if (!vr.start(w)) return 1;
    pose(0, 0, false, 400);
    auto& P = vr.shared_->hands[1].pose;
    for (int tip : {0, 30, 60}) { pose(tip, 0, false, 300); printf("tip %2d deg down: right hand %.2f m forward, %.2f m above ground\n", tip, -P.pos[2], P.pos[1] - (1.1f - vr.handDrop_ - vr.armDrop_)); }
    pose(-40, 0, false, 300); printf("tip 40 deg up:   right hand %.2f m forward, %.2f m above ground\n", -P.pos[2], P.pos[1] - (1.1f - vr.handDrop_ - vr.armDrop_));
    for (float yaw : {0.f, -40.f}) {
        for (auto& b : body) b = 0; for (auto& b : vel) b = 0; backMax = upMax = 0;
        pose(0, yaw, false, 300);
        for (int s = 0; s < 5; ++s) {
            sweep(0, 60, yaw, false, 350);    // reach forward, hand in the air
            sweep(60, -10, yaw, true, 450);   // hold trigger, tip back: drag
            sweep(-10, 0, yaw, false, 150);   // let go
        }
        pose(0, yaw, false, 1500);
        printf("5 strokes pointing %s: moved %.2f m, heading %+.0f deg (- = right), worst backward speed %.2f m/s, worst upward %.2f m/s\n",
               yaw ? "40 deg right" : "ahead", std::hypot(body[0], body[2]), std::atan2(-body[0], -body[2]) * 57.3, backMax, upMax);
    }
    vr.stop();
}
