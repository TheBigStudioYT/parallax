// A pretend webcam (30 uneven frames a second, late, noisy, blind to very fast hands) feeding
// VrControl in real time.
//   cam_test.exe smooth                              webcam only: how evenly the hands move
//   cam_test.exe walk lift|flat poses|noposes trace.csv  webcam only: both hands walk by turns
//   cam_test.exe gorilla cam|nocam|poses leftReports leftTruth rightReports rightTruth trace.csv
//   cam_test.exe fuse|alone name side reports truth  Joy-Con with / without the webcam
#define private public
#include "vrcontrol.h"
#undef private
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>
#include <vector>
Mocap m; JoyCons j; VrControl vr;
#include "gtag_rules.h"
ArmLayers layersFromEnv() { ArmLayers l; if (const char* e = getenv("LAYERS")) { const int n = atoi(e); l.reach = n & 1, l.jump = n & 2, l.climb = n & 4, l.power = n & 8; } return l; }
std::mt19937 rng(5); float gauss(float s) { return std::normal_distribution<float>(0, s)(rng); }
struct Shot { double due; int hand; float u, v, size; };
void show(const Shot& s) {
    Mocap::Hand& h = m.hands_[s.hand]; std::lock_guard<std::mutex> l(m.mutex_);
    h.seen = true; h.time = GetTickCount64();
#ifdef NEW
    h.at = JoyCons::nowSeconds();
#endif
    for (auto& p : h.pts) p[0] = s.u, p[1] = s.v, p[2] = 0;
    h.pts[0][1] += s.size * .5f; for (int k : {5, 9, 13, 17}) h.pts[k][1] -= s.size * .5f;
}
// A hand at x (right), y (up), z (back) from a point 0.7 m in front of the camera.
Shot shoot(int hand, float x, float y, float z, double due) {
    const float Z = .7f + z, f = 1.2f;
    return {due, hand, .5f - x / Z * f / (4 / 3.f) + gauss(.002f), .55f - y / Z * f + gauss(.003f), f * .095f / Z * (1 + gauss(.03f))};
}
using Rows = std::vector<std::array<float, 5>>;
Rows load(const char* name) {
    Rows out; FILE* t = fopen(name, "r"); char line[256];
    while (fgets(line, 256, t)) { std::array<float, 5> v; sscanf(line, "%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4]); out.push_back(v); }
    fclose(t); return out;
}
// A person setting up "my poses": each a bit off, seen with noise.
void setPoses() {
#ifdef POSES
        const float at[7][3] = {{0, 0, 0}, {0, .05f, -.28f}, {0, 0, .2f}, {-.22f, 0, 0}, {.22f, 0, 0}, {0, .3f, 0}, {0, -.2f, 0}};
        PoseMap map;
        for (int h = 0; h < 2; ++h) for (int p = 0; p < 7; ++p) {
            show(shoot(h, (h ? .2f : -.2f) + at[p][0] + gauss(.02f), at[p][1] + gauss(.02f), at[p][2] + gauss(.02f), 0));
            map.set(h, PoseMap::Pose(p), PoseMap::measure(m.hands_[h].pts, m.aspect_));
        }
        for (int h = 0; h < 2; ++h) { printf("clarity:"); for (int p = 1; p < 7; ++p) printf(" %.2f", map.clarity(h, PoseMap::Pose(p))); puts(""); }
        PoseMap copy; if (!copy.load(map.save()) || copy.save() != map.save()) puts("SAVE/LOAD BROKEN");
        vr.setPoses(map, true);
    m.hands_[0].seen = m.hands_[1].seen = false;
#endif
}
// Webcam only. The hands take turns: pull back low, swing forward (lifted, or `flat`: not).
int walk(HWND w, char** a) {
    const bool lift = !strcmp(a[2], "lift"); m.aspect_ = 4 / 3.f; m.running_ = true; vr.setMocap(&m);
    if (!strcmp(a[3], "poses")) setPoses();
    m.hands_[0].seen = m.hands_[1].seen = false;
    vr.setGorillaMode(true); vr.setTurnArms(getenv("TURN") ? atoi(getenv("TURN")) : 0, getenv("GAIN") ? float(atof(getenv("GAIN"))) : 1.5f, layersFromEnv()); if (!vr.start(w)) return 1; FILE* out = fopen(a[4], "w");
    std::deque<Shot> shots; const double begin = JoyCons::nowSeconds(); double frame = 0, sample = 0, last = 0; bool on = false; double back = 0;
    for (;;) {
        const double t = JoyCons::nowSeconds() - begin; if (t > 12) break;
        if (t >= frame) {
            frame += 1 / 30.0; const double due = t + .045 + std::uniform_real_distribution<>(0, .008)(rng);
            for (int h = 0; h < 2; ++h) {
                const float p = 6.2832f * 1.0f * float(t) + 3.1416f * h, go = float(std::min(1.0, std::max(0.0, t - 1)));
                shots.push_back(shoot(h, h ? .2f : -.2f, go * (lift ? -.1f - .13f * std::cos(p) : -.2f), go * (-.02f + .2f * std::sin(p)), due));  // back while low
            }
        }
        while (!shots.empty() && shots.front().due <= t) show(shots.front()), shots.pop_front();
        if (t >= sample) {
            sample = t + .0105; if (last > 0) step(float(t - last));
            if (!on && t > 2) { on = true; for (int i = 0; i < 3; ++i) body[i] = vel[i] = 0; backMax = upMax = 0; }
            if (on) back += std::max(0.0, double(vel[2])) * (t - last);
            last = t; auto& P = vr.shared_->hands; fprintf(out, "%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n", t, body[2], P[0].pose.pos[0], P[0].pose.pos[1], P[0].pose.pos[2], P[1].pose.pos[0], P[1].pose.pos[1], P[1].pose.pos[2]);
        }
        Sleep(1);
    }
    vr.stop(); fclose(out);
    printf("walk %-4s %-7s forward %+.1f m in 10 s, sideways %.1f m, backward up to %.2f m/s, up to %.2f m/s upward\n", a[2], a[3], -body[2], body[0], backMax, upMax);
    return 0;
}
// Both virtual Joy-Cons, playing Gorilla Tag.
int gorilla(HWND w, char** a) {
    const bool cam = strcmp(a[2], "nocam") != 0; FILE* rep[2] = {fopen(a[3], "rb"), fopen(a[5], "rb")}; Rows truth[2] = {load(a[4]), load(a[6])};
    FILE* out = fopen(a[7], "w"); m.aspect_ = 4 / 3.f; if (cam) m.running_ = true, vr.setMocap(&m);
    if (!strcmp(a[2], "poses")) setPoses();
    j.running_ = true; vr.setJoyCons(&j); vr.setGorillaMode(true); vr.setTurnArms(getenv("TURN") ? atoi(getenv("TURN")) : 0, getenv("GAIN") ? float(atof(getenv("GAIN"))) : 1.5f, layersFromEnv()); if (!vr.start(w)) return 1;
    std::deque<Shot> shots; size_t n[2] = {0, 0}; uint8_t r[49]; double frame = 0, sample = 0, last = 0; int crossed = 0, frames = 0, hops = 0; bool high = false, first = true; float nearest = 9;
    float should[2] = {0, 0}, worstBack = 0; const double begin = JoyCons::nowSeconds(), T = std::min(truth[0].back()[0], truth[1].back()[0]) - .3; bool centred = false;
    for (;;) {
        const double t = JoyCons::nowSeconds() - begin; if (t > T) break;
        if (!centred && t > 1) { vr.recenter(); centred = true; { const char* m = getenv("TEST"); vr.setTestSpace(true, m && *m == 'c' ? GorillaSim::Climb : m && *m == 't' ? GorillaSim::Tag : GorillaSim::Run); } for (int i = 0; i < 3; ++i) body[i] = vel[i] = 0; backMax = upMax = 0; }
        for (int h = 0; h < 2; ++h) while (n[h] < truth[h].size() && truth[h][n[h]][0] <= t) {
            if (const char* d = getenv("DS4")) {  // three PS4 reports (5 ms each) for a Joy-Con one
                static FILE* ps4[2] = {}; char name[200]; if (!ps4[h]) snprintf(name, sizeof(name), "%s%d.ds4", d, h), ps4[h] = fopen(name, "rb"), std::fill(j.fusion_[h].gyroScale, j.fusion_[h].gyroScale + 3, 1 / 16.384f);
                uint8_t big[64]; for (int k = 0; k < 3 && fread(big, 1, 64, ps4[h]) == 64; ++k) j.handlePs4Report(h, big, 64, false);
            } else if (fread(r, 1, 49, rep[h]) == 49) j.handleReport(h, r, 49);
            if (n[h] && truth[h][n[h]][4] >= 0) should[0] -= truth[h][n[h]][1] - truth[h][n[h] - 1][1], should[1] -= truth[h][n[h]][3] - truth[h][n[h] - 1][3];  // a push moves you the other way
            ++n[h];
        }
        if (cam && t >= frame) {
            frame += 1 / 30.0; const double due = t + .045 + std::uniform_real_distribution<>(0, .008)(rng);
            for (int h = 0; h < 2; ++h) if (n[h] > 2) {
                const auto &p = truth[h][n[h] - 1], &q = truth[h][n[h] - 3];
                if (std::hypot(p[1] - q[1], p[2] - q[2], p[3] - q[3]) / (p[0] - q[0]) < 1.8f || rng() % 10 < 3) shots.push_back(shoot(h, (h ? .2f : -.2f) + p[1], p[2], p[3], due));
            }
        }
        while (!shots.empty() && shots.front().due <= t) show(shots.front()), shots.pop_front();
        if (t >= sample) {
            sample = t + .0105; if (last > 0) step(float(t - last)); last = t; auto& P = vr.shared_->hands;
            { std::lock_guard<std::mutex> l(vr.nowMutex_); auto& g = vr.test_; if (g.mode == GorillaSim::Climb && g.body[1] < .02f && !g.touch[0] && !g.touch[1]) g.speed[2] = -1.5f; }  // steps up to the wall
            if (FILE* f = centred && getenv("LOG") ? fopen("tr/live.csv", first ? "w" : "a") : nullptr) { first = false; const GorillaSim g = vr.testSpace(); fprintf(f, "%.3f,%.2f,%.2f,%d,%.2f,%.2f,%.0f,%d,%.2f,%.2f,%.0f\n", t, g.body[1], g.body[2], g.touch[0], P[0].pose.pos[1], P[0].pose.pos[2], vr.armAngle(0), g.touch[1], P[1].pose.pos[1], P[1].pose.pos[2], vr.armAngle(1)); fclose(f); }
            if (centred) { const GorillaSim g = vr.testSpace(); if (g.body[1] > .3f && !high) ++hops; high = g.body[1] > .3f || (high && g.body[1] > .1f); }
            if (centred) { ++frames; const float gap = P[1].pose.pos[0] - P[0].pose.pos[0]; crossed += gap < 0; nearest = std::min(nearest, gap); worstBack = std::max(worstBack, vel[2]);
                fprintf(out, "%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n", t, body[0], body[1], body[2], P[0].pose.pos[0], P[0].pose.pos[1], P[0].pose.pos[2], P[1].pose.pos[0], P[1].pose.pos[1], P[1].pose.pos[2], should[0], should[1]); }
        }
        Sleep(1);
    }
    const GorillaSim g = vr.testSpace(); vr.stop(); fclose(out);
    printf("  test space: %.1f m along, highest %.2f m, %d times off the ground, %d tags\n", std::hypot(g.body[0], g.body[2]), g.highest, hops, g.hits);
    const double went = std::atan2(body[0], -body[2]) * 57.3, meant = std::atan2(should[0], -should[1]) * 57.3;
    printf("%-5s moved %.1f m, heading %+.0f deg (pushed toward %+.0f), backward at most %.2f m/s, up at most %.2f m/s, arms crossed in %d of %d frames (closest %.0f cm)\n", a[2], std::hypot(body[0], body[2]), went, meant, worstBack, upMax, crossed, frames, nearest * 100);
    return 0;
}
int main(int argc, char** a) {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    if (!strcmp(a[1], "walk")) return walk(w, a);
    if (!strcmp(a[1], "gorilla")) return gorilla(w, a);
    const bool smooth = !strcmp(a[1], "smooth"), fuse = !strcmp(a[1], "fuse");
    m.aspect_ = 4 / 3.f; if (smooth || fuse) { m.running_ = true; vr.setMocap(&m); }
    std::vector<std::array<float, 4>> truth; FILE* rep = nullptr; int side = 1; uint8_t r[49];
    if (!smooth) {
        side = atoi(a[3]); rep = fopen(a[4], "rb"); FILE* t = fopen(a[5], "r"); char line[256];
        while (fgets(line, 256, t)) { std::array<float, 4> v; sscanf(line, "%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3]); truth.push_back(v); }
        j.running_ = true; vr.setJoyCons(&j);
    }
    vr.setGorillaMode(false); vr.setTurnArms(false, 1, ArmLayers{}); if (!vr.start(w)) return 1;
    std::deque<Shot> shots; std::vector<std::array<float, 3>> got, want;
    const double begin = JoyCons::nowSeconds(); double frame = 0, sample = 0; size_t n = 0; const float sx = side ? .2f : -.2f;
    const double T = smooth ? 8 : std::min(19.0, truth.back()[0] - .5);
    FILE* tf = argc > 6 ? fopen(a[6], "w") : nullptr; float crossed = 0; std::vector<float> x, tm;
    for (;;) {
        const double t = JoyCons::nowSeconds() - begin; if (t > T) break;
        if (rep) while (n < truth.size() && truth[n][0] <= t) { if (fread(r, 1, 49, rep) == 49) j.handleReport(side, r, 49); ++n; }
        if (t >= frame) {
            frame += 1 / 30.0;
            const double due = t + .045 + std::uniform_real_distribution<>(0, .008)(rng);
            if (smooth) for (int h = 0; h < 2; ++h) shots.push_back(shoot(h, (h ? .2f : -.2f) + .15f * float(std::sin(6.2832 * .8 * t)), .1f + .1f * float(std::sin(6.2832 * 1.1 * t + h)), 0, due));
            else if (n > 2) {
                const auto &p = truth[n - 1], &q = truth[n - 3];
                const float v = std::hypot(p[1] - q[1], p[2] - q[2], p[3] - q[3]) / (p[0] - q[0]);
                if (v < 1.8f || rng() % 10 < 3) shots.push_back(shoot(side, sx + p[1], p[2], p[3], due));
            }
        }
        while (!shots.empty() && shots.front().due <= t) show(shots.front()), shots.pop_front();
        if (t >= sample) {
            sample += 1 / 90.0; auto& P = vr.shared_->hands;
            if (t > 1.2) {
                if (smooth) x.push_back(P[1].pose.pos[1]), tm.push_back(float(t)), crossed += P[0].pose.pos[0] > P[1].pose.pos[0];
                else { if (tf) fprintf(tf, "%.3f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n", t, P[side].pose.pos[0] / 1.4f, P[side].pose.pos[1] / 1.4f, P[side].pose.pos[2] / 1.4f, truth[n - 1][1], truth[n - 1][2], truth[n - 1][3]); got.push_back({P[side].pose.pos[0], P[side].pose.pos[1], P[side].pose.pos[2]}); want.push_back({truth[n - 1][1], truth[n - 1][2], truth[n - 1][3]}); }
            }
        }
        Sleep(1);
    }
    if (tf) fclose(tf);
    if (smooth) {
        double e = 0, mean = 0; std::vector<double> v;
        for (size_t i = 1; i < x.size(); ++i) v.push_back((x[i] - x[i - 1]) / (tm[i] - tm[i - 1]));
        for (size_t i = 1; i < v.size(); ++i) e += (v[i] - v[i - 1]) * (v[i] - v[i - 1]);
        for (double q : v) mean += q * q;
        printf("speed jumps by %.0f%% of the hand's usual speed every game frame; hands crossed in %.0f%% of frames\n", 100 * std::sqrt(e / mean), 100 * crossed / x.size());
    } else {  // average place aside, how far is the hand from the truth? (virtual / real = 1.4)
        double err[3] = {}, var[3] = {}, gm[3] = {}, wm[3] = {}; const double N = double(got.size());
        for (size_t i = 0; i < got.size(); ++i) for (int k = 0; k < 3; ++k) gm[k] += got[i][k] / 1.4 / N, wm[k] += want[i][k] / N;
        for (size_t i = 0; i < got.size(); ++i) for (int k = 0; k < 3; ++k) {
            const double d = got[i][k] / 1.4 - gm[k] - want[i][k] + wm[k], q = want[i][k] - wm[k]; err[k] += d * d / N; var[k] += q * q / N; }
        printf("%-9s %-5s typical error: sideways %4.1f cm, up/down %4.1f cm, forward/back %4.1f cm (the hand itself moved %.1f / %.1f / %.1f cm)\n", a[2], a[1],
               100 * std::sqrt(err[0]), 100 * std::sqrt(err[1]), 100 * std::sqrt(err[2]), 100 * std::sqrt(var[0]), 100 * std::sqrt(var[1]), 100 * std::sqrt(var[2]));
    }
    vr.stop();
}
