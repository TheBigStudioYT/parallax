#include "posemap.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
constexpr float kPi = 3.14159265f;
constexpr float kNearScale = 0.25f;  // a hand twice as big counts like 0.17 picture heights
constexpr float kTurnScale = 0.08f;  // a radian of turning: a hint, never the main thing
constexpr float kMostBlend = 1.3f;   // you may reach a little further than your pose
constexpr float kRidge = 0.0006f;    // keeps similar poses from fighting over a small move
// What a pose that isn't set yet probably looks like, seen from rest (you face the camera,
// so your right is the picture's left).
constexpr float kGuess[PoseMap::kPoses][4] = {
    {0, 0, 0, 0}, {0, 0.05f, 0.10f, 0}, {0, 0, -0.07f, 0}, {0.25f, 0, 0, 0}, {-0.25f, 0, 0, 0}, {0, -0.30f, 0, 0}, {0, 0.22f, 0, 0}};
}  // namespace

PoseMap::Look PoseMap::measure(const float pts[21][3], float aspect) {
    float u = 0, v = 0;
    for (int k : {0, 5, 9, 13, 17}) u += pts[k][0] / 5, v += pts[k][1] / 5;
    // The palm's size: the larger of its length and (scaled) width, so tipping it one way
    // doesn't look like moving away.
    auto dist = [&](int a, int b) {
        const float dx = (pts[a][0] - pts[b][0]) * aspect, dy = pts[a][1] - pts[b][1], dz = (pts[a][2] - pts[b][2]) * aspect;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    const float size = std::max({dist(0, 9), 1.35f * dist(5, 17), 1e-3f});
    const float turn = std::atan2((pts[9][0] - pts[0][0]) * aspect, pts[0][1] - pts[9][1]);  // 0 = fingers up
    return {u * aspect, v, kNearScale * std::log(size), kTurnScale * turn};
}

namespace {
// b - a; the turn goes the short way round.
PoseMap::Look minus(const PoseMap::Look& b, const PoseMap::Look& a) {
    PoseMap::Look d;
    for (int i = 0; i < 4; ++i) d[i] = b[i] - a[i];
    const float full = 2 * kPi * kTurnScale;
    d[3] -= full * std::round(d[3] / full);
    return d;
}
float dot(const std::array<float, 4>& a, const std::array<float, 4>& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
}
}  // namespace

float PoseMap::distance(const Look& a, const Look& b) {
    const Look d = minus(a, b);
    return std::sqrt(dot(d, d));
}

PoseMap::Blend PoseMap::goal(Pose p) {
    Blend b;
    if (p == Forward) b.back = -1;
    if (p == Back) b.back = 1;
    if (p == Left) b.right = -1;
    if (p == Right) b.right = 1;
    if (p == Up) b.up = 1;
    if (p == Down) b.up = -1;
    return b;
}

std::array<float, 4> PoseMap::direction(int hand, int pose) const {
    if (has_[hand][pose]) return minus(look_[hand][pose], look_[hand][Rest]);
    return {kGuess[pose][0], kGuess[pose][1], kGuess[pose][2], kGuess[pose][3]};
}

// Which amounts (none below zero) of the poses add up to this look? Least squares, one pose
// at a time until it settles; the ridge makes the answer unique, so it changes smoothly.
// Returns how much of the look is left unexplained.
float PoseMap::solve(int hand, const Look& look, int without, std::array<float, kPoses>& amount) const {
    std::array<std::array<float, 4>, kPoses> dir{};
    std::array<float, kPoses> square{};
    for (int p = 1; p < kPoses; ++p) dir[p] = direction(hand, p), square[p] = dot(dir[p], dir[p]) + kRidge;
    amount.fill(0);
    std::array<float, 4> left = minus(look, look_[hand][Rest]);
    for (int round = 0; round < 60; ++round) {
        float change = 0;
        for (int p = 1; p < kPoses; ++p) {
            if (p == without) continue;
            const float next = std::clamp(amount[p] + (dot(dir[p], left) - kRidge * amount[p]) / square[p], 0.0f, kMostBlend);
            const float d = next - amount[p];
            if (d == 0) continue;
            for (int i = 0; i < 4; ++i) left[i] -= d * dir[p][i];
            amount[p] = next;
            change = std::max(change, std::fabs(d));
        }
        if (change < 1e-4f) break;
    }
    return std::sqrt(dot(left, left));
}

PoseMap::Blend PoseMap::blend(int hand, const Look& look) const {
    if (!has_[hand][Rest]) return {};
    std::array<float, kPoses> a;
    solve(hand, look, -1, a);
    return {a[Right] - a[Left], a[Up] - a[Down], a[Back] - a[Forward]};
}

float PoseMap::clarity(int hand, Pose p) const {
    if (p == Rest || !has_[hand][Rest] || !has_[hand][p]) return 1;
    // Only the poses you've set count: the guesses may be nothing like yours.
    PoseMap known = *this;
    for (int q = 1; q < kPoses; ++q)
        if (!has_[hand][q]) known.look_[hand][q] = look_[hand][Rest], known.has_[hand][q] = true;
    std::array<float, kPoses> a;
    const float apart = known.solve(hand, look_[hand][p], p, a);
    return std::min(1.0f, apart / 0.09f);
}

bool PoseMap::complete() const {
    for (const auto& h : has_)
        for (bool b : h)
            if (!b) return false;
    return true;
}

std::string PoseMap::save() const {
    std::string s = "1";
    char b[32];
    for (int h = 0; h < 2; ++h)
        for (int p = 0; p < kPoses; ++p) {
            s += has_[h][p] ? " 1" : " 0";
            for (float v : look_[h][p]) std::snprintf(b, sizeof(b), " %.5f", double(v)), s += b;
        }
    return s;
}

bool PoseMap::load(const std::string& s) {
    const char* at = s.c_str();
    auto number = [&](float& v) {
        char* end = nullptr;
        v = std::strtof(at, &end);
        const bool ok = end != at && std::isfinite(v);
        at = end;
        return ok;
    };
    float v = 0;
    if (!number(v) || v != 1) return false;
    PoseMap m;
    for (int h = 0; h < 2; ++h)
        for (int p = 0; p < kPoses; ++p) {
            if (!number(v)) return false;
            m.has_[h][p] = v != 0;
            for (float& f : m.look_[h][p])
                if (!number(f)) return false;
        }
    *this = m;
    return true;
}
