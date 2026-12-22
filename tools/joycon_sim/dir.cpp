// Planted hand pointing 40 deg to the right of the view, pressing: which way does it slide?
#define private public
#include "vrcontrol.h"
#undef private
#include <cstdio>
#include <cmath>
JoyCons j; VrControl vr;
void pose(float pitchDeg, float yawDeg, bool press, int ms) {
    float p = pitchDeg * 3.14159265f / 180, y = yawDeg * 3.14159265f / 180;
    // yaw (about y) then pitch (about x)
    float qy[4] = {std::cos(y / 2), 0, std::sin(y / 2), 0}, qp[4] = {std::cos(p / 2), std::sin(p / 2), 0, 0};
    float q[4] = {qy[0]*qp[0]-qy[1]*qp[1]-qy[2]*qp[2]-qy[3]*qp[3], qy[0]*qp[1]+qy[1]*qp[0]+qy[2]*qp[3]-qy[3]*qp[2], qy[0]*qp[2]-qy[1]*qp[3]+qy[2]*qp[0]+qy[3]*qp[1], qy[0]*qp[3]+qy[1]*qp[2]-qy[2]*qp[1]+qy[3]*qp[0]};
    for (int t = 0; t < ms; t += 5) {
        { std::lock_guard<std::mutex> l(j.mutex_); auto& st = j.states_[1];
          st.connected = true; st.time = GetTickCount64(); st.ps4 = true;
          for (int i = 0; i < 4; ++i) st.rot[i] = q[i]; st.buttons = press ? JoyCons::kZR : 0; }
        Sleep(5);
    }
}
int main() {
    HWND w = CreateWindowW(L"STATIC", L"t", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    j.running_ = true; vr.setJoyCons(&j); vr.setGorillaMode(true);
    if (!vr.start(w)) return 1;
    auto& P = vr.shared_->hands[1].pose;
    pose(0, 0, false, 400);  // connect pointing forward
    for (float yaw : {0.f, -40.f, 40.f}) {  // -40 = to the right
        pose(-30, yaw, true, 300); float x0 = P.pos[0], z0 = P.pos[2];
        pose(-70, yaw, true, 500); float dx = P.pos[0] - x0, dz = P.pos[2] - z0;
        printf("pointing %s: pull-stroke moves the hand %.2f m toward %+.0f deg (0 = straight back, + = left of back) -> you go toward %+.0f deg\n",
               yaw == 0 ? "ahead       " : yaw < 0 ? "40 deg right" : "40 deg left ", std::sqrt(dx*dx+dz*dz), std::atan2(-dx, dz) * 57.3, std::atan2(dx, -dz) * 57.3 * -1);
        pose(-30, yaw, false, 400);
    }
    vr.stop();
}
