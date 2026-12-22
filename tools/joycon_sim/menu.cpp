#define private public
#include "vrcontrol.h"
#undef private
#include <cstdio>
JoyCons j; VrControl vr;
void hold(bool ps4, uint32_t b, int ms, unsigned* sawL, unsigned* sawR) {
    for (int t = 0; t < ms; t += 5) {
        { std::lock_guard<std::mutex> l(j.mutex_); for (int h = 0; h < 2; ++h) { auto& st = j.states_[h];
          st.connected = true; st.time = GetTickCount64(); st.ps4 = ps4; st.rot[0] = 1; st.rot[1] = st.rot[2] = st.rot[3] = 0;
          st.buttons = h == 1 ? b : 0; } }
        Sleep(5);
        *sawL |= vr.shared_->hands[0].buttons; *sawR |= vr.shared_->hands[1].buttons;
    }
}
int main() {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; vr.setJoyCons(&j);
    if (!vr.start(w)) return 1;
    unsigned L, R;
    auto test = [&](const char* name, bool ps4, uint32_t b, int ms) {
        L = R = 0; hold(ps4, 0, 200, &L, &R); L = R = 0;
        hold(ps4, b, ms, &L, &R); hold(ps4, 0, 300, &L, &R);
        printf("%-34s game menu (left) %s, SteamVR button (right) %s\n", name, (L & vrlink::kMenu) ? "PRESSED" : "-", (R & vrlink::kMenu) ? "PRESSED" : "-");
    };
    test("PS4 right Options tap", true, JoyCons::kPlus, 100);
    test("PS4 right touchpad click", true, JoyCons::kHome, 100);
    test("Joy-Con right Home tap", false, JoyCons::kHome, 150);
    test("Joy-Con right Home held 1 s", false, JoyCons::kHome, 1000);
    test("Joy-Con right + tap", false, JoyCons::kPlus, 100);
    vr.stop();
}
