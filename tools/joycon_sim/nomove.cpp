// Joy-Cons: buttons and sticks arrive, motion does nothing.
#define private public
#include "vrcontrol.h"
#undef private
#include <cstdio>
#include <cmath>
JoyCons j; VrControl vr;
int main() {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; vr.setJoyCons(&j);
    if (!vr.start(w)) return 1;
    auto& H = vr.shared_->hands[1]; vrlink::Pose a{}; float moved = 0; unsigned b = 0, menu = 0;
    for (int i = 0; i < 160; ++i) {
        uint8_t d[49] = {0x30}; d[3] = i > 80 ? 0x80 : 0; d[4] = (i > 60 && i < 70) ? 0x10 : 0;
        d[9] = 0; d[10] = 0x08; d[11] = 0x80;
        for (int k = 13; k < 49; ++k) d[k] = uint8_t(i * 37 + k * 11);   // wild motion data
        j.handleReport(1, d, 49); Sleep(15);
        if (i == 40) a = H.pose;
        if (i > 40) for (int k = 0; k < 3; ++k) moved = std::max(moved, std::fabs(H.pose.pos[k] - a.pos[k]));
        b |= H.buttons; menu |= vr.shared_->hands[0].buttons;
    }
    printf("Joy-Con: hand moved %.4f m, ZR->trigger %s, Home->menu %s\n", moved, b & vrlink::kTrigger ? "ok" : "NO", menu & vrlink::kMenu ? "ok" : "NO");
    vr.stop();
}
