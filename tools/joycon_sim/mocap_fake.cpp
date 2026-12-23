// Stands in for host/src/mocap.cpp in a test build of the app: a pretend person in front of a
// pretend webcam, told what to do by the number in C:\pose.txt: 0-6 = hold that PoseMap pose,
// 7 = walk (pull back low, swing forward high, by turns), 8 = left hand out of the picture.
#include "mocap.h"
#include "joycon.h"
#include <cmath>
#include <cstdio>
#include <random>
std::vector<std::wstring> Mocap::cameras() { return {L"Pretend webcam"}; }
bool Mocap::start(int c) { if (!running_) { running_ = true; thread_ = std::thread([this, c] { run(c); }); } return true; }
void Mocap::stop() { running_ = false; if (thread_.joinable()) thread_.join(); }
std::wstring Mocap::status() { return running_ ? L"Tracking both hands." : L""; }
void Mocap::hands(Hand out[2]) { std::lock_guard<std::mutex> l(mutex_); out[0] = hands_[0], out[1] = hands_[1]; }
void Mocap::lights(Light out[2]) { out[0] = out[1] = Light{}; }
bool Mocap::preview(std::vector<uint8_t>& b, int& w, int& h) {
    w = 256, h = 192; b.assign(size_t(w) * h * 4, 0);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) for (int k = 0; k < 3; ++k) b[(size_t(y) * w + x) * 4 + k] = uint8_t(60 + y / 4);
    return true;
}
void Mocap::run(int) {
    std::mt19937 rng(3); auto noise = [&](float s) { return std::normal_distribution<float>(0, s)(rng); };
    const float to[7][3] = {{0, 0, 0}, {.02f, .05f, -.26f}, {0, 0, .2f}, {-.2f, .02f, 0}, {.2f, .02f, 0}, {0, .28f, 0}, {0, -.2f, 0}};
    float at[2][3] = {}; int frames = 0; const double begin = JoyCons::nowSeconds();
    while (running_) {
        Sleep(33); int pose = 0; if (FILE* f = fopen("C:\\pose.txt", "r")) { if (fscanf(f, "%d", &pose) != 1) pose = 0; fclose(f); }
        const double t = JoyCons::nowSeconds(); std::lock_guard<std::mutex> l(mutex_);
        for (int h = 0; h < 2; ++h) {
            const float p = 6.2832f * float(t) + 3.1416f * h;
            for (int i = 0; i < 3; ++i) {
                const float want = pose == 7 ? (i == 1 ? -.1f - .13f * std::cos(p) : i == 2 ? .2f * std::sin(p) : 0) : pose < 7 ? to[pose][i] : 0;
                at[h][i] = pose == 7 ? want : at[h][i] + (want - at[h][i]) * .25f;
            }
            Hand& o = hands_[h]; if (pose == 8 && h == 0) { o.seen = false; continue; }
            const float Z = .7f + at[h][2], f = 1.2f, x = (h ? .17f : -.17f) + at[h][0], s = f * .095f / Z * (1 + noise(.02f));
            const float u = .5f - x / Z * f / 1.3333f + noise(.0015f), v = .52f - at[h][1] / Z * f + noise(.002f);
            o.seen = true; o.time = GetTickCount64(); o.at = JoyCons::nowSeconds();
            auto set = [&](int k, float dx, float dy) { o.pts[k][0] = u + (h ? 1 : -1) * dx * s / 1.3333f; o.pts[k][1] = v + dy * s; o.pts[k][2] = 0; };
            set(0, 0, .55f); set(1, .35f, .35f); set(2, .55f, .05f); set(3, .45f, -.2f); set(4, .2f, -.25f);
            for (int g = 0; g < 4; ++g) { const float gx = .33f - .22f * g; set(5 + g * 4, gx, -.42f); set(6 + g * 4, gx, -.75f); set(7 + g * 4, gx, -.5f); set(8 + g * 4, gx, -.3f); }
        }
        fps_ = float(++frames / (JoyCons::nowSeconds() - begin));
    }
}
