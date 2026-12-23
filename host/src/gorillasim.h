// The test space: moves a gorilla by Gorilla Tag's own rules (GorillaLocomotion, MIT, by
// Another Axiom), on a flat floor: a hand that touches the ground sticks to it, so the body
// moves by as much as the hand does, the other way; lifting off keeps the average speed.
#pragma once

#include <algorithm>
#include <cmath>

class GorillaSim {
public:
    // hand: positions relative to the body's standing place (metres; y up, z back).
    void step(const float hand[2][3], float ground, float dt) {
        if (dt <= 0) return;
        float move[3] = {0, 0, 0};
        int touching = 0;
        const float drop = 2 * kGravity * dt * dt;  // the game looks a little further down too
        for (int h = 0; h < 2; ++h) {
            float at[3];
            for (int i = 0; i < 3; ++i) at[i] = hand[h][i] + body[i];
            if (!(at[1] - drop < ground)) continue;
            if (touch[h]) for (int i = 0; i < 3; ++i) move[i] += last_[h][i] - at[i];
            else move[1] += ground - at[1];
            ++touching;
        }
        float v[3];
        if (touching) {
            for (int i = 0; i < 3; ++i) move[i] /= float(touching), body[i] += move[i], v[i] = move[i] / dt;
        } else {
            speed[1] -= kGravity * dt;
            for (int i = 0; i < 3; ++i) body[i] += speed[i] * dt, v[i] = speed[i];
            if (body[1] <= 0) {  // landed: it slides to a stop
                body[1] = 0, speed[1] = 0;
                const float rub = std::exp(-3.0f * dt);
                speed[0] *= rub, speed[2] *= rub;
            }
        }
        for (int i = 0; i < 3; ++i) recent_[next_][i] = v[i];
        next_ = (next_ + 1) % kFrames;
        for (int h = 0; h < 2; ++h) {
            for (int i = 0; i < 3; ++i) last_[h][i] = hand[h][i] + body[i];
            touch[h] = last_[h][1] - drop < ground;
            if (touch[h]) last_[h][1] = ground;
        }
        if (touching) {
            float mean[3] = {0, 0, 0};
            for (const auto& r : recent_) for (int i = 0; i < 3; ++i) mean[i] += r[i] / kFrames;
            const float m = std::sqrt(mean[0] * mean[0] + mean[1] * mean[1] + mean[2] * mean[2]);
            for (int i = 0; i < 3; ++i) speed[i] = m > 0.4f ? std::min(1.1f * m, 6.5f) * mean[i] / m : 0;
        }
    }

    float body[3] = {0, 0, 0};   // moved so far
    float speed[3] = {0, 0, 0};  // while in the air
    bool touch[2] = {false, false};

private:
    static constexpr float kGravity = 9.8f;
    static constexpr int kFrames = 8;
    float last_[2][3] = {};
    float recent_[kFrames][3] = {};
    int next_ = 0;
};
