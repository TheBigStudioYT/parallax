// "Real arms": where a hand is, from how its controller is turned, learnt from real play.
#pragma once

// fwd, up: where the controller's front and top point (body space: right, up, back), turned from
// level and straight ahead, which stands for the resting pose. Gives the hand from the head:
// right, up, back (metres). hand: 0 left, 1 right.
void realArm(int hand, const float fwd[3], const float up[3], float place[3]);

// The turn from level made `by` times as big (small wrist moves, sitting). q: w x y z.
void biggerTurn(const float q[4], float by, float out[4]);

// The Arm turn setting (1.5 = normal) and sitting: how much bigger turns count, and pushes.
struct RealGain {
    float turn, push;
};
inline RealGain realGain(float armTurn, bool sitting) {
    const float more = (armTurn - 1.0f) * 0.6f;
    return {(1.0f + more) * (sitting ? 2.7f : 1.0f), 1.0f + 4.5f * more};
}
