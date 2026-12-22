// End to end: two simulated Joy-Cons -> JoyCons -> VrControl (its own thread, real time)
// -> shared memory (what the SteamVR driver reads). Logs VR hands against the truth.
#define private public
#include "vrcontrol.h"
#undef private
#include <cstdio>
#include <cmath>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>
struct Q { float w, x, y, z; };
Q mul(Q a, Q b) { return {a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z, a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y, a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x, a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w}; }
void fwd(Q q, float f[3]) { f[0] = -(2*(q.x*q.z + q.w*q.y)); f[1] = -(2*(q.y*q.z - q.w*q.x)); f[2] = -(1 - 2*(q.x*q.x + q.y*q.y)); }
std::vector<uint8_t> load(const std::string& p) { std::ifstream in(p, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }
std::vector<Q> truth(const std::string& p) { std::ifstream f(p); std::vector<Q> v; std::string l; while (std::getline(f, l)) { float t; Q q; sscanf(l.c_str(), "%f,%f,%f,%f,%f", &t, &q.w, &q.x, &q.y, &q.z); v.push_back(q); } return v; }
int main(int argc, char** argv) {
    std::string base[2] = {argv[1], argv[2]}; const char* out = argv[3];
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    JoyCons j; j.running_ = true;
    std::vector<uint8_t> rep[2]; std::vector<Q> tq[2];
    for (int h = 0; h < 2; ++h) {
        rep[h] = load(base[h] + ".bin"); tq[h] = truth(base[h] + ".csv");
        auto cal = load(base[h] + ".bin.cal"); if (cal.size() == 41) j.setPs4Calibration(h, cal.data(), 41, true);
    }
    VrControl vr; vr.setJoyCons(&j);
    if (!vr.start(w)) { puts("start failed"); return 1; }
    const float aim = vr.joyAim() * 3.14159265f / 180;
    const Q unAim = {std::cos(-aim / 2), std::sin(-aim / 2), 0, 0};
    FILE* fo = fopen(out, "w");
    int n = int(std::min(rep[0].size(), rep[1].size()) / 78);
    LARGE_INTEGER fq, t0, now; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&t0);
    for (int i = 0; i < n; ++i) {
        for (int h = 0; h < 2; ++h) j.handlePs4Report(h, &rep[h][size_t(i) * 78], 78, true);
        // keep to the Joy-Con's 15 ms schedule
        for (;;) { QueryPerformanceCounter(&now); if (double(now.QuadPart - t0.QuadPart) / fq.QuadPart >= (i + 1) * 0.004) break; Sleep(1); }
        fprintf(fo, "%.3f", (i + 1) * 0.004);
        for (int h = 0; h < 2; ++h) {
            auto& P = vr.shared_->hands[h].pose;
            Q r = mul(Q{P.rot[0], P.rot[1], P.rot[2], P.rot[3]}, unAim);
            float a[3], b[3]; fwd(r, a); fwd(tq[h][i], b);
            // the same arm model, from the true direction
            float sh[3] = {h == 0 ? -0.2f : 0.2f, 0.8f, -0.05f}, tp[3];
            for (int k = 0; k < 3; ++k) tp[k] = sh[k] + b[k] * 0.7f;
            if (tp[1] < 0.55f) { float extra = 0.55f - tp[1]; tp[1] = 0.51f; tp[2] += extra; }
            fprintf(fo, ",%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", P.pos[0], P.pos[1], P.pos[2], a[0], a[1], a[2], tp[0], tp[1], tp[2], b[0], b[1], b[2]);
        }
        fprintf(fo, "\n");
    }
    fclose(fo); vr.stop(); j.running_ = false;
    puts("done");
}
