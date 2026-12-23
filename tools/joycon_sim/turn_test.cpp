// Turning arms: feeds rotations (no movement at all) to VrControl in real time and plays by
// Gorilla Tag's rules. usage: turn_test.exe joycon|ps4
#define private public
#include "vrcontrol.h"
#undef private
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
JoyCons j; VrControl vr;
#include "gtag_rules.h"
#include "gorillasim.h"
std::mt19937 rng(4); bool ps4; uint32_t press[2] = {0, 0}; float facing[2] = {0, 0}; double lastStep = 0;
// Both controllers: degrees tipped down, turned right; trigger; for `ms`.
template <class F> void play(int ms, F at) {
    const double begin = JoyCons::nowSeconds();
    for (;;) {
        const double t = (JoyCons::nowSeconds() - begin) * 1000; if (t > ms) break;
        { std::lock_guard<std::mutex> l(j.mutex_);
          for (int h = 0; h < 2; ++h) {
            float tip, turn, roll; bool trig; at(h, float(t), tip, turn, roll, trig);
            auto n = [&] { return std::normal_distribution<float>(0, .4f)(rng); };
            const float p = -(tip + n()) / 114.6f, y = -(turn + facing[h] + n()) / 114.6f, r = roll / 114.6f;
            // yaw * pitch * roll
            const float a[4] = {std::cos(y) * std::cos(p), std::cos(y) * std::sin(p), std::sin(y) * std::cos(p), -std::sin(y) * std::sin(p)};
            auto& s = j.states_[h]; const float c = std::cos(r), q = std::sin(r);
            s.rot[0] = a[0] * c - a[3] * q; s.rot[1] = a[1] * c + a[2] * q; s.rot[2] = a[2] * c - a[1] * q; s.rot[3] = a[3] * c + a[0] * q;
            s.connected = true; s.ps4 = ps4; s.time = GetTickCount64(); s.epoch = 1; s.buttons = (trig ? (h ? JoyCons::kZR : JoyCons::kZL) : 0) | press[h];
          } }
        Sleep(4); const double now = JoyCons::nowSeconds(); if (lastStep > 0) step(float(now - lastStep)); lastStep = now;
    }
}
void reset() { for (int i = 0; i < 3; ++i) body[i] = vel[i] = 0; backMax = upMax = 0; vr.setTestSpace(true); }
void report(const char* what, double s) {
    printf("%-46s %5.1f m (%4.1f m/s), heading %+4.0f deg, backward %.2f m/s, up %.2f m/s, up to %.2f m high\n", what, std::hypot(body[0], body[2]), std::hypot(body[0], body[2]) / s,
           std::atan2(body[0], -body[2]) * 57.3, backMax, upMax, body[1]);
    const GorillaSim g = vr.testSpace(); printf("    the app's test space: %.1f m, heading %+.0f deg\n", std::hypot(g.body[0], g.body[2]), std::atan2(g.body[0], -g.body[2]) * 57.3);
}
int main(int, char** a) {
    ps4 = !strcmp(a[1], "ps4"); HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; vr.setJoyCons(&j); vr.setGorillaMode(true); vr.setTurnArms(true, 1.5f, ArmLayers{}); if (!vr.start(w)) return 1;
    auto hold = [](float tip, float turn, bool trig, int ms) { play(ms, [=](int, float, float& p, float& y, float& r, bool& t) { p = tip, y = turn, r = 0, t = trig; }); };
    hold(0, 0, false, 500); const float ground = 1.1f - vr.handDrop_ - vr.armDrop_;
    for (float tip : {-60.f, -25.f, 0.f, 30.f, 60.f, 85.f}) { hold(tip, 0, false, 250); auto& P = vr.shared_->hands[1].pose; printf("tipped %+3.0f: hand %+.2f m ahead, %.2f m above the ground\n", tip, -P.pos[2], P.pos[1] - ground); }
    // By turns, trigger held all the time or only for the pull.
    for (int mode = 0; mode < 5; ++mode) {
        const float turn = mode == 2 ? 40.f : 0, hz = mode == 4 ? 2.2f : 1.3f; hold(0, turn, false, 500); reset();
        play(6000, [=](int h, float t, float& p, float& y, float& r, bool& trig) {
            const float ph = 6.2832f * hz * t / 1000 + (mode == 3 ? 0 : 3.1416f * h); p = 30 - 40 * std::cos(ph); y = turn + 6 * std::sin(ph * .7f + h); r = 15 * std::sin(ph * 1.3f + h);
            trig = mode == 1 ? std::sin(ph) > 0 : true; });
        const char* names[] = {"walk, triggers held", "walk, trigger for each pull", "walk, pointing 40 deg right", "both hands together", "fast run, triggers held"};
        report(names[mode], 6);
    }
    hold(0, 0, false, 500); reset();
    play(4000, [](int h, float t, float& p, float& y, float& r, bool& trig) { p = 30 - 40 * std::cos(.008f * t + 3 * h), y = r = 0, trig = false; }); report("swinging without triggers", 4);
    reset(); play(3000, [](int, float t, float& p, float& y, float& r, bool& trig) { p = 0, y = 35 * std::sin(.01f * t), r = 60 * std::sin(.02f * t), trig = true; }); report("only twisting, triggers held", 3);
    // One hand turned while it wasn't centred: does recentring from either controller fix both?
    for (int by = 0; by < 2; ++by) {
        facing[1] = by ? 0.f : 50.f; facing[0] = by ? -50.f : 0.f; hold(0, 0, false, 300);
        const float off0 = vr.armHeading(0), off1 = vr.armHeading(1);
        press[by] = by ? JoyCons::kHome : JoyCons::kCapture; hold(0, 0, false, by && !ps4 ? 1000 : 100); press[by] = 0; hold(0, 0, false, 200);
        printf("one hand 50 deg off, %s pressed: left %+.0f -> %+.0f, right %+.0f -> %+.0f deg\n", by ? "Home (right)" : "Capture (left)", off0, vr.armHeading(0), off1, vr.armHeading(1));
    }
    vr.stop();
}
