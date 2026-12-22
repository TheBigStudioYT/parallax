#define private public
#include "joycon.h"
#undef private
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <algorithm>
struct Q { float w, x, y, z; };
Q mul(Q a, Q b) { return {a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z, a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y, a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x, a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w}; }
void fwd(Q q, float f[3]) { f[0] = -(2*(q.x*q.z + q.w*q.y)); f[1] = -(2*(q.y*q.z - q.w*q.x)); f[2] = -(1 - 2*(q.x*q.x + q.y*q.y)); }
Q yawQ(float a) { return {std::cos(a/2), 0, std::sin(a/2), 0}; }
int main(int argc, char** argv) {
    int side = atoi(argv[1]); const char* bin = argv[2]; const char* truth = argv[3]; const char* out = argv[4];
    float tc = argc > 5 ? atof(argv[5]) : 25, mx = argc > 6 ? atof(argv[6]) : 10;
    std::ifstream in(bin, std::ios::binary); std::vector<uint8_t> all((std::istreambuf_iterator<char>(in)), {});
    std::ifstream tf(truth); std::vector<Q> tq; std::string line;
    while (std::getline(tf, line)) { float t, w, x, y, z; sscanf(line.c_str(), "%f,%f,%f,%f,%f", &t, &w, &x, &y, &z); tq.push_back({w, x, y, z}); }
    JoyCons j;
    { std::ifstream cf(std::string(bin) + ".cal", std::ios::binary); std::vector<uint8_t> c((std::istreambuf_iterator<char>(cf)), {}); if (c.size() == 41 && !getenv("NOCAL")) j.setPs4Calibration(side, c.data(), 41, true); }
    int n = int(all.size() / 78); float jcYaw = 0; bool centered = false; unsigned epoch = 0;
    FILE* fo = fopen(out, "w");
    double sum = 0, sumH = 0, sumP = 0; float worst = 0; int cnt = 0;
    const float dt = 0.004f;
    for (int i = 0; i < n && i < (int)tq.size(); ++i) {
        j.handlePs4Report(side, &all[size_t(i) * 78], 78, true);
        auto st = j.state(side); Q raw{st.rot[0], st.rot[1], st.rot[2], st.rot[3]};
        if (st.epoch != epoch) centered = false, epoch = st.epoch;
        if (!centered) { float f[3]; fwd(raw, f); jcYaw = -std::atan2(-f[0], -f[2]); centered = true; }
        static const float T1 = getenv("T1") ? atof(getenv("T1")) : 0;  // >0: average-heading mode
        static float lp = 0;
        if (tc > 0) { float f[3]; fwd(mul(yawQ(jcYaw), raw), f); float flat = std::sqrt(f[0]*f[0] + f[2]*f[2]);
            float hd = std::atan2(-f[0], -f[2]);
            if (T1 > 0) { if (flat > 0.3f) lp += (hd - lp) * flat * dt / T1;
                float cap = mx * 3.14159265f / 180 * dt; float c = std::clamp(lp * dt / tc, -cap, cap); jcYaw -= c; lp -= c; }
            else if (flat > 0.5f) { float cap = mx * 3.14159265f / 180 * dt; jcYaw -= std::clamp(hd * flat * dt / tc, -cap, cap); } }
        Q rel = mul(yawQ(jcYaw), raw);
        float a[3], b[3]; fwd(rel, a); fwd(tq[i], b);
        float dot = std::clamp(a[0]*b[0] + a[1]*b[1] + a[2]*b[2], -1.0f, 1.0f), err = std::acos(dot) * 57.2958f;
        float ha = std::atan2(-a[0], -a[2]) * 57.2958f, hb = std::atan2(-b[0], -b[2]) * 57.2958f, he = std::remainder(ha - hb, 360.0f);
        float pa = std::asin(std::clamp(a[1], -1.f, 1.f)) * 57.2958f, pb = std::asin(std::clamp(b[1], -1.f, 1.f)) * 57.2958f;
        fprintf(fo, "%.3f,%f,%f,%f,%f,%f,%f,%.2f,%.2f,%.2f\n", (i+1)*dt, a[0], a[1], a[2], b[0], b[1], b[2], err, he, pa - pb);
        if (getenv("DBG") && i % 2500 == 2499) { auto& F = j.fusion_[side]; printf("  t=%4.1f err %5.1f head %+6.1f pitch %+5.1f signs %+.0f %+.0f %+.0f votes %d %d %d integ(dps) %+.2f %+.2f %+.2f\n", (i+1)*dt, err, he, pa-pb, 0.f,0.f,0.f,0,0,0, F.integral[0]*57.3, F.integral[1]*57.3, F.integral[2]*57.3); }
        if (i * dt > 3) { sum += err; sumH += std::fabs(he); sumP += std::fabs(pa - pb); worst = std::max(worst, err); ++cnt; }
    }
    fclose(fo);
    printf("mean error %.1f deg (heading %.1f, tilt %.1f), worst %.1f deg\n", sum / cnt, sumH / cnt, sumP / cnt, worst);
}
