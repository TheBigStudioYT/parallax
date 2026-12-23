// Shared memory between the Parallax launcher (which turns touchpad and keyboard input
// into headset and controller poses) and the Parallax SteamVR driver (which hands them
// to SteamVR). The launcher writes; the driver reads and writes back a heartbeat.
#pragma once

#include <cstdint>

namespace vrlink {

constexpr const wchar_t* kName = L"Local\\ParallaxVrLink";
constexpr uint32_t kMagic = 0x4B4E4C50;  // "PLNK"
constexpr uint32_t kVersion = 1;

// Position in meters (x right, y up, -z forward, SteamVR standing space), rotation as a
// unit quaternion (w, x, y, z).
struct Pose {
    float pos[3];
    float rot[4];
};

enum Button : uint32_t {
    kTrigger = 1u << 0,
    kGrip = 1u << 1,
    kPrimary = 1u << 2,    // A on the right hand, X on the left
    kSecondary = 1u << 3,  // B on the right hand, Y on the left
    kMenu = 1u << 4,
    kStickClick = 1u << 5,
};

struct Hand {
    Pose pose;
    uint32_t buttons;  // Button bits
    float trigger;     // 0..1
    float grip;        // 0..1
    float stick[2];    // -1..1
};

struct State {
    uint32_t magic;
    uint32_t version;
    volatile uint32_t sequence;   // odd while the launcher is writing
    uint32_t active;              // the launcher's controls are switched on
    Pose head;
    Hand hands[2];                // 0 = left, 1 = right
    volatile uint64_t launcherTick;  // GetTickCount64() of the launcher's last write
    volatile uint64_t driverTick;    // GetTickCount64() of the driver's last read
    // How often the game has buzzed each controller. Gorilla Tag does when a hand touches
    // something. Written by the driver; stays 0 with drivers from before v0.12.0.
    volatile uint32_t buzzes[2];
};

} // namespace vrlink
