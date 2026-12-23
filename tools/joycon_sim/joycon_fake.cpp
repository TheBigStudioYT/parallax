// Replaces host/src/joycon.cpp in a test build of the app: two pretend controllers, told what
// to do by C:\pads.txt: 0 = held level, 1 = running with the triggers held, 2 = climbing, 3 = small swings (sitting).
#define private public
#define start realStart
#include "../../host/src/joycon.cpp"
#undef start
#include <cstdio>
static void pretend(JoyCons* j) {
    while (j->running_) {
        int mode = 0; if (FILE* f = fopen("C:\\pads.txt", "r")) { if (fscanf(f, "%d", &mode) != 1) mode = 0; fclose(f); }
        for (int i = 0; i < 20; ++i, Sleep(8)) {
            std::lock_guard<std::mutex> l(j->mutex_); const double t = JoyCons::nowSeconds();
            for (int h = 0; h < 2; ++h) {
                const float c = std::cos(float(6.2832 * (mode == 2 ? .8 : 1.2) * t) + 3.1416f * h), tip = mode == 3 ? 9 - 11 * c : mode == 2 ? -25 - 35 * c : mode ? 30 - 35 * c : 0;
                auto& s = j->states_[h]; s.connected = true; s.time = GetTickCount64(); s.epoch = 1; s.battery = 3;
                s.rot[0] = std::cos(tip / 114.6f); s.rot[1] = -std::sin(tip / 114.6f); s.rot[2] = s.rot[3] = 0;
                s.buttons = mode ? (h ? JoyCons::kZR : JoyCons::kZL) : 0;
            }
        }
    }
}
extern void fakeStart(JoyCons* j) asm("_ZN7JoyCons5startEv");
void fakeStart(JoyCons* j) { j->running_ = true; j->scanner_ = std::thread(pretend, j); }
