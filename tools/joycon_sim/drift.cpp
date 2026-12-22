// Stick drift: right stick rests at +0.27 / -0.15 (worn), jitters a count; then a real push.
#define private public
#include "joycon.h"
#undef private
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <fstream>
std::vector<uint8_t> load(const char* p) { std::ifstream in(p, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }
int main() {
    JoyCons j; j.setDeadZone(0.2f);
    auto rep = load("p1.bin");
    srand(3);
    double turnRest = 0; int nRest = 0, maxRestOut = 0; float pushOut = 0, gentle = 0;
    for (int i = 0; i < 5000; ++i) {
        std::vector<uint8_t> r(rep.begin() + i * 78, rep.begin() + i * 78 + 78);
        int rx = 128 + 30 + rand() % 3 - 1, ry = 128 + 16 + rand() % 3 - 1;  // resting off-centre (+0.27, -0.15)
        if (i >= 3000 && i < 3500) rx = 250;                               // full push right
        if (i >= 4000 && i < 4500) rx = 128 + 30 + 45 + (rand() % 9 - 4); // a gentle extra push, a thumb's wobble
        r[3 + 2] = uint8_t(rx); r[3 + 3] = uint8_t(ry);
        r[3 + 0] = 128 + 25; r[3 + 1] = 128;  // left stick drifting too (+0.23)
        j.handlePs4Report(1, r.data(), 78, true);
        auto st = j.state(1);
        if (i < 3000 || (i >= 3600 && i < 4000) || i >= 4600) { if (st.look[0] || st.look[1] || st.stick[0] || st.stick[1]) ++maxRestOut; ++nRest; }
        if (i == 3400) pushOut = st.look[0];
        if (i == 4400) gentle = st.look[0];
    }
    printf("resting (drifting) stick: moved in %d of %d samples\nfull push: %.2f\ngentle push (+0.4 past rest): %.2f\n", maxRestOut, nRest, pushOut, gentle);
}
