// "Turning arms": where a hand goes when a controller can only tell how it is turned, and
// roughly how it moves for a moment. Turning is in charge; each layer adds one thing to it.
//   turning  the hand is the end of an arm that turns round the shoulder
//   reach    a quick punch stretches the arm out for a moment
//   climb    trigger pressed while pointing up: hold on to what's in front and pull down
//   power    the faster the swing, the further each push goes
// (Jumping needs both hands: JumpSense.)
//
// Always: the elbow stays bent. Without the trigger the hand is tucked in and held off
// whatever it brushes against. With it, the hand touches the ground only while it pulls: when
// a pull fades it lets go, so you glide on instead of braking.
#pragma once

struct ArmLayers {
    bool reach = true, jump = true, climb = true, power = true;
};

class TurnArm {
public:
    struct Input {
        float tip = 0;          // rad: 0 level, + down, more than pi/2 = pointing back
        float heading = 0;      // rad, + = right
        float thrust = 0;       // m/s the way the controller points (from its motion sensors)
        bool pressing = false;  // the trigger, in Gorilla Tag mode
        bool gorilla = false;
        bool touched = false;   // the hand just touched something (the game buzzed it)
        float shoulder = 0.82f, ground = 0.2f;  // heights (m)
        float reach = 1;        // the Arm reach setting
        float gain = 1.5f;      // arm degrees for each one you turn
        bool otherHolds = false;  // the other hand has a grip on the wall
        // Sitting at a table: small wrist turns do what big swings do standing, and the middle
        // of a swing is just below level, so nothing has to reach down to the table.
        bool sitting = false;
        ArmLayers on;
        // Real arms: the hand's place from the head (right, up, back), from realArm(). The arm
        // above is then only used for climbing.
        bool real = false;
        float place[3] = {0, 0, 0};
        float push = 1;         // how much further each pull along the ground goes than the hand
    };
    void update(int hand, const Input& in, float dt);

    // The hand, from the middle of the body (metres; y = height).
    float side = 0, y = 0, ahead = 0;
    float tipRate = 0;     // rad/s the controller itself turns, + = down
    float angle = 0;       // the arm's: 0 ahead, pi/2 down
    bool holding = false;  // on the ground, or pulling on a wall
    bool climbing = false;
    bool grips() const { return holding && climbing && contact_; }

private:
    bool real(float dt, const Input& in);  // is the hand pulling along the ground?
    float place_[3] = {0, 0, 0};           // in.place, smoothed: controllers report in steps
    bool placed_ = false;
    bool pressed_ = false;
    bool started_ = false, sat_ = false;
    float turn_ = 0;      // while holding the furthest pull, else the furthest back up
    float lastAngle_ = 0, lastTip_ = 0;
    float wall_ = 0;      // m in front where it last touched something...
    float wallAge_ = 9;   // ... and how long ago (s)
    bool overhead_ = false;  // took hold pointing steeply up, with no wall known: a branch?
    bool missed_ = false;    // there was nothing: look for a wall next time
    float letGo_ = 0;     // m in front, once it lets go
    float rate_ = 0;      // rad/s the arm turns
    float best_ = 0;      // the fastest it has turned in this pull
    float lastBack_ = 0, backRate_ = 0, pulled_ = 0;  // real arms: m, m/s, m pulled so far
    float heldBack_ = 0;
    float letGoFor_ = 9;  // s
    float bestBack_ = 0, ahead_ = 0;  // ahead_: how far the push got ahead of the hand (m)
    bool pulling_ = false;
    float dodge_ = 0;     // m pulled in, after brushing against something
    float bend_ = 1;      // 1 = straight
    float stretch_ = 0;   // m, from punching
    float climbOut_ = 0;  // m in front, while climbing
    float held_ = 0;      // s since it took hold
    float since_ = 0;     // s since it touched
    bool contact_ = false; // it has touched since
    float extra_ = 0;     // m the push is ahead of the arm (power)
};

// Both hands slam down together, triggers held: a jump, as strong as the slam was fast. Sitting,
// a flick up with both wrists instead (nothing to hit): flickSpeed() turns that into the same scale.
class JumpSense {
public:
    // Downward speed of each hand (m/s). Returns 0, or how strong: just over 0 to 1.
    // `fast`: slower than this (m/s) isn't a slam.
    float update(const float down[2], bool triggers, double now, float fast = 1.5f);
    static float flickSpeed(float tipRate) { return -tipRate / 2.0f; }

private:
    double fast_[2] = {-10, -10}, last_ = -10, began_ = 0;
    float peak_[2] = {0, 0};
};
