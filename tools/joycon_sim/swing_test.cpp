// Replays reports (gen_swing.py) through JoyCons and compares each stroke with the truth.
// usage: swing_test.exe side reports.bin truth.csv name
#include "joycon.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
int main(int, char** v) {
    const int side = atoi(v[1]);
    FILE* f = fopen(v[2], "rb"); FILE* c = fopen(v[3], "r");
    JoyCons j; uint8_t r[49]; double yaw = 0; bool centred = false;
    struct S { double T[3], P[3]; }; S start{}, prev{}; int cur = -1;
    std::vector<double> len, dir, along; double maxOff = 0, home[3] = {}, last[3] = {}, t = 0, tilt = 0; int n = 0;
    auto done = [&](const S& a, const S& b) {
        double e[3], m[3]; for (int i = 0; i < 3; ++i) e[i] = b.T[i] - a.T[i], m[i] = b.P[i] - a.P[i];
        const double x = m[0] * cos(yaw) + m[2] * sin(yaw), z = -m[0] * sin(yaw) + m[2] * cos(yaw);
        const double L = hypot(e[0], e[2]), M = hypot(x, z);
        double d = (atan2(x, z) - atan2(e[0], e[2])) * 57.2958; d = fabs(remainder(d, 360));
        len.push_back(M / L); dir.push_back(d); along.push_back(fabs(m[1] - e[1]));
    };
    while (fread(r, 1, 49, f) == 49) {
        double p[3], q[4]; int s;
        if (fscanf(c, "%lf,%lf,%lf,%lf,%d.%*d,%lf,%lf,%lf,%lf", &t, p, p + 1, p + 2, &s, q, q + 1, q + 2, q + 3) != 9) break;
        j.handleReport(side, r, 49); const auto st = j.state(side);
        if (t > 1.0 && !centred) {  // recentre
            const float* o = st.rot; yaw = -atan2(2 * (o[1] * o[3] + o[0] * o[2]), 1 - 2 * (o[1] * o[1] + o[2] * o[2])); centred = true;
        }
        S now; for (int i = 0; i < 3; ++i) now.T[i] = p[i], now.P[i] = st.travel[i];
        if (s != cur) { if (cur >= 0) done(start, now); if (s >= 0) start = prev; cur = s; }
        prev = now;
        // As VrControl uses it with the trigger up: movement added to a hand easing home (0.8 s).
        for (int i = 0; i < 3; ++i) { const double o = st.travel[i] - p[i]; home[i] = (home[i] + (n ? o - last[i] : 0)) * exp(-0.015 / 0.8); last[i] = o; }
        if (centred) { double o = 0; for (int i = 0; i < 3; ++i) o += home[i] * home[i]; maxOff = std::max(maxOff, sqrt(o)); }
        ++n;
    }
    auto q = [](std::vector<double> a, double k) { if (a.empty()) return 0.0; std::sort(a.begin(), a.end()); return a[size_t(k * (a.size() - 1))]; };
    printf("%-12s", v[4]);
    if (len.size()) printf("strokes %3zu | length x%.2f (10-90%%: %.2f-%.2f) | direction off %4.1f deg (90%%: %4.1f) | height off %.2f m\n", len.size(), q(len, .5), q(len, .1), q(len, .9), q(dir, .5), q(dir, .9), q(along, .5));
    else printf("furthest from the truth in %.0f s: %.2f m\n", t, maxOff);
}
