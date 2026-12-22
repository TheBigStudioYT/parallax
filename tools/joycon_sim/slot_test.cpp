// Runs gen_fists.py videos through the webcam hand tracker and counts the frames where a hand
// was reported as the other one. usage: slot_test.exe video.rgb truth.csv ...
#define private public
#include "mocap.h"
#undef private
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
int main(int argc, char** argv) {
    Mocap m; std::wstring err;
    if (!m.loadModels(err)) { wprintf(L"load failed: %ls\n", err.c_str()); return 1; }
    for (int a = 1; a + 1 < argc; a += 2) {
        std::ifstream in(argv[a], std::ios::binary); FILE* tr = fopen(argv[a + 1], "r");
        Mocap::Frame f; f.w = 640; f.h = 480; f.rgb.resize(640 * 480 * 3);
        m.tracks_.clear();
        float n, x[2], y[2], g[2]; int frames = 0, found = 0, wrong = 0, swaps = 0, was = 0;
        while (in.read((char*)f.rgb.data(), f.rgb.size()) && fscanf(tr, "%f,%f,%f,%f,%f,%f,%f", &n, &x[0], &y[0], &g[0], &x[1], &y[1], &g[1]) == 7) {
#ifdef NEW
            f.at = 100 * a + n / 30;
#endif
            m.hands_[0].seen = m.hands_[1].seen = false; m.process(f); ++frames; int bad = 0; if (getenv("SCORES")) for (auto& t : m.tracks_) printf("%.0f:%.2f ", t.px, t.right);
            for (int h = 0; h < 2; ++h) if (m.hands_[h].seen) { ++found; const float u = m.hands_[h].pts[9][0] * 640; bad |= std::fabs(u - x[h]) > std::fabs(u - x[1 - h]); }
            wrong += bad; swaps += bad != was; was = bad;
        }
        printf("%s: %d frames, hands found %d%%, frames with hands mixed up: %d, swaps: %d\n", argv[a], frames, found * 50 / frames, wrong, swaps);
        fclose(tr);
    }
    m.unloadModels();
}
