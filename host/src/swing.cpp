#include "swing.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr float kGravity = 9.81f;
constexpr float kStillAcc = 0.12f;    // g: a still hand's accelerometer stays within this
constexpr float kStillGyro = 30.0f;   // degrees a second, likewise
constexpr float kSlow = 0.2f;         // m/s: faster than this is a swing...
constexpr float kPushed = 0.6f;       // m/s^2: ... and so is this much push,
constexpr float kStopWait = 0.15f;    // s: both need this much longer to count as over
constexpr float kStopTime = 0.02f;    // s: how fast speed goes to zero once still
constexpr float kLearnTime = 0.05f;   // s: how fast the leftover is learnt while still
constexpr float kDriftTime = 1.5f;    // s: ... and while moving (a swing averages to zero)
constexpr float kFadeTime = 0.8f;     // s: speed fades this slowly while moving
constexpr float kFaint = 0.6f;        // m/s^2: weaker pushes than this are mostly tilt error
constexpr float kMaxSpeed = 8.0f;     // m/s: faster than an arm

SwingTracker::Vec3 toWorld(const float q[4], const float v[3]) {
    const float w = q[0], x = q[1], y = q[2], z = q[3];
    const float tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
    return {v[0] + w * tx + y * tz - z * ty, v[1] + w * ty + z * tx - x * tz, v[2] + w * tz + x * ty - y * tx};
}
}  // namespace

void SwingTracker::update(const float acc[3], const float gyro[3], const float q[4], float dt) {
    recent_[next_] = {acc[0], acc[1], acc[2], gyro[0], gyro[1], gyro[2]};
    next_ = (next_ + 1) % kWindow;
    count_ = std::min(count_ + 1, kWindow);
    still_ = count_ == kWindow;
    for (std::size_t c = 0; c < 6 && still_; ++c) {
        float lo = recent_[0][c], hi = lo;
        for (const auto& s : recent_) lo = std::min(lo, s[c]), hi = std::max(hi, s[c]);
        still_ = c < 3 ? hi - lo < kStillAcc : hi - lo < kStillGyro && std::max(std::fabs(lo), std::fabs(hi)) < 2 * kStillGyro;
    }

    Vec3 push = toWorld(q, acc);
    push[1] -= 1.0f;  // gravity
    float strength = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        push[i] = push[i] * kGravity - leftover_[i];
        strength += push[i] * push[i];
    }
    strength = std::sqrt(strength);

    // A smooth swing has steady moments too, at full speed and at full push: a hand that is
    // moving or being pushed has to stay steady for longer before it counts as stopped.
    steady_ = still_ ? steady_ + dt : 0.0f;
    const bool busy = std::hypot(vel_[0], vel_[1], vel_[2]) > kSlow || strength > kPushed;
    still_ = still_ && steady_ > (busy ? kStopWait : 0.0f);

    const float learn = 1 - std::exp(-dt / (still_ ? kLearnTime : kDriftTime));
    const float fade = std::exp(-dt / (still_ ? kStopTime : kFadeTime));
    float speed = 0;
    const float use = strength > kFaint ? (strength - kFaint) / std::max(strength, 1e-6f) : 0.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        leftover_[i] += push[i] * learn;
        vel_[i] = (vel_[i] + push[i] * use * dt) * fade;
        speed += vel_[i] * vel_[i];
    }
    speed = std::sqrt(speed);
    const float keep = speed > kMaxSpeed ? kMaxSpeed / speed : 1.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        vel_[i] *= keep;
        travel_[i] += vel_[i] * dt;
    }
}
