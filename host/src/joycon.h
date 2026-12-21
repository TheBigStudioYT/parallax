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
    };

    struct State {
        bool connected = false;
        ULONGLONG time = 0;     // GetTickCount64() of the last report
        uint32_t buttons = 0;
        float stick[2] = {};    // -1..1, up = +y
        // Orientation of the controller in the world (w, x, y, z): x right, y up, -z the
        // way the Joy-Con points when held like a remote (top end forward, buttons up).
        float rot[4] = {1, 0, 0, 0};
        int battery = 0;        // 0..4
        uint32_t epoch = 0;     // goes up when the orientation restarts (recentre then)
    };

    ~JoyCons() { stop(); }

    void start();  // looks for Joy-Cons now and every few seconds
    void stop();
    bool running() const { return running_; }

    State state(int side);  // 0 = left Joy-Con, 1 = right

    // Feeds one raw input report to the reader for `side` (exposed for tests).
    void handleReport(int side, const uint8_t* data, size_t size);

private:
    struct Device;
    void scan();
    void readLoop(Device* d);

    std::atomic<bool> running_{false};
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
        // Each gyro axis (controller frame) checks itself against the accelerometer and
        // flips if it keeps disagreeing. Start: yaw and pitch reversed relative to the
        // accelerometer axes (the first real test turned left when you turned right).
        float gyroSign[3] = {-1, -1, 1};
        float signVotes[3] = {};
        float lastUp[3] = {};
    } fusion_[2];

    std::mutex devicesMutex_;
    std::vector<Device*> devices_;
};
