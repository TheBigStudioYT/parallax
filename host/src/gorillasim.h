// The test space: moves a gorilla by Gorilla Tag's own rules (GorillaLocomotion, MIT, by
// Another Axiom): a hand that touches something sticks to it, so the body moves by as much as
// the hand does, the other way; letting go keeps the average speed. A flat floor, and
// optionally a wall to climb or targets to tag.
#pragma once

#include <algorithm>
#include <cmath>

class GorillaSim {
public:
    enum Mode { Run, Climb, Tag, Tunnel };
    static constexpr float kWall = -0.55f;   // where the wall stands (z)...
    static constexpr float kWallTop = 4.0f;  // ... and how high above the floor
    static constexpr float kTunnelHalf = 0.45f, kTunnelTop = 1.05f;  // a tight fit: 90 cm wide
    static constexpr float kTunnelFrom = -1.5f, kTunnelTo = -13.5f;  // where it runs (z)

    GorillaSim(Mode m = Run) : mode(m) { nextTarget(); }

    // hand: positions relative to the body's standing place (metres; y up, z back).
    void step(const float hand[2][3], float ground, float dt) {
        if (dt <= 0) return;
        float move[3] = {0, 0, 0};
        int touching = 0;
        bool began[2] = {false, false};
        const float drop = 2 * kGravity * dt * dt;  // the game looks a little further down too
        for (int h = 0; h < 2; ++h) {
            float at[3], on[3];
            for (int i = 0; i < 3; ++i) at[i] = hand[h][i] + body[i];
            if (!surface(at, ground, drop, on)) continue;
            for (int i = 0; i < 3; ++i) move[i] += (touch[h] ? last_[h][i] : on[i]) - at[i];
            began[h] = true;
            ++touching;
        }
        float v[3];
        if (touching) {
            for (int i = 0; i < 3; ++i) move[i] /= float(touching), body[i] += move[i], v[i] = move[i] / dt;
        } else {
            speed[1] -= kGravity * dt;
            for (int i = 0; i < 3; ++i) body[i] += speed[i] * dt, v[i] = speed[i];
        }
        // The body can't go into the floor or the wall.
        const float floor = mode == Climb && body[2] < kWall && body[1] > kWallTop - 0.3f ? kWallTop : 0.0f;
        if (mode == Climb && floor == 0 && body[2] < kWall + 0.2f && body[1] < kWallTop) body[2] = kWall + 0.2f, speed[2] = std::max(speed[2], 0.0f);
        if (inTunnel(body[2])) {
            const float room = kTunnelHalf - 0.2f;
            if (std::fabs(body[0]) > room) body[0] = std::copysign(room, body[0]), speed[0] = 0;
            if (body[1] > 0.08f) body[1] = 0.08f, speed[1] = std::min(speed[1], 0.0f);
        }
        if (body[1] <= floor && !touching) {  // landed: it slides to a stop
            body[1] = floor, speed[1] = std::max(speed[1], 0.0f);
            const float rub = std::exp(-3.0f * dt);
            speed[0] *= rub, speed[2] *= rub;
        }
        for (int i = 0; i < 3; ++i) recent_[next_][i] = v[i];
        next_ = (next_ + 1) % kFrames;
        for (int h = 0; h < 2; ++h) {
            float at[3];
            for (int i = 0; i < 3; ++i) last_[h][i] = at[i] = hand[h][i] + body[i];
            touch[h] = surface(at, ground, drop, last_[h]) || began[h];  // at any point in the step
        }
        if (touching) {
            float mean[3] = {0, 0, 0};
            for (const auto& r : recent_) for (int i = 0; i < 3; ++i) mean[i] += r[i] / kFrames;
            const float m = std::sqrt(mean[0] * mean[0] + mean[1] * mean[1] + mean[2] * mean[2]);
            for (int i = 0; i < 3; ++i) speed[i] = m > 0.4f ? std::min(1.1f * m, 6.5f) * mean[i] / m : 0;
        }
        pace += (std::hypot(v[0], v[2]) - pace) * std::min(1.0f, dt * 3);
        highest = std::max(highest, body[1]);
        if (mode == Tag)
            for (int h = 0; h < 2; ++h)
                if (std::hypot(last_[h][0] - target[0], last_[h][1] - ground - target[1], last_[h][2] - target[2]) < 0.16f) {
                    ++hits;
                    nextTarget();
                    break;
                }
    }

    Mode mode;
    float body[3] = {0, 0, 0};   // moved so far
    float speed[3] = {0, 0, 0};  // while in the air
    bool touch[2] = {false, false};
    float pace = 0;              // m/s along the ground, smoothed
    float highest = 0;
    float target[3] = {0, 0, 0}; // to tag; y above the floor
    int hits = 0;

private:
    static constexpr float kGravity = 9.8f;
    static constexpr int kFrames = 8;

    // Is this spot in the floor or the wall? `on` = the nearest place on its surface.
    bool surface(const float at[3], float ground, float drop, float on[3]) const {
        for (int i = 0; i < 3; ++i) on[i] = at[i];
        if (mode == Climb && at[2] < kWall) {
            const float top = ground + kWallTop;
            if (at[1] - drop < top) {
                if (at[1] > top - 0.15f) on[1] = top;
                else on[2] = kWall;
                return true;
            }
            return false;
        }
        if (at[1] - drop < ground) {
            on[1] = ground;
            return true;
        }
        if (inTunnel(at[2])) {
            if (at[1] > ground + kTunnelTop) { on[1] = ground + kTunnelTop; return true; }
            if (std::fabs(at[0]) > kTunnelHalf) { on[0] = std::copysign(kTunnelHalf, at[0]); return true; }
        }
        return false;
    }
    bool inTunnel(float z) const { return mode == Tunnel && z < kTunnelFrom && z > kTunnelTo; }
    // Just further than a bent arm reaches: left, right, low and high by turns.
    void nextTarget() {
        const int n = hits % 4;
        target[0] = body[0] + (n % 2 ? 0.18f : -0.18f);
        target[1] = body[1] + (n < 2 ? 0.42f : 0.72f);
        target[2] = body[2] - 0.72f;
    }

    float last_[2][3] = {};
    float recent_[kFrames][3] = {};
    int next_ = 0;
};
