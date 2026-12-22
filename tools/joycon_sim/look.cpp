// Right stick -> view turn: feed a PS4 report with the right stick held right; check the HMD yaw changes.
#define private public
#include "vrcontrol.h"
#undef private
#include <cstdio>
#include <cmath>
#include <vector>
#include <fstream>
std::vector<uint8_t> load(const char* p) { std::ifstream in(p, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }
int main() {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    JoyCons j; j.running_ = true;
    auto rep = load("p1.bin");
    VrControl vr; vr.setJoyCons(&j);
    if (!vr.start(w)) return 1;
    auto yawOf = [&] { auto& r = vr.shared_->head.rot; return 2 * std::atan2(r[2], r[0]) * 57.3; };
    for (int i = 0; i < 1500; ++i) {
        std::vector<uint8_t> r(rep.begin() + i * 78, rep.begin() + i * 78 + 78);
        if (i >= 500 && i < 1000) r[3 + 2] = 255;  // right stick full right for 2 s
        j.handlePs4Report(1, r.data(), 78, true);
        Sleep(4);
        if (i % 250 == 249) printf("t=%.1f s  view yaw %+.0f deg, right hand stick %.2f\n", (i + 1) * 0.004 * 1.0, yawOf(), vr.shared_->hands[1].stick[0]);
    }
    vr.stop();
}
