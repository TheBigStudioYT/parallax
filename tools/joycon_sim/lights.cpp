#define private public
#include "mocap.h"
#undef private
#include <cstdio>
#include <cmath>
#include <random>
#include <algorithm>
int main() {
    Mocap m; Mocap::Frame f; f.w = 640; f.h = 480; f.rgb.assign(640 * 480 * 3, 0);
    std::mt19937 rng(1); std::normal_distribution<float> n(0, 12);
    auto put = [&](int x, int y, int r, int g, int b) { if (x < 0 || y < 0 || x >= 640 || y >= 480) return; uint8_t* p = &f.rgb[(y * 640 + x) * 3];
        auto c = [&](float v) { return uint8_t(std::clamp(v + n(rng), 0.f, 255.f)); }; p[0] = c(r); p[1] = c(g); p[2] = c(b); };
    int worst = 0;
    for (int trial = 0; trial < 20; ++trial) {
        for (int y = 0; y < 480; ++y) for (int x = 0; x < 640; ++x) put(x, y, 150 + (x % 97) / 3, 140, 120);  // room
        for (int y = 300; y < 480; ++y) for (int x = 150; x < 490; ++x) put(x, y, 220, 80, 50);   // orange-red shirt
        for (int y = 20; y < 160; ++y) for (int x = 520; x < 630; ++x) put(x, y, 60, 120, 50);    // plant (dull green)
        int lx = 80 + trial * 20, ly = 120 + trial * 10, rx = 560 - trial * 18, ry = 250 - trial * 5;
        for (int y = -40; y < 40; ++y) for (int x = -35; x < 35; ++x) if (x * x + y * y < 1200) { put(lx + x, ly + y, 230, 170, 140); put(rx + x, ry + y, 230, 170, 140); }  // skin
        for (int y = -4; y < 5; ++y) for (int x = -18; x < 18; ++x) { put(lx + x, ly + y - 30, 40, 255, 90); put(rx + x, ry + y - 30, 255, 40, 210); }  // light bars (+ glare)
        for (int y = -2; y < 3; ++y) for (int x = -12; x < 12; ++x) { put(lx + x, ly + y - 30, 235, 255, 235); put(rx + x, ry + y - 30, 255, 235, 250); }
        m.findLights(f);
        for (int k = 0; k < 2; ++k) {
            const auto& L = m.lights_[k]; int ex = k ? rx : lx, ey = (k ? ry : ly) - 30;
            int err = L.seen ? int(std::hypot(L.u * 640 - ex, L.v * 480 - ey)) : 999;
            worst = std::max(worst, err);
            if (trial % 5 == 0) printf("trial %2d %s light: %s, %d px off, size %.3f\n", trial, k ? "right/magenta" : "left/green  ", L.seen ? "found" : "MISSED", err, L.size);
        }
    }
    printf("worst over 20 pictures: %d px off\n", worst);
    // nothing lit: should find nothing
    for (int y = 0; y < 480; ++y) for (int x = 0; x < 640; ++x) put(x, y, 150, 140, 120);
    for (int y = 300; y < 480; ++y) for (int x = 150; x < 490; ++x) put(x, y, 220, 80, 50);
    m.lights_[0] = m.lights_[1] = Mocap::Light(); m.findLights(f);
    printf("no controllers in view: left %s, right %s\n", m.lights_[0].seen ? "FALSE HIT" : "none", m.lights_[1].seen ? "FALSE HIT" : "none");
}
