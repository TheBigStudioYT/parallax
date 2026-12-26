#include "realarm.h"

#include <algorithm>
#include <cmath>

#include "realarm_data.h"

void realArm(int hand, const float fwd[3], const float up[3], float place[3]) {
    const float side = hand == 0 ? -1.0f : 1.0f;  // learnt as a right hand; the left is its mirror
    const float f[3] = {fwd[0] * side, fwd[1], fwd[2]}, u[3] = {up[0] * side, up[1], up[2]};
    const float b[9] = {f[0], f[1], f[2], u[0], u[1], u[2],
                        f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0]};
    float sum[3] = {kRealArm[0][0], kRealArm[0][1], kRealArm[0][2]};
    int row = 1;
    auto add = [&](float x) {
        for (int i = 0; i < 3; ++i) sum[i] += x * kRealArm[row][i];
        ++row;
    };
    for (float x : b) add(x);
    for (int i = 0; i < 9; ++i)
        for (int j = i; j < 9; ++j) add(b[i] * b[j]);
    // Odd turns it never saw: stay where hands do go.
    sum[0] = std::clamp(sum[0], -0.25f, 0.55f), sum[1] = std::clamp(sum[1], -0.85f, 0.20f), sum[2] = std::clamp(sum[2], -0.55f, 0.45f);
    place[0] = sum[0] * side, place[1] = sum[1], place[2] = sum[2];
}

void biggerTurn(const float q[4], float by, float out[4]) {
    const float sign = q[0] < 0 ? -1.0f : 1.0f;
    const float len = std::sqrt(q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    const float half = std::min(std::atan2(len, q[0] * sign) * by, 1.35f);  // (155 degrees: never all the way round)
    const float k = len > 1e-6f ? std::sin(half) / len * sign : 0.0f;
    out[0] = std::cos(half);
    for (int i = 1; i < 4; ++i) out[i] = q[i] * k;
}
