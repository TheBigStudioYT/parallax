// "My poses": you hold a pose for each direction, however is comfortable, and from then on
// what the webcam sees is described as a blend of those poses ("70% forward, 30% down").
// VrControl turns the blend into a hand position.
#pragma once

#include <array>
#include <string>

class PoseMap {
public:
    enum Pose { Rest, Forward, Back, Left, Right, Up, Down, kPoses };

    // What the camera sees of one hand: across and down the picture (in picture heights),
    // how near it looks, and how it is turned. Scaled so that equal steps count about equally.
    using Look = std::array<float, 4>;
    // `pts`: Mocap::Hand's joints; `aspect`: camera width / height.
    static Look measure(const float pts[21][3], float aspect);
    static float distance(const Look& a, const Look& b);

    // How far the hand is toward each direction: 0 at rest, 1 in the pose you set.
    struct Blend {
        float right = 0, up = 0, back = 0;  // negative = left, down, forward
    };
    Blend blend(int hand, const Look& look) const;
    // The blend of a pose itself (what the app shows you to copy).
    static Blend goal(Pose p);

    void set(int hand, Pose p, const Look& look) { look_[hand][p] = look, has_[hand][p] = true; }
    void clear(int hand, Pose p) { has_[hand][p] = false; }
    bool has(int hand, Pose p) const { return has_[hand][p]; }
    const Look& look(int hand, Pose p) const { return look_[hand][p]; }
    bool complete() const;

    // Would the camera confuse this pose with rest, or with a mix of the others? 0 = the
    // same, 1 = clearly its own.
    float clarity(int hand, Pose p) const;

    std::string save() const;
    bool load(const std::string& s);  // false (and unchanged) if `s` isn't a saved map

private:
    std::array<float, 4> direction(int hand, int pose) const;  // from rest; a guess if not set
    float solve(int hand, const Look& look, int without, std::array<float, kPoses>& amount) const;

    std::array<std::array<Look, kPoses>, 2> look_{};
    std::array<std::array<bool, kPoses>, 2> has_{};
};
