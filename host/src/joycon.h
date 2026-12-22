// Nintendo Switch Joy-Cons as VR controllers: buttons, sticks and orientation from their
// motion sensors, read over Bluetooth HID (pair them in Windows' Bluetooth settings first).
//
// Protocol: the community's reverse-engineering notes (dekuNukem/Nintendo_Switch_Reverse_
// Engineering). Each Joy-Con is switched to its full 60 Hz report (subcommand 0x03, 0x30)
// with the motion sensor on (0x40, 1); every report carries three motion samples 5 ms apart.
// Orientation comes from the gyro, kept level by the accelerometer (a Mahony filter); the
// heading drifts slowly, so VrControl lets you recentre it.
#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class JoyCons {
public:
    // Buttons (bit masks of State::buttons).
    enum : uint32_t {
        // Right Joy-Con
        kY = 1u << 0, kX = 1u << 1, kB = 1u << 2, kA = 1u << 3, kRSR = 1u << 4, kRSL = 1u << 5,
        kR = 1u << 6, kZR = 1u << 7,
        // Shared byte
        kMinus = 1u << 8, kPlus = 1u << 9, kRStick = 1u << 10, kLStick = 1u << 11, kHome = 1u << 12,
        kCapture = 1u << 13,
        // Left Joy-Con
        kDown = 1u << 16, kUp = 1u << 17, kRight = 1u << 18, kLeft = 1u << 19, kLSR = 1u << 20,
        kLSL = 1u << 21, kL = 1u << 22, kZL = 1u << 23,
        // PS4 D-pad (either hand): arms lower / higher.
        kArmDown = 1u << 29, kArmUp = 1u << 30,
    };

    struct State {
        bool connected = false;
        ULONGLONG time = 0;     // GetTickCount64() of the last report
        uint32_t buttons = 0;
        float stick[2] = {};    // -1..1, up = +y: the hand's thumbstick in the game
        float look[2] = {};     // -1..1: turns and tilts your view (right Joy-Con / PS4 right stick)
        // Orientation of the controller in the world (w, x, y, z): x right, y up, -z the
        // way the Joy-Con points when held like a remote (top end forward, buttons up).
        float rot[4] = {1, 0, 0, 0};
        int battery = 0;        // 0..4
        uint32_t epoch = 0;     // goes up when the orientation restarts (recentre then)
        bool ps4 = false;       // a PS4 controller (DualShock 4) standing in for this hand
    };

    ~JoyCons() { stop(); }

    // Which kind of controller to look for (the launcher's drop-down).
    enum Kind { kKindJoyCon = 0, kKindPs4 = 1 };
    void setKind(int kind);
    int kind() const { return kind_; }
    // Stick dead zone (0..0.6): how far a stick must move from where it rests to count.
    // Where it rests is learnt too, so a drifting stick stays still.
    void setDeadZone(float dz) { deadZone_ = dz; }

    void start();  // looks for Joy-Cons now and every few seconds
    void stop();
    bool running() const { return running_; }

    State state(int side);  // 0 = left Joy-Con, 1 = right

    // Feeds one raw input report to the reader for `side` (exposed for tests).
    void handleReport(int side, const uint8_t* data, size_t size);
    // The Joy-Con's stored calibration (24 bytes: accel origin, accel sensitivity, gyro
    // origin, gyro sensitivity, 3 x int16 each). `user` = recalibrated in Switch settings.
    void setCalibration(int side, const uint8_t* cal24, bool user);
    bool hasCalibration(int side);

    // PS4 controllers (DualShock 4, USB or Bluetooth): each one is a whole hand. Its
    // buttons are turned into the Joy-Con ones that hand uses (see ps4Buttons), so the
    // rest of the app treats it as a Joy-Con. `report` starts with its report ID.
    void handlePs4Report(int side, const uint8_t* report, size_t size, bool bluetooth);
    // The calibration feature report (0x02 over USB, 0x05 over Bluetooth), with its ID.
    void setPs4Calibration(int side, const uint8_t* report, size_t size, bool bluetooth);

private:
    struct Device;
    void scan();
    void readLoop(Device* d);
    void ps4Loop(Device* d);
    void swapPs4Hands();

    std::atomic<bool> running_{false};
    std::atomic<int> kind_{kKindJoyCon};
    std::atomic<float> deadZone_{0.2f};
    struct StickCal {
        float cx = 0, cy = 0;        // where it rests
        float lx = 0, ly = 0;        // last reading
        float steady = 0;            // seconds it hasn't moved
        bool init = false;
    };
    void stick(StickCal& c, float x, float y, float dt, float out[2]);
    std::thread scanner_;
    std::mutex mutex_;  // guards states_ and fusion state
    State states_[2];

    struct Fusion {
        float q[4] = {1, 0, 0, 0};  // body -> world
        float bias[3] = {};         // gyro offset (dps, Joy-Con axes)
        float stillTime = 0;        // held still (loose test), seconds
        float tableTime = 0;        // lying on something (strict test), seconds
        float avg[3] = {};          // recent gyro average (~0.1 s), to see when it's still
        float tableSum[3] = {};     // gyro readings summed while lying still: the offset
        int tableCount = 0;
        float accAvg[3] = {};       // recent accelerometer average
        bool biasLearnt = false;    // any estimate yet
        bool tableLearnt = false;   // an estimate from lying still
        bool started = false;
        float integral[3] = {};     // slow gyro offset correction while playing (rad/s)
        // The gyro calibration stored in the Joy-Con (SPI flash): zero point (raw counts)
        // and degrees a second per count. Until it's read: 0 and the nominal 0.070.
        float gyroOrigin[3] = {};
        float gyroScale[3] = {0.070f, 0.070f, 0.070f};
        bool haveCalibration = false;  // from the Joy-Con
        bool haveUserCalibration = false;
        // PS4 controller: accelerometer zero and g a count, last sensor clock (5.33 us).
        float accOrigin[3] = {};
        float accScale[3] = {1 / 8192.0f, 1 / 8192.0f, 1 / 8192.0f};
        int lastStamp = -1;
        uint32_t lastPs4Buttons = 0;
        StickCal sticks[2];  // Joy-Con: [0]; PS4: [0] left, [1] right
    } fusion_[2];
    void fuse(Fusion& f, const float acc[3], const float gyro[3], float dt);

    std::mutex devicesMutex_;
    std::vector<Device*> devices_;
};
