// Real play against the arms: a headset recording (exported by quest_fit/realfit.py) gives where the hands
// really were and how they were turned. The real places and the arms' places (from the turning
// alone, as a Joy-Con would give it) are both run by the game's rules and compared.
//   g++ -std=gnu++20 -O2 -Ihost/src tools/joycon_sim/replay_test.cpp host/src/turnarm.cpp -o replay_test
//   replay_test play.csv old|real|held.csv [ground below the head, m]
// real: realArm(); held.csv: places learnt without the half of the play they are tested on.
#include "gorillasim.h"
#include "realarm.h"
#include "turnarm.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
struct Row { double t; bool ok; float hand[2][3], fwd[2][3], up[2][3]; };
struct Out { std::array<float, 3> speed; float pace; bool touch[2]; };
constexpr float kHead = 1.1f;
int main(int argc, char** argv) {
    std::vector<Row> rows; FILE* f = fopen(argv[1], "r"); const bool old = !strcmp(argv[2], "old"), table = !strcmp(argv[2], "real"); const float below = argc > 3 ? atof(argv[3]) : .74f, ground = kHead - below; FILE* places = old || table ? nullptr : fopen(argv[2], "r");
    for (;;) { Row r; float v[20]; bool good = true; for (float& x : v) good &= fscanf(f, "%f%*[,\n]", &x) == 1; if (!good) break; r.t = v[0], r.ok = v[1] > 0; for (int h = 0; h < 2; ++h) for (int i = 0; i < 3; ++i) r.hand[h][i] = v[2 + 3 * h + i], r.fwd[h][i] = v[8 + 6 * h + i], r.up[h][i] = v[11 + 6 * h + i]; rows.push_back(r); }
    GorillaSim real, ours; TurnArm arm[2]; double miss = 0, missLow = 0, count = 0, low = 0; int both = 0, only[2] = {0, 0}, touchFrames = 0; std::vector<std::array<float, 6>> vel; const float dt = 1 / 60.f; float smooth[2][3] = {};
    double pathReal = 0, pathOurs = 0, back = 0; int realTouches = 0, ourTouches = 0; bool was[2][2] = {};
    std::vector<float> misses;
    for (const Row& r : rows) {
        float held[2][3] = {}; if (places) for (auto& h : held) for (float& x : h) if (fscanf(places, "%f%*[,\n]", &x) != 1) return 1;
        if (!r.ok) continue;
        if (table && argc > 4) {  // held differently in the hand: tilt, roll, heading (degrees); the left hand the other way round
            static const float by[3] = {float(atof(argv[4])) / 57.3f, float(atof(argv[5])) / 57.3f, float(atof(argv[6])) / 57.3f}; Row& w = const_cast<Row&>(r);
            for (int h = 0; h < 2; ++h) { float *F = w.fwd[h], *U = w.up[h]; const float sg = h ? 1 : -1; float R[3] = {F[1] * U[2] - F[2] * U[1], F[2] * U[0] - F[0] * U[2], F[0] * U[1] - F[1] * U[0]}, F1[3], U1[3], U2[3];
                for (int i = 0; i < 3; ++i) F1[i] = F[i] * std::cos(by[0]) + U[i] * std::sin(by[0]), U1[i] = U[i] * std::cos(by[0]) - F[i] * std::sin(by[0]);
                for (int i = 0; i < 3; ++i) U2[i] = U1[i] * std::cos(by[1]) + sg * R[i] * std::sin(by[1]);
                const float c = std::cos(sg * by[2]), s = std::sin(sg * by[2]); F[0] = F1[0] * c - F1[2] * s, F[1] = F1[1], F[2] = F1[0] * s + F1[2] * c; U[0] = U2[0] * c - U2[2] * s, U[1] = U2[1], U[2] = U2[0] * s + U2[2] * c; }
        }
        float a[2][3], b[2][3];
        for (int h = 0; h < 2; ++h) {
            for (int i = 0; i < 3; ++i) a[h][i] = r.hand[h][i] + (i == 1 ? kHead : 0);
            TurnArm::Input in; const float* d = r.fwd[h]; const float flat = std::hypot(d[0], d[2]);
            in.heading = r.up[h][1] > 0 && flat > .3f ? std::atan2(d[0], -d[2]) : arm[h].side * 0; in.heading = std::clamp(in.heading, -1.2f, 1.2f);
            in.tip = std::atan2(-d[1], d[0] * std::sin(in.heading) - d[2] * std::cos(in.heading)); in.gorilla = in.pressing = true; in.ground = ground; in.shoulder = kHead - .28f;
            static float lastHeading[2]; if (r.up[h][1] > 0 && flat > .5f) lastHeading[h] = std::clamp(std::atan2(d[0], -d[2]), -1.2f, 1.2f); in.heading = lastHeading[h]; in.tip = std::atan2(-d[1], d[0] * std::sin(in.heading) - d[2] * std::cos(in.heading));
            if (!old) { in.real = true; if (table) realArm(h, r.fwd[h], r.up[h], in.place); else std::copy(held[h], held[h] + 3, in.place); in.on.climb = getenv("CLIMB") != nullptr; in.on.reach = false; in.on.power = true; if (const char* g = getenv("PUSH")) in.push = atof(g); }
            for (int k = 0; k < 4; ++k) arm[h].update(h, in, dt / 4);
            const float to[3] = {arm[h].side, arm[h].y, -arm[h].ahead}; for (int i = 0; i < 3; ++i) smooth[h][i] += (to[i] - smooth[h][i]) * .63f, b[h][i] = smooth[h][i];
            const float e = std::hypot(b[h][0] - a[h][0], b[h][1] - a[h][1], b[h][2] - a[h][2]); misses.push_back(e); miss += e, ++count; if (a[h][1] < ground + .1f) missLow += e, ++low;
        }
        const float r0[3] = {real.body[0], 0, real.body[2]}, o0[3] = {ours.body[0], 0, ours.body[2]};
        real.step(a, ground, dt); ours.step(b, ground, dt);
        vel.push_back({(real.body[0] - r0[0]) / dt, (real.body[2] - r0[2]) / dt, (ours.body[0] - o0[0]) / dt, (ours.body[2] - o0[2]) / dt, 0, 0});
        pathReal += std::hypot(real.body[0] - r0[0], real.body[2] - r0[2]); pathOurs += std::hypot(ours.body[0] - o0[0], ours.body[2] - o0[2]); back += ours.body[2] > o0[2] ? ours.body[2] - o0[2] : 0;
        for (int h = 0; h < 2; ++h) { realTouches += real.touch[h] && !was[0][h]; ourTouches += ours.touch[h] && !was[1][h]; was[0][h] = real.touch[h]; was[1][h] = ours.touch[h]; both += real.touch[h] && ours.touch[h]; only[0] += real.touch[h] && !ours.touch[h]; only[1] += ours.touch[h] && !real.touch[h]; touchFrames++; }
    }
    // Speed each second, theirs against ours.
    double sr = 0, so = 0, rr = 0, oo = 0, ro = 0, turn = 0, w = 0; int n = 0;
    for (size_t i = 0; i + 60 <= vel.size(); i += 60) { double m[4] = {}; for (size_t k = i; k < i + 60; ++k) for (int c = 0; c < 4; ++c) m[c] += vel[k][c] / 60; const double a = std::hypot(m[0], m[1]), b = std::hypot(m[2], m[3]); ++n; sr += a, so += b, rr += a * a, oo += b * b, ro += a * b; if (a > .5 && b > .5) turn += std::fabs(std::remainder(std::atan2(m[0], -m[1]) - std::atan2(m[2], -m[3]), 6.2832)) * a, w += a; }
    std::sort(misses.begin(), misses.end());
    printf("hands: typical miss %.0f cm, near the ground %.0f cm | pushes: real %d, ours %d; touching together %.0f%% of the real touching time, extra %.0f%%\n", 100 * misses[misses.size() / 2], 100 * missLow / low, realTouches, ourTouches, 100. * both / (both + only[0]), 100. * only[1] / (both + only[0]));
    printf("travel: real %.0f m, ours %.0f m (backward %.0f m); speed each second goes together %.0f%%; direction off by %.0f degrees\n", pathReal, pathOurs, back, 100 * (n * ro - sr * so) / std::sqrt((n * rr - sr * sr) * (n * oo - so * so)), 57.3 * turn / w);
}
