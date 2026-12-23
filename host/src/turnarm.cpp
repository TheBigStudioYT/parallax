#include "turnarm.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr float kPi = 3.14159265f;
constexpr float kArmLevel = 0.61f;    // controller level: the arm hangs 35 degrees below ahead
constexpr float kSitLevel = 0.87f;    // ... and 50 degrees when sitting...
constexpr float kSitting = 2.7f;      // ... where each degree counts this many times more
constexpr float kUpFrom = 0.30f, kUpMore = 1.6f;  // rad: tipped up more than 17 degrees, each degree
                                                  // counts this much more: all the way up at about 45
constexpr float kArmLonger = 1.18f;   // a pulling arm's length over shoulder height: how long it sweeps the ground
constexpr float kArmLift = 0.105f;    // rad: swinging this far forward lifts the hand...
constexpr float kArmPlant = 0.07f;    // ... and this far back puts it down again
constexpr float kTucked = 0.64f;      // the arm's length when it isn't pulling, of a pulling one's
constexpr float kFurthest = 0.80f;    // m, shoulder to hand, ever: two 0.44 m bones, so 130 degrees at the elbow
constexpr float kHover = 0.10f;       // m above the ground when not pulling
constexpr float kFades = 0.45f;       // a pull slower than this much of its best is over
constexpr float kDodge = 0.16f, kDodgeMost = 0.40f, kDodgeTime = 0.8f;  // m, m, s: off what it brushed against
constexpr float kThrustMin = 0.35f;   // m/s: slower than this isn't a punch
constexpr float kStretchGain = 2.0f, kStretchMax = 0.45f;
constexpr float kClimbStart = -0.05f; // rad: pointing about 25 degrees up
// A climbing hand reaches out to find the wall, fast then slower. The wall only holds a hand
// that presses into it, but pressing moves you away from it: so once it touches, just barely.
constexpr float kClimbNear = 0.30f, kClimbFar = 0.72f;               // m in front
constexpr float kFindFast = 2.5f, kFindSlow = 0.6f, kPress = 0.02f;  // m/s
constexpr float kHandLag = 0.02f;     // s
constexpr float kSettle = 0.05f, kSettlePress = 0.15f;  // s, m/s: follow you if touching nudged you back
constexpr float kFindTime = 0.30f;    // s: by then it's on something, or there's nothing there
constexpr float kOverhead = -1.0f, kOverheadOut = 0.22f;  // rad: pointing about 38 degrees up; m in front, at most
constexpr float kForget = 6.0f;       // s after which a wall is taken to be gone
constexpr float kClimbOff = 0.12f;    // m back, clear of the wall, on the way up
constexpr float kClimbLift = 0.35f;   // rad: hangs on by this hand until the other one has touched
constexpr float kPushSlow = 2.0f, kPushFast = 9.0f;   // rad/s: gentle and hard swings...
constexpr float kPushLeast = 0.6f, kPushMost = 1.5f;  // ... and how far they push

float ease(float time, float dt) { return 1 - std::exp(-dt / time); }
}  // namespace

void TurnArm::update(int hand, const Input& in, float dt) {
    const float gain = in.gain * (in.sitting ? kSitting : 1.0f), level = in.sitting ? kSitLevel : kArmLevel;
    if (!started_ || sat_ != in.sitting) started_ = true, sat_ = in.sitting, lastAngle_ = std::clamp(level + gain * in.tip, -kPi / 2, 2.9f), lastTip_ = in.tip, rate_ = 0;
    angle = std::clamp(level + gain * (in.tip - (in.sitting ? 0.0f : kUpMore) * std::max(0.0f, -in.tip - kUpFrom)), -kPi / 2, 2.9f);
    rate_ += ((angle - lastAngle_) / dt - rate_) * ease(0.03f, dt);
    tipRate += ((in.tip - lastTip_) / dt - tipRate) * ease(0.03f, dt);
    lastTip_ = in.tip;

    // Held trigger: the hand is on the ground only while it pulls back. It lifts by itself on
    // the way forward (there it would throw you back) and when a pull fades (there it would
    // brake you). A climbing hand holds on until it goes up again.
    if (!in.pressing) {
        holding = climbing = false;
    } else if (!pressed_) {
        climbing = in.on.climb && angle < kClimbStart;
        holding = climbing, turn_ = angle, best_ = 0;
    } else if (holding) {
        turn_ = std::max(turn_, angle);
        best_ = std::max(best_, rate_);
        const bool faded = !climbing && best_ > 0.5f && rate_ < kFades * best_;
        if (faded || angle < turn_ - (climbing && !in.otherHolds ? kClimbLift : kArmLift)) holding = false, turn_ = angle;
    } else {
        turn_ = std::min(turn_, angle);
        if (in.on.climb && turn_ < kClimbStart) climbing = true;
        if (climbing && angle > 0.9f) climbing = false;  // back to the ground
        if (rate_ <= 0) turn_ = angle;                   // a new pull starts from here
        if (angle > turn_ + kArmPlant) holding = true, turn_ = angle, best_ = 0;
    }
    pressed_ = in.pressing;
    const float arm = holding ? turn_ : angle;

    // Reach. A punch moves the controller the way it points without turning it much; a swing
    // turns it. The sensors can only tell quick moves, so the arm goes back by itself.
    const bool onGround = holding && !climbing;
    float thrust = std::fabs(in.thrust) > kThrustMin * (in.sitting ? 0.6f : 1.0f) ? in.thrust * (in.sitting ? 2.0f : 1.0f) : 0.0f;
    thrust *= std::clamp(1.0f - (std::fabs(tipRate) - 3.0f) / 3.0f, 0.0f, 1.0f);
    if (!in.on.reach || onGround) stretch_ -= stretch_ * ease(0.05f, dt);
    else stretch_ = std::clamp(stretch_ + thrust * kStretchGain * dt, -0.15f, kStretchMax) * std::exp(-dt / (thrust > 0 ? 3.0f : 0.45f));
    // Reaching up unfolds it as well, trigger or not: up to the longest it gets.
    const float up = std::clamp(-angle / 1.2f, 0.0f, 1.0f);
    bend_ += ((holding || climbing ? 1.0f : kTucked + (1 - kTucked) * up) - bend_) * ease(holding ? 0.03f : 0.06f, dt);
    // Brushed against something without pulling: off it at once, so it can't hold you.
    if (in.touched && !holding) dodge_ = std::min(dodge_ + kDodge, kDodgeMost);
    dodge_ -= dodge_ * ease(kDodgeTime, dt);

    const float full = std::max(0.3f, in.shoulder - in.ground) * kArmLonger * std::max(in.reach, 0.85f);
    const float length = std::min(full * bend_ + stretch_ + std::max(0.0f, kFurthest - full) * up, kFurthest);
    float out = length * std::cos(arm);
    y = in.shoulder - length * std::sin(arm);

    // Power: each bit of the pull counts for more in a fast swing, for less in a slow one.
    const float turned = holding && in.on.power ? std::max(0.0f, arm - lastAngle_) : 0.0f;
    if (turned > 0 && turned < 0.5f) {
        const float push = kPushLeast + (kPushMost - kPushLeast) *
                                            std::clamp((std::fabs(rate_) - kPushSlow) / (kPushFast - kPushSlow), 0.0f, 1.0f);
        const float along = climbing ? length * std::cos(arm) : length * std::sin(arm);
        if (climbing || y < in.ground) extra_ = std::clamp(extra_ + (push - 1) * std::max(along, 0.0f) * turned, -0.45f, 0.45f);
    }
    if (!holding) extra_ -= extra_ * ease(0.07f, dt);
    lastAngle_ = arm;

    wallAge_ += dt;
    if (climbing) {
        if (holding) {
            if (held_ == 0) contact_ = false, overhead_ = angle < kOverhead && wallAge_ > kForget && !missed_;
            held_ += dt;
            // Straight above you: the hand stays up there and only then feels its way forward.
            const float find = overhead_ ? kFindSlow : climbOut_ < std::max(kClimbNear, wall_ - 0.02f) ? kFindFast : kFindSlow;
            if (in.touched && !contact_) {
                // The real hand trails this one a little (VrControl smooths it): without
                // taking that back it would keep pushing after it has touched.
                contact_ = true, missed_ = false, wallAge_ = 0;
                wall_ = climbOut_ -= find * kHandLag;
            }
            since_ = contact_ ? since_ + dt : 0;
            const float speed = contact_ ? (since_ < kSettle ? kSettlePress : kPress) : held_ > (overhead_ ? 1.0f : kFindTime) ? kPress : find;
            climbOut_ = std::min(climbOut_ + speed * dt, overhead_ && !contact_ ? std::max(kOverheadOut, climbOut_) : kClimbFar);
            letGo_ = climbOut_ - kClimbOff;
        } else {
            if (held_ > 0 && overhead_) missed_ = !contact_;
            held_ = 0;
            climbOut_ += (letGo_ - climbOut_) * ease(0.03f, dt);
        }
        out = climbOut_;
        y = std::max(y - extra_, holding ? in.ground - 0.015f : in.ground + kHover);  // (never through the floor: that throws you up)
    } else {
        climbOut_ = letGo_ = std::clamp(out, 0.0f, kClimbNear);
        if (wallAge_ > kForget) wall_ = 0;
        if (!in.pressing) missed_ = false;
        held_ = 0;
        out -= extra_;
        const float touch = in.ground - 0.015f;
        if (!in.gorilla) y = std::max(y, in.ground);
        else if (!holding) y = std::max(y, in.ground + kHover + 0.5f * dodge_);
        else if (y < touch) y = touch + 0.15f * (y - touch);  // a push lifts you a little
    }
    if (!holding && !climbing) out *= 1 - dodge_ / kFurthest;
    // The elbow stays bent, whatever the layers add. A hand on a wall keeps its hold: it reaches
    // less high there instead of coming away.
    if (climbing) y = std::min(y, in.shoulder + std::sqrt(std::max(0.0f, kFurthest * kFurthest - out * out)));
    const float drop = in.shoulder - y, most = std::sqrt(std::max(0.0f, kFurthest * kFurthest - drop * drop));
    out = std::clamp(out, -most, most);
    side = (hand == 0 ? -0.22f : 0.22f) + out * std::sin(in.heading);
    ahead = climbing ? out : out * std::cos(in.heading);  // a wobble mustn't pull it off the wall
}

float JumpSense::update(const float down[2], bool triggers, double now) {
    constexpr float kFast = 1.5f, kHardest = 4.0f;  // m/s
    constexpr double kTogether = 0.15, kAgain = 0.7;
    for (int h = 0; h < 2; ++h) {
        if (now - fast_[h] > kTogether) peak_[h] = 0;
        if (down[h] > kFast) fast_[h] = now, peak_[h] = std::max(peak_[h], down[h]);
    }
    if (!triggers || peak_[0] <= 0 || peak_[1] <= 0 || now - last_ < kAgain) {
        began_ = now;
        return 0;
    }
    if (now - began_ < 0.03) return 0;  // let the slam reach its full speed
    last_ = now;
    const float speed = std::min(peak_[0], peak_[1]);
    peak_[0] = peak_[1] = 0;
    return std::clamp((speed - kFast) / (kHardest - kFast), 0.05f, 1.0f);
}
