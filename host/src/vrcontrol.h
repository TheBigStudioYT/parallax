// Turns touchpad and keyboard input into a virtual headset and two controllers, and
// sends them to Parallax's SteamVR driver through shared memory (vrlink.h).
//
// Touchpad zones (from the design sketch):
//   left third   = left hand.  Touching puts the hand on the ground under your finger:
//                  up the pad = reach forward, down the pad = pull back. Lifting the
//                  finger raises the hand. Swiping down pushes you forward.
//   middle third = right hand, the same way.
//   right third  = look around (slide to turn and look up or down).
//
// Aim mode (R): the other controls pause and sliding anywhere on the touchpad turns
// the right hand's laser. Clicking the touchpad pulls the right trigger (selects) and
// leaves aim mode. R again leaves without selecting.
//
// Input arrives as raw input with RIDEV_INPUTSINK, so it works while the game's window
// has the focus.
#pragma once

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "gorillasim.h"
#include "joycon.h"
#include "mocap.h"
#include "posemap.h"
#include "turnarm.h"
#include "vrlink.h"

class VrControl {
public:
    ~VrControl() { stop(); }

    bool start(HWND hwnd);  // registers for raw input and starts sending poses
    void stop();
    bool running() const { return running_; }

    void onRawInput(LPARAM lParam);  // WM_INPUT

    bool hasTouchpad() const { return touchpadSeen_; }
    bool driverConnected() const;  // SteamVR's driver read the poses recently

    bool aiming() const { return aiming_; }

    // For the launcher's live view.
    struct Finger { float x, y; int zone; };  // 0..1 across the pad; zone 0/1/2
    std::vector<Finger> fingers();

    // Tuning, 0.25..3 (1 = default).
    void setLookSpeed(float s) { lookSpeed_ = s; }
    void setReach(float s) { reach_ = s; }
    // Extra upward tilt (radians) for resting hands, so their lasers meet where you look.
    void setAimTilt(float r) { aimTilt_ = r; }
    // Joy-Cons: how far (degrees) the laser is turned up from the Joy-Con's top end, to
    // undo the angle SteamVR's Touch profile adds. SR raises it and SL lowers it in game.
    void setJoyAim(int deg) { joyAim_ = std::clamp(deg, kJoyAimMin, kJoyAimMax); }
    int joyAim() const { return joyAim_; }
    // Gorilla Tag mode (motion controllers): the trigger grabs with the whole hand, a hand
    // only touches the ground while its trigger is held (so the return swing doesn't drag
    // you back), and the arms move further. The launcher turns it on while the game runs.
    void setGorillaMode(bool on) { gorilla_ = on; }
    // How much lower the motion-controller arms sit (shoulders and the ground they reach), m.
    void setArmDrop(float m) { armDrop_ = std::clamp(m, 0.0f, 1.0f); }
    float armDrop() const { return armDrop_; }
    bool gorillaMode() const { return gorilla_; }
    // Turning arms (turnarm.h). Off: Joy-Cons copy how far you move, PS4 pads reach by
    // tipping. `gain`: how many degrees the arm swings for each one you turn.
    // `sitting`: small wrist turns are enough (at a table).
    // Real arms (realarm.h): like the turning ones, but the hand goes where real hands went, by
    // a recording of real play, when their controllers were turned that way.
    enum ArmStyle { kArmsCopy = 0, kArmsTurning = 1, kArmsReal = 2 };
    void setTurnArms(int style, float gain, ArmLayers layers, bool sitting = false) {
        realArms_ = style == kArmsReal;
        sitting_ = sitting;
        turnArms_ = style != kArmsCopy, turnGain_ = std::clamp(gain, 0.75f, 3.0f);
        layers_ = layers;
    }
    // Where that arm points now, in degrees: 0 = ahead, 90 = down, 180 = behind. Any thread.
    float armAngle(int hand) const { return armAngle_[hand]; }
    float armHeading(int hand) const { return armHeading_[hand]; }  // degrees, + = right
    static constexpr int kJoyAimMin = -60, kJoyAimMax = 90;
    // How far below your head a hand goes when you touch its zone (metres). Games like
    // Gorilla Tag hold your body up on your hands, so this is roughly how high you stand.
    void setHandDrop(float m) { handDrop_ = m; }

    // Webcam hands: while the tracker runs and sees a hand, that hand follows your real
    // hand (bend your index finger or pinch = trigger, curl the other fingers = grip).
    // Otherwise the touchpad and keys work as before. Gain scales the movement.
    void setMocap(Mocap* m) { mocap_ = m; }
    void setMocapGain(float g) { mocapGain_ = g; }

    // "My poses" (posemap.h): places webcam hands by blending the poses you set up.
    void setPoses(const PoseMap& p, bool on) {
        std::lock_guard<std::mutex> lock(mutex_);
        poses_ = p, posesOn_ = on, ++posesVersion_;
    }

    // Where the hands are right now, as SteamVR gets them (metres, standing space), and the
    // height of the ground they reach. For the launcher's gorilla. False while stopped.
    bool handsNow(float out[2][3], float& ground) const;
    // The launcher's test space: a gorilla moved by these hands, 90 steps a second whatever the
    // screen does. Starts over when turned on.
    void setTestSpace(bool on, GorillaSim::Mode mode = GorillaSim::Run) {
        std::lock_guard<std::mutex> lock(nowMutex_);
        testing_ = on, test_ = GorillaSim(mode);
    }
    GorillaSim testSpace() const {
        std::lock_guard<std::mutex> lock(nowMutex_);
        return test_;
    }
    // Where a pose puts a hand (the same space, facing ahead).
    void posePlace(int hand, const PoseMap::Blend& b, float out[3]) const;

    // Joy-Cons: when connected, each one drives its hand: its real rotation, a hand
    // position swung from your shoulder by where it points (Hand movement scales the arm),
    // and its buttons and stick. Home / Capture (or recenter()) sets "forward".
    void setJoyCons(JoyCons* j) { joycons_ = j; }
    void recenter() { recenterRequested_ = true; }

private:
    struct Contact {
        float x = 0, y = 0;  // 0..1
        int zone = 0;
        ULONGLONG lastSeen = 0;
    };
    struct Device {
        std::vector<unsigned char> preparsed;
        struct Link { USHORT collection; LONG minX, maxX, minY, maxY; };
        std::vector<Link> links;
        bool ok = false;
    };

    void loop();
    void readTouchpad(HANDLE device, const BYTE* report, DWORD size);
    Device& deviceInfo(HANDLE device);
    void write(const vrlink::State& s);

    HWND hwnd_ = nullptr;
    std::atomic<bool> running_{false};
    std::thread thread_;

    std::mutex mutex_;                  // guards contacts_ and keys_
    std::map<ULONG, Contact> contacts_;
    bool keys_[256] = {};
    std::atomic<bool> aiming_{false};
    std::atomic<bool> slamRequested_{false};  // Space was pressed
    std::atomic<ULONGLONG> clickUntil_{0};  // the right trigger is held until then
    std::map<HANDLE, Device> devices_;  // UI thread only
    std::atomic<bool> touchpadSeen_{false};

    HANDLE mapping_ = nullptr;
    vrlink::State* shared_ = nullptr;

    std::atomic<Mocap*> mocap_{nullptr};
    std::atomic<JoyCons*> joycons_{nullptr};
    std::atomic<bool> recenterRequested_{false};
    PoseMap poses_;              // guarded by mutex_, like the next two
    bool posesOn_ = false;
    unsigned posesVersion_ = 0;
    mutable std::mutex nowMutex_;  // guards the next three
    bool testing_ = false;
    GorillaSim test_;
    float now_[2][3] = {};
    std::atomic<float> mocapGain_{1.0f};
    std::atomic<int> joyAim_{20};
    std::atomic<bool> gorilla_{false};
    std::atomic<float> armDrop_{0.35f};
    std::atomic<bool> turnArms_{true}, realArms_{false};
    // How far below the head the controllers' hands reach the ground. Real play pushed off 73 to
    // 80 cm below; the arm lower offset (0.35) was set for the turning arms.
    float controllerGround() const { return handDrop_ + armDrop_ - (realArms_ ? 0.13f : 0.0f); }
    std::atomic<float> turnGain_{1.5f};
    std::atomic<ArmLayers> layers_{ArmLayers{}};
    std::atomic<bool> sitting_{false};
    std::atomic<float> armAngle_[2] = {0, 0}, armHeading_[2] = {0, 0};
    std::atomic<float> lookSpeed_{1.0f}, reach_{1.0f}, aimTilt_{0.0f}, handDrop_{0.55f};
};
