// Prints the hands the webcam tracker finds in one frame of a gen_fists.py video (after
// watching the frames before it). usage: see.exe video.rgb frame
#define private public
#include "mocap.h"
#undef private
#include <cstdio>
#include <cstdlib>
#include <fstream>
int main(int, char** a) {
    Mocap m; std::wstring err; if (!m.loadModels(err)) return 1;
    std::ifstream in(a[1], std::ios::binary); Mocap::Frame f; f.w = 640; f.h = 480; f.rgb.resize(640 * 480 * 3);
    for (int i = 0; i <= atoi(a[2]) && in.read((char*)f.rgb.data(), f.rgb.size()); ++i) {
#ifdef NEW
        f.at = 100 + i / 30.0;
#endif
        m.hands_[0].seen = m.hands_[1].seen = false; m.process(f);
    }
    for (int h = 0; h < 2; ++h) if (m.hands_[h].seen) { printf("%d", h); for (auto& p : m.hands_[h].pts) printf(" %.1f %.1f", p[0] * 640, p[1] * 480); puts(""); }
}
