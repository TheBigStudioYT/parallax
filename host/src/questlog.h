// Records how a real headset and its two controllers move while you play in SteamVR (a Quest
// over Steam Link or Meta Link), so Parallax's arms can be measured against real ones. Only
// positions, rotations and button states are read: no pictures, no sound, nothing from the game.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class QuestLog {
public:
    ~QuestLog() { disconnect(); }

    // Watches SteamVR on its own thread until disconnect(). Looks again every second or so.
    void connect();
    void disconnect();

    struct Status {
        bool steamVr = false;   // connected to a running SteamVR
        bool headset = false, left = false, right = false;  // seen and tracked right now
        bool parallax = false;  // it's our own virtual headset, not a real one
        std::string name;       // the headset's model
        std::string problem;
    };
    Status status();

    void startRecording(double begin);  // begin: JoyCons::nowSeconds() at time 0
    // One entry each 1/60 s: u32 microseconds, then headset, left, right: i16 x3 position (0.1 mm
    // steps, clamped), i16 x4 rotation (w x y z, 1/32767), then u8 tracked bits (1 2 4) and
    // u8 x4 trigger and grip of each hand (0-255).
    static constexpr size_t kEntry = 4 + 3 * 14 + 1 + 4;
    std::vector<uint8_t> stopRecording();

private:
    void run();

    std::thread thread_;
    std::atomic<bool> running_{false};
    std::mutex mutex_;  // guards the rest
    Status status_;
    bool recording_ = false;
    double begin_ = 0;
    std::vector<uint8_t> record_;
};
