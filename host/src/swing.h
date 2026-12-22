// Measures how a hand moves from a motion controller's own accelerometer.
//
// An accelerometer can't hold a position for long: any error adds up. Over one swing
// (0.2-0.5 s) it can measure the movement itself, so this reports movement, not a place:
// the total distance travelled so far, and the current speed. Whoever uses it adds the
// movement to a hand that eases back to a resting pose.
//
// What keeps the errors small: the turn of the controller (from the gyro) takes gravity
// out; every moment the hand is still resets the speed and re-measures what is left over;
// and between such moments speed fades slowly, so an error can't run away.
#pragma once

#include <array>
#include <cstddef>

class SwingTracker {
public:
    using Vec3 = std::array<float, 3>;

    // One sample in controller axes (x right, y up, z back): accelerometer in g, gyro in
    // degrees a second, `q` the controller's orientation (w, x, y, z; controller -> world).
    void update(const float acc[3], const float gyro[3], const float q[4], float dt);
    void reset() { *this = SwingTracker{}; }

    const Vec3& travel() const { return travel_; }  // metres since the start, world axes
    const Vec3& velocity() const { return vel_; }   // metres a second
    bool still() const { return still_; }

private:
    static constexpr std::size_t kWindow = 14;  // samples looked at for "still" (70 ms)
    std::array<std::array<float, 6>, kWindow> recent_{};
    std::size_t next_ = 0, count_ = 0;
    Vec3 leftover_{};  // acceleration measured while still: tilt and sensor error (m/s^2)
    Vec3 vel_{}, travel_{};
    float steady_ = 0;  // seconds the readings have been steady
    bool still_ = false;
};
