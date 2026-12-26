#include "vrcontrol.h"
#include "realarm.h"

// mingw's HID headers lack extern "C".
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>

namespace {
// Joy-Cons: measured swings come out a little short (tools/joycon_sim), and people swing less
// far sitting at a desk than in a headset.
constexpr float kSwingGain = 1.4f;
// Joy-Cons + webcam.
constexpr double kCameraDelay = 0.045;    // s from the real movement to the frame arriving
constexpr float kPalm = 0.095f;           // m, wrist to middle knuckle
constexpr float kLens = 1.2f;             // a webcam's focal length, in picture heights
constexpr float kFixTime = 0.07f;         // s to follow the camera sideways and up / down...
constexpr float kFixDepthTime = 0.14f;    // ... and forward / back


constexpr USHORT kPageGeneric = 0x01, kPageDigitizer = 0x0D;
constexpr USHORT kUsageX = 0x30, kUsageY = 0x31;
constexpr USHORT kUsageTouchpad = 0x05, kUsageTipSwitch = 0x42, kUsageContactId = 0x51, kUsageContactCount = 0x54;

constexpr float kPi = 3.14159265f;

// The "1 euro" filter: smooths small shakes strongly but follows fast moves closely.
struct OneEuro {
    bool init = false;
    float x = 0, dx = 0;
    void reset() { init = false; }
    static float alpha(float dt, float cutoff) { return 1.0f / (1.0f + 1.0f / (2 * kPi * cutoff * dt)); }
    float filter(float value, float dt, float minCutoff, float beta) {
        if (!init) {
            init = true;
            x = value;
            dx = 0;
            return x;
        }
        dx += alpha(dt, 1.0f) * ((value - x) / dt - dx);
        x += alpha(dt, minCutoff + beta * std::fabs(dx)) * (value - x);
        return x;
    }
};

// Sleep() on Windows rounds up to about 16 ms, and more so for a program behind a full-screen
// game: hands updated that rarely look choppy at 90 frames a second. This timer keeps its time.
class PreciseWait {
public:
    PreciseWait() {
        // Don't slow this program down while the game is in front.
        PROCESS_POWER_THROTTLING_STATE p{};
        p.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        p.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | 0x4 /* ignore timer resolution */;
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &p, sizeof(p));
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* high resolution, Windows 10 1803+ */, TIMER_ALL_ACCESS);
    }
    ~PreciseWait() { if (timer_) CloseHandle(timer_); }
    PreciseWait(const PreciseWait&) = delete;
    PreciseWait& operator=(const PreciseWait&) = delete;
    void ms(int n) const {
        LARGE_INTEGER due;
        due.QuadPart = -10000LL * n;
        if (!timer_ || !SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) Sleep(DWORD(n));
        else WaitForSingleObject(timer_, 50);
    }

private:
    HANDLE timer_ = nullptr;
};

struct Quat { float w, x, y, z; };
Quat mul(const Quat& a, const Quat& b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
Quat yawQ(float a) { return {std::cos(a / 2), 0, std::sin(a / 2), 0}; }
Quat pitchQ(float a) { return {std::cos(a / 2), std::sin(a / 2), 0, 0}; }
void rotate(const Quat& q, const float v[3], float out[3]) {
    const Quat p = mul(mul(q, Quat{0, v[0], v[1], v[2]}), Quat{q.w, -q.x, -q.y, -q.z});
    out[0] = p.x, out[1] = p.y, out[2] = p.z;
}

void setPose(vrlink::Pose& p, const float pos[3], const Quat& q) {
    for (int i = 0; i < 3; ++i) p.pos[i] = pos[i];
    p.rot[0] = q.w;
    p.rot[1] = q.x;
    p.rot[2] = q.y;
    p.rot[3] = q.z;
}

} // namespace

bool VrControl::start(HWND hwnd) {
    if (running_) return true;
    hwnd_ = hwnd;
    if (!mapping_) {
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(vrlink::State),
                                      vrlink::kName);
        if (mapping_)
            shared_ = static_cast<vrlink::State*>(
                MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(vrlink::State)));
        if (!shared_) return false;
    }
    RAWINPUTDEVICE devices[3] = {
        {kPageDigitizer, kUsageTouchpad, RIDEV_INPUTSINK, hwnd},
        {kPageGeneric, 0x06, RIDEV_INPUTSINK, hwnd},  // keyboard
        {kPageGeneric, 0x02, RIDEV_INPUTSINK, hwnd},  // mouse: a touchpad click arrives as a left click
    };
    if (!RegisterRawInputDevices(devices, 3, sizeof(RAWINPUTDEVICE))) return false;
    aiming_ = false;
    running_ = true;
    thread_ = std::thread([this] { loop(); });
    return true;
}

void VrControl::stop() {
    if (!running_) return;
    running_ = false;
    if (thread_.joinable()) thread_.join();
    RAWINPUTDEVICE devices[3] = {
        {kPageDigitizer, kUsageTouchpad, RIDEV_REMOVE, nullptr},
        {kPageGeneric, 0x06, RIDEV_REMOVE, nullptr},
        {kPageGeneric, 0x02, RIDEV_REMOVE, nullptr},
    };
    RegisterRawInputDevices(devices, 3, sizeof(RAWINPUTDEVICE));
    aiming_ = false;
    if (shared_) {
        shared_->active = 0;
        UnmapViewOfFile(shared_);
    }
    if (mapping_) CloseHandle(mapping_);
    shared_ = nullptr;
    mapping_ = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    contacts_.clear();
    std::memset(keys_, 0, sizeof(keys_));
}

bool VrControl::driverConnected() const {
    return shared_ && GetTickCount64() - shared_->driverTick < 1500;
}

std::vector<VrControl::Finger> VrControl::fingers() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Finger> out;
    for (const auto& c : contacts_) out.push_back({c.second.x, c.second.y, c.second.zone});
    return out;
}

// --- raw input -------------------------------------------------------------------

VrControl::Device& VrControl::deviceInfo(HANDLE handle) {
    auto it = devices_.find(handle);
    if (it != devices_.end()) return it->second;
    Device& d = devices_[handle];
    UINT size = 0;
    GetRawInputDeviceInfoW(handle, RIDI_PREPARSEDDATA, nullptr, &size);
    if (size == 0) return d;
    d.preparsed.resize(size);
    if (GetRawInputDeviceInfoW(handle, RIDI_PREPARSEDDATA, d.preparsed.data(), &size) == UINT(-1)) return d;
    auto pp = reinterpret_cast<PHIDP_PREPARSED_DATA>(d.preparsed.data());
    HIDP_CAPS caps;
    if (HidP_GetCaps(pp, &caps) != HIDP_STATUS_SUCCESS) return d;
    std::vector<HIDP_VALUE_CAPS> values(caps.NumberInputValueCaps);
    USHORT count = caps.NumberInputValueCaps;
    if (count == 0 || HidP_GetValueCaps(HidP_Input, values.data(), &count, pp) != HIDP_STATUS_SUCCESS) return d;
    // One link collection per finger; each has an X and a Y.
    for (USHORT i = 0; i < count; ++i) {
        const auto& v = values[i];
        if (v.UsagePage != kPageGeneric) continue;
        USHORT usage = v.IsRange ? v.Range.UsageMin : v.NotRange.Usage;
        auto link = std::find_if(d.links.begin(), d.links.end(),
                                 [&](const Device::Link& l) { return l.collection == v.LinkCollection; });
        if (usage != kUsageX && usage != kUsageY) continue;
        if (link == d.links.end()) {
            d.links.push_back({v.LinkCollection, 0, 1, 0, 1});
            link = d.links.end() - 1;
        }
        if (usage == kUsageX) { link->minX = v.LogicalMin; link->maxX = v.LogicalMax; }
        else { link->minY = v.LogicalMin; link->maxY = v.LogicalMax; }
    }
    d.ok = !d.links.empty();
    return d;
}

void VrControl::readTouchpad(HANDLE handle, const BYTE* report, DWORD size) {
    Device& d = deviceInfo(handle);
    if (!d.ok) return;
    touchpadSeen_ = true;
    auto pp = reinterpret_cast<PHIDP_PREPARSED_DATA>(d.preparsed.data());
    PCHAR r = reinterpret_cast<PCHAR>(const_cast<BYTE*>(report));

    // Touchpads report up to N fingers per report ("parallel"), or one or two per
    // report with the count only in the first ("hybrid").
    static ULONG remaining = 0;
    ULONG count = 0;
    if (HidP_GetUsageValue(HidP_Input, kPageDigitizer, 0, kUsageContactCount, &count, pp, r, size) ==
            HIDP_STATUS_SUCCESS && count > 0)
        remaining = count;

    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& link : d.links) {
        if (remaining == 0) break;
        --remaining;
        ULONG x = 0, y = 0, id = 0;
        if (HidP_GetUsageValue(HidP_Input, kPageGeneric, link.collection, kUsageX, &x, pp, r, size) !=
                HIDP_STATUS_SUCCESS ||
            HidP_GetUsageValue(HidP_Input, kPageGeneric, link.collection, kUsageY, &y, pp, r, size) !=
                HIDP_STATUS_SUCCESS)
            continue;
        HidP_GetUsageValue(HidP_Input, kPageDigitizer, link.collection, kUsageContactId, &id, pp, r, size);
        USAGE usages[16];
        ULONG n = 16;
        bool tip = false;
        if (HidP_GetUsages(HidP_Input, kPageDigitizer, link.collection, usages, &n, pp, r, size) ==
            HIDP_STATUS_SUCCESS)
            for (ULONG i = 0; i < n; ++i) tip = tip || usages[i] == kUsageTipSwitch;

        if (!tip) {
            contacts_.erase(id);
            continue;
        }
        float fx = float(LONG(x) - link.minX) / float(std::max<LONG>(1, link.maxX - link.minX));
        float fy = float(LONG(y) - link.minY) / float(std::max<LONG>(1, link.maxY - link.minY));
        fx = std::clamp(fx, 0.0f, 1.0f);
        fy = std::clamp(fy, 0.0f, 1.0f);
        auto it = contacts_.find(id);
        if (it == contacts_.end()) {
            Contact c;
            c.zone = std::min(2, int(fx * 3));  // a finger keeps the zone it landed in
            it = contacts_.emplace(id, c).first;
        }
        it->second.x = fx;
        it->second.y = fy;
        it->second.lastSeen = now;
    }
}

void VrControl::onRawInput(LPARAM lParam) {
    UINT size = 0;
    GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
    if (size == 0) return;
    std::vector<BYTE> buf(size);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buf.data(), &size,
                        sizeof(RAWINPUTHEADER)) != size)
        return;
    const RAWINPUT* in = reinterpret_cast<const RAWINPUT*>(buf.data());
    if (in->header.dwType == RIM_TYPEKEYBOARD) {
        USHORT vk = in->data.keyboard.VKey;
        if (vk < 256) {
            std::lock_guard<std::mutex> lock(mutex_);
            const bool down = !(in->data.keyboard.Flags & RI_KEY_BREAK);
            if (vk == 'R' && down && !keys_[vk]) aiming_ = !aiming_;  // R toggles aim mode
            if (vk == VK_SPACE && down && !keys_[vk] && !aiming_) slamRequested_ = true;
            keys_[vk] = down;
        }
    } else if (in->header.dwType == RIM_TYPEMOUSE) {
        // A click (touchpad press or tap) in aim mode selects: pull the right trigger
        // briefly and leave aim mode.
        if (aiming_ && (in->data.mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN)) {
            clickUntil_ = GetTickCount64() + 150;
            aiming_ = false;
        }
    } else if (in->header.dwType == RIM_TYPEHID) {
        const RAWHID& hid = in->data.hid;
        for (DWORD i = 0; i < hid.dwCount; ++i)
            readTouchpad(in->header.hDevice, hid.bRawData + i * hid.dwSizeHid, hid.dwSizeHid);
    }
}

// --- turning input into poses ------------------------------------------------------

void VrControl::write(const vrlink::State& s) {
    if (!shared_) return;
    shared_->sequence = shared_->sequence + 1;  // odd: writing
    MemoryBarrier();
    const uint64_t driverTick = shared_->driverTick;
    uint32_t sequence = shared_->sequence;
    std::memcpy(shared_, &s, offsetof(vrlink::State, buzzes));  // the rest is the driver's
    shared_->sequence = sequence;
    shared_->driverTick = driverTick;
    MemoryBarrier();
    shared_->sequence = sequence + 1;  // even: done
}

constexpr float kHandDownSpeed = 4.0f;  // m/s
constexpr float kSlamReachMs = 60.0f;   // Space: hands get into place...
constexpr float kSlamPushMs = 110.0f;   // ...then push this long
constexpr float kSlamLength = 1.2f;     // and this far (m)

constexpr float kHeadHeight = 1.1f;

// A jump (both hands slam down): onto the ground, then down through it.
constexpr double kJumpSet = 0.045, kJumpPush = 0.07;  // s
constexpr float kJumpLeast = 0.16f, kJumpMost = 0.35f;  // m pushed, by how hard you slam

// Where the blend of your poses puts a webcam hand, relative to the head (metres): resting
// at your side, a little above the ground; "down" touches the ground just before the full pose.
void placeBlend(int h, const PoseMap::Blend& b, float g, float ground, float out[3]) {
    const float side = h == 0 ? -0.22f : 0.22f;
    out[0] = (side + 0.38f * b.right) * g;
    out[0] = h == 0 ? std::min(out[0], -0.05f) : std::max(out[0], 0.05f);  // arms never cross
    const float rest = 0.22f * g;
    out[1] = ground + rest + (b.up > 0 ? 0.50f * g * b.up : (rest + 0.02f) / 0.8f * b.up);
    out[1] = std::max(out[1], ground - 0.10f);
    out[2] = (-0.12f + (b.back < 0 ? 0.48f : 0.42f) * b.back) * g;
}

bool VrControl::handsNow(float out[2][3], float& ground) const {
    if (!running_) return false;
    const bool pads = joycons_.load() && (joycons_.load()->state(0).connected || joycons_.load()->state(1).connected);
    ground = kHeadHeight - (pads ? controllerGround() : handDrop_ + (gorilla_ ? armDrop_.load() : 0.0f));
    std::lock_guard<std::mutex> lock(nowMutex_);
    std::memcpy(out, now_, sizeof(now_));
    return true;
}

void VrControl::posePlace(int h, const PoseMap::Blend& b, float out[3]) const {
    placeBlend(h, b, mocapGain_ * reach_, -handDrop_ - (gorilla_ ? armDrop_.load() : 0.0f), out);
    out[1] += kHeadHeight;
}

// Which way a controller points on the ground (radians, + = left), and how far that can be
// trusted: 1 near level, 0 from 60 degrees up or down, and when it's tipped past straight down.
float headingOf(const Quat& q) {
    const float fwd[3] = {0, 0, -1};
    float f[3];
    rotate(q, fwd, f);
    return std::atan2(-f[0], -f[2]);
}
float levelness(const Quat& q) {
    const float fwd[3] = {0, 0, -1}, up[3] = {0, 1, 0};
    float f[3], u[3];
    rotate(q, fwd, f);
    rotate(q, up, u);
    return u[1] > 0 ? std::clamp((std::sqrt(f[0] * f[0] + f[2] * f[2]) - 0.5f) / 0.3f, 0.0f, 1.0f) : 0.0f;
}

void VrControl::loop() {
    float yaw = 0, pitch = 0;
    float hand[2][3] = {{-0.25f, 0.75f, -0.35f}, {0.25f, 0.75f, -0.35f}};
    std::map<ULONG, Contact> lastContacts;
    double lastTime = JoyCons::nowSeconds(), lastTest = lastTime;
    const float headHeight = kHeadHeight;
    PoseMap poses;  // our copy
    bool posesOn = false;
    unsigned posesVersion = ~0u;
    PoseMap::Look poseShift[2] = {};  // you moved since setting them up: from recentring
    bool poseRecentre[2] = {false, false};
    float aimYaw = 0, aimPitch = 0;  // aim mode's turn of the right hand's laser
    bool wasAiming = false;
    ULONGLONG slamStart = 0, slamUntil = 0;
    // Webcam hands: per hand, the latest camera sample (filtered), turned into a spot
    // relative to the head. It's held briefly when the camera loses the hand.
    struct CamHand {
        ULONGLONG sampleTime = 0;  // the camera frame last used
        double at = 0, tried = 0;  // the same, precisely; and the last one looked at
        int rejected = 0;          // frames in a row that put the hand impossibly far away
        float rawU = 0, rawV = 0, rawSize = 0;  // that frame, before smoothing
        OneEuro u, v, size;
        float ref = 0;             // usual apparent size, for depth
        float local[3] = {};       // target, relative to the head (body space, before looking up)
        float prev[3] = {};        // where the hand was when it came, to glide between camera frames
        float shown[3] = {};       // where the hand is now
        float interval = 0.033f;   // time between the last two camera frames (s)
        bool glide = false;        // false right after (re)finding the hand: catch up instead
        float vel[3] = {};         // target speed (m/s), to carry a swing on through a missed frame
        float trigger = 0, grip = 0;
        bool light = false;        // following a PS4 light bar, not a seen hand
        bool posed = false;        // `blend` is set: placed by your poses
        PoseMap::Blend blend;
        OneEuro look[4];
        bool planted = false;      // Gorilla Tag without a controller: the hand is pushing
        float plantBack = 0;       // furthest back it got while pushing
    } camState[2];
    float camMiddle = 0.5f;  // where you sit in the picture (0..1), learnt slowly
    float jcYaw[2] = {0, 0};          // each Joy-Con's heading correction ("forward")
    bool jcCentered[2] = {false, false};
    uint32_t jcEpoch[2] = {0, 0}, jcAimEpoch[2] = {~0u, ~0u};
    float jcAim[2] = {0, 0};          // turning arms: which way each swing goes (+ = left)
    float jcAvgHeading[2] = {0, 0};   // each Joy-Con's heading, averaged over ~5 s (auto-centre)
    uint32_t jcLastButtons[2] = {0, 0};
    ULONGLONG gameMenuUntil = 0;   // a short press of the game's menu button (left hand)
    float stickLook[2] = {0, 0};
    bool gtPressed[2] = {false, false};  // Gorilla Tag: trigger held last loop
    bool gtWall[2] = {false, false};     // pressed while reaching up: a wall, not the ground
    float gtReachMin[2] = {9, 9};        // pressed on the ground: furthest back the hand got
    ULONGLONG gtReleased[2] = {0, 0};    // when it was last pressed or let go  // the controllers' look sticks (last loop's)
    struct Swing {                       // Joy-Cons: the hand's place, from its measured movement
        bool started = false;
        double last[3] = {};             // the controller's total movement last loop
        float move[3] = {};              // from the resting pose (body space, metres)
        float plantY = 0;                // height when the trigger was pressed
        bool wall = false;               // pressed while reaching up: a wall, not the ground
        // With the webcam on: the camera says where the hand really is, a moment late.
        bool seen = false;               // the camera's reference below is set
        float refU = 0, refV = 0, refSize = 0;  // the hand at rest, in the picture
        double usedAt = 0;               // camera frame last used
        float fix[3] = {};               // correction still to be made
        struct Past { double at = 0; float move[3] = {}; } past[96];  // where the hand was lately
        int pastNext = 0;
    } swing[2];
    TurnArm turnArm[2];
    turnArm[0].side = -0.22f, turnArm[1].side = 0.22f;
    JumpSense jumpSense;
    uint32_t buzzes[2] = {shared_->buzzes[0], shared_->buzzes[1]};  // seen so far
    bool testTouch[2] = {false, false}, touched[2] = {false, false};
    double jumpStart = -10;
    float jumpPower = 0;
    ULONGLONG homeDownAt = 0;            // right Joy-Con's Home: tap = game menu, hold = recentre
    bool homeRecentred = false;
    Quat jcLastRaw[2] = {{1, 0, 0, 0}, {1, 0, 0, 0}};
    // Windows doesn't count Joy-Cons or the webcam as using the PC, so while you play with
    // them it keeps the screen saver, screen-off and sleep away itself.
    ULONGLONG lastActivity = 0, lastKeepAwake = 0;

    const PreciseWait wait;
    while (running_) {
        wait.ms(3);
        const ULONGLONG now = GetTickCount64();
        // (GetTickCount64 only moves every 16 ms: hands stepping at that rate look choppy.)
        const double nowTime = JoyCons::nowSeconds();
        const float dt = std::clamp(float(nowTime - lastTime), 0.0005f, 0.05f);
        lastTime = nowTime;

        std::map<ULONG, Contact> contacts;
        bool keys[256];
        {
            std::lock_guard<std::mutex> lock(mutex_);
            // A finger that hasn't been reported for a while has lifted.
            for (auto it = contacts_.begin(); it != contacts_.end();)
                it = now - it->second.lastSeen > 150 ? contacts_.erase(it) : std::next(it);
            contacts = contacts_;
            std::memcpy(keys, keys_, sizeof(keys));
            if (posesVersion != posesVersion_) {
                posesVersion = posesVersion_, poses = poses_, posesOn = posesOn_;
                for (auto& s : poseShift) s = {};
            }
        }

        // Aim mode: any finger turns the right hand's laser; everything else pauses.
        const bool aiming = aiming_;
        const bool clicking = now < clickUntil_;
        if (aiming && !wasAiming) aimYaw = aimPitch = 0;
        wasAiming = aiming;
        if (aiming || clicking) {
            for (const auto& c : aiming ? contacts : std::map<ULONG, Contact>{}) {
                auto prev = lastContacts.find(c.first);
                if (prev == lastContacts.end()) continue;
                aimYaw -= (c.second.x - prev->second.x) * 2.5f * lookSpeed_;
                aimPitch -= (c.second.y - prev->second.y) * 1.6f * lookSpeed_;
            }
            aimYaw = std::clamp(aimYaw, -1.4f, 1.4f);
            aimPitch = std::clamp(aimPitch, -1.2f, 1.2f);
            lastContacts = contacts;
            contacts.clear();
            std::memset(keys, 0, sizeof(keys));
        } else {
            aimYaw = aimPitch = 0;
        }

        // Look: drag in the right third, or the arrow keys.
        const float look = lookSpeed_;
        for (const auto& c : contacts) {
            if (c.second.zone != 2) continue;
            auto prev = lastContacts.find(c.first);
            if (prev == lastContacts.end()) continue;
            yaw -= (c.second.x - prev->second.x) * 3.0f * 2.5f * look;  // the zone is a third of the pad
            pitch -= (c.second.y - prev->second.y) * 1.8f * look;
        }
        if (keys[VK_LEFT]) yaw += 2.0f * look * dt;
        if (keys[VK_RIGHT]) yaw -= 2.0f * look * dt;
        if (keys[VK_UP]) pitch += 1.5f * look * dt;
        if (keys[VK_DOWN]) pitch -= 1.5f * look * dt;
        // The controllers' right stick: turn and look up / down (squared, for fine aiming).
        yaw -= stickLook[0] * std::fabs(stickLook[0]) * 2.5f * look * dt;
        pitch += stickLook[1] * std::fabs(stickLook[1]) * 1.5f * look * dt;
        pitch = std::clamp(pitch, -1.3f, 1.3f);
        if (!aiming && !clicking) lastContacts = contacts;

        const Quat bodyYaw = yawQ(yaw);
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        auto toWorld = [&](float lx, float ly, float lz, float out[3]) {  // body space -> standing space
            out[0] = lx * cy + lz * sy;
            out[1] = ly;
            out[2] = -lx * sy + lz * cy;
        };

        // Hands: a finger in a hand's zone puts that hand on the ground under it. Looking
        // up tilts that "ground" up in front of you, so the hands land on walls to climb.
        const float reach = reach_;
        // Webcam hands: the ground, from the head. Gorilla Tag's is further down (the arm lower offset).
        const float camGround = -handDrop_ - (gorilla_ ? armDrop_.load() : 0.0f);
        bool resting[2] = {true, true};
        const float tilt = std::max(0.0f, pitch);
        const float ct = std::cos(tilt), st = std::sin(tilt);

        // Space: slam both hands down and back, which launches you toward where you look.
        if (slamRequested_.exchange(false) && now >= slamUntil) {
            slamStart = now;
            slamUntil = now + ULONGLONG(kSlamReachMs + kSlamPushMs);
        }
        const bool slamming = now < slamUntil;
        if (slamming) {
            // Launch direction: where you look, always with some lift.
            const float cp = std::cos(pitch), sp = std::sin(pitch);
            float dir[3] = {-sy * cp, sp + 0.6f, -cy * cp};
            const float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            for (float& v : dir) v /= len;
            const float t = float(now - slamStart);
            for (int h = 0; h < 2; ++h) {
                float start[3];
                toWorld(h == 0 ? -0.22f : 0.22f, 0, -0.15f, start);
                start[1] = headHeight - 0.35f;
                for (int i = 0; i < 3; ++i) start[i] += dir[i] * 0.25f;
                float target[3];
                if (t < kSlamReachMs) {
                    for (int i = 0; i < 3; ++i) target[i] = start[i];
                    const float k = std::min(1.0f, 40.0f * dt);
                    for (int i = 0; i < 3; ++i) hand[h][i] += (target[i] - hand[h][i]) * k;
                } else {
                    // The push: straight through the ground at a fixed, fast speed.
                    const float f = std::min(1.0f, (t - kSlamReachMs) / kSlamPushMs);
                    for (int i = 0; i < 3; ++i) hand[h][i] = start[i] - dir[i] * kSlamLength * reach * f;
                }
                resting[h] = false;
            }
        }

        // Webcam hands. Each new camera sample is filtered (less shake, little lag on fast
        // moves) and turned into a target; between samples, and for a moment after the
        // camera loses a hand, the hand keeps heading to the last target.
        bool camHand[2] = {false, false};
        if (Mocap* m = mocap_; m && m->running()) {
            Mocap::Hand cam[2];
            m->hands(cam);
            Mocap::Light lt[2];
            m->lights(lt);
            const float aspect = m->aspect();
            for (int h = 0; h < 2; ++h) {
                CamHand& c = camState[h];
                // A PS4 controller's light bar, when the camera sees it, places that hand
                // (hands holding controllers are hard to see); else the seen hand.
                const bool useLight = lt[h].seen;
                const ULONGLONG t = useLight ? lt[h].time : cam[h].time;
                const double at = useLight ? lt[h].at : cam[h].at;
                bool isNew = (useLight || cam[h].seen) && at != c.tried;
                if (isNew) {
                    c.tried = at;
                    float u = 0, v = 0;
                    if (useLight) u = lt[h].u, v = lt[h].v;
                    else for (int k : {0, 5, 9, 13, 17}) u += cam[h].pts[k][0] / 5, v += cam[h].pts[k][1] / 5;
                    // A spot no arm could reach since the last frame is a wrong guess (a face,
                    // the other hand): ignore it, unless it keeps saying so.
                    const float since = float(at - c.at);
                    const float jump = std::hypot((u - c.rawU) * aspect, v - c.rawV);
                    if (c.sampleTime && since < 0.3f && useLight == c.light && jump > 0.08f + 6.0f * since && ++c.rejected < 4) isNew = false;
                    else c.rejected = 0, c.rawU = u, c.rawV = v;
                }
                if (isNew) {
                    const bool fresh = !c.sampleTime || at > c.at + 0.3 || useLight != c.light;  // (re)found
                    if (useLight != c.light) c.ref = 0;  // a light's size isn't a palm's
                    c.light = useLight;
                    const float sdt = fresh ? 0.033f : std::clamp(float(at - c.at), 0.01f, 0.2f);
                    // Frames don't arrive evenly: glide over the usual time between them.
                    c.interval = fresh ? sdt : c.interval + (std::min(sdt, 0.1f) - c.interval) * 0.2f;
                    const float before[3] = {c.local[0], c.local[1], c.local[2]};
                    std::memcpy(c.prev, c.shown, sizeof(c.prev));  // glide on from where the hand is now
                    c.glide = !fresh;
                    c.sampleTime = t;
                    c.at = at;
                    float u = 0, v = 0, palm = 1;
                    if (useLight) {
                        u = lt[h].u, v = lt[h].v, palm = std::max(1e-3f, lt[h].size);
                        c.trigger = c.grip = 0;  // the controller's buttons do that
                    } else {
                    const auto& pts = cam[h].pts;
                    auto dist = [&](int a, int b) {  // in units of the picture's height
                        const float dx = (pts[a][0] - pts[b][0]) * aspect, dy = pts[a][1] - pts[b][1],
                                    dz = (pts[a][2] - pts[b][2]) * aspect;
                        return std::sqrt(dx * dx + dy * dy + dz * dz);
                    };
                    // Gestures. A straight finger's tip is about 2 palm-lengths from the
                    // wrist, a curled one under 1.
                    palm = std::max(1e-3f, dist(0, 9));
                    auto curl = [&](int tip) { return std::clamp((1.75f - dist(tip, 0) / palm) / 0.8f, 0.0f, 1.0f); };
                    const float pinch = std::clamp((0.45f - dist(4, 8) / palm) / 0.25f, 0.0f, 1.0f);
                    c.trigger = std::max(curl(8), pinch);
                    c.grip = (curl(12) + curl(16) + curl(20)) / 3.0f;

                    // Position: the middle of the palm in the picture, and its size.
                    const int palmPts[5] = {0, 5, 9, 13, 17};
                    for (int k : palmPts) u += pts[k][0] / 5, v += pts[k][1] / 5;
                    }
                    c.rawSize = palm;
                    if (fresh) c.u.reset(), c.v.reset(), c.size.reset();
                    // Still hands: strong smoothing. Fast hands: almost none (beta).
                    u = c.u.filter(u, sdt, 0.8f, 6.0f);
                    v = c.v.filter(v, sdt, 0.8f, 6.0f);
                    const float size = std::max(1e-3f, c.size.filter(palm, sdt, 0.3f, 0.3f));
                    if (c.ref <= 0) c.ref = size;
                    c.ref += (size - c.ref) * std::min(1.0f, sdt / 20.0f);  // adapts over ~20 s

                    // The picture is a wall in front of you. Its lower part is the ground:
                    // a hand that goes below the ground line stays on the ground and slides
                    // back instead, so pulling your hands down the picture walks you
                    // forward (Gorilla Tag-style), and hands never dig deep into the ground.
                    const float g = mocapGain_ * reach;
                    constexpr float kGroundLine = 0.6f;  // 60% down the picture
                    constexpr float kSpan = 1.2f;        // metres from the top of the picture to the bottom
                    const float ground = camGround;
                    float gy = ground + (kGroundLine - v) * kSpan * g;
                    const float forward = std::clamp(0.3f * (1.0f - c.ref / size), -0.2f, 0.3f);  // toward the camera
                    float gz = -(0.4f + forward * g);
                    if (gy < ground) {
                        gz += ground - gy;
                        gy = ground - 0.04f;
                    }
                    // The camera faces you, so your right hand is on the left of its picture.
                    c.local[0] = (camMiddle - u) * aspect * 0.8f * g;
                    c.local[1] = gy;
                    c.local[2] = gz;
                    c.posed = posesOn && !useLight && poses.has(h, PoseMap::Rest);
                    if (c.posed) {
                        PoseMap::Look seen = PoseMap::measure(cam[h].pts, aspect);
                        if (poseRecentre[h]) {  // "I'm in my resting pose now"
                            for (int i = 0; i < 3; ++i) poseShift[h][i] = seen[i] - poses.look(h, PoseMap::Rest)[i];
                            poseRecentre[h] = false;
                        }
                        for (int i = 0; i < 4; ++i) {
                            if (fresh) c.look[i].reset();
                            seen[i] = c.look[i].filter(seen[i] - poseShift[h][i], sdt, i < 2 ? 1.5f : 0.8f, i < 2 ? 10.0f : 6.0f);
                        }
                        c.blend = poses.blend(h, seen);
                        placeBlend(h, c.blend, g, ground, c.local);
                    }
                    for (int i = 0; i < 3; ++i) c.vel[i] = c.glide ? (c.local[i] - before[i]) / sdt : 0.0f;
                    if (fresh) std::memcpy(c.shown, c.local, sizeof(c.shown));
                }
                // A lost light bar gives the hand back to the controller's own arm quickly.
                camHand[h] = c.sampleTime && now < c.sampleTime + (c.light ? 250 : 1500) && !(h == 1 && (aiming || clicking));
            }
            if (camHand[0] && camHand[1])  // you may not sit in the middle of the picture
                camMiddle += ((camState[0].rawU + camState[1].rawU) / 2 - camMiddle) * dt / 8.0f;
        } else {
            camState[0].sampleTime = camState[1].sampleTime = 0;
        }
        float mocapTrigger[2] = {0, 0}, mocapGrip[2] = {0, 0};
        for (int h = 0; h < 2; ++h)
            if (camHand[h]) mocapTrigger[h] = camState[h].trigger, mocapGrip[h] = camState[h].grip;

        // Joy-Cons.
        JoyCons::State jc[2];
        bool jcHand[2] = {false, false};    // connected: buttons and sticks
        bool jcMotion[2] = {false, false};  // its motion moves the hand too
        Quat jcRot[2] = {{1, 0, 0, 0}, {1, 0, 0, 0}};
        const bool recenterAll = recenterRequested_.exchange(false);
        if (recenterAll) poseRecentre[0] = poseRecentre[1] = true;
        stickLook[0] = stickLook[1] = 0;
        if (JoyCons* j = joycons_; j && j->running()) {
            for (int h = 0; h < 2; ++h) {
                jc[h] = j->state(h);
                jcHand[h] = jc[h].connected && jc[h].time + 300 > now;
                if (jcHand[h])
                    for (int k = 0; k < 2; ++k) stickLook[k] = std::clamp(stickLook[k] + jc[h].look[k], -1.0f, 1.0f);
                if (!jcHand[h]) {
                    jcCentered[h] = false;
                    swing[h].started = false;
                    continue;
                }
                const uint32_t down = jc[h].buttons & ~jcLastButtons[h];
                // PS4 Options, on either controller: the game's menu (the left menu button,
                // what Tab presses; the right one is SteamVR's own button).
                if (jc[h].ps4 && (down & (JoyCons::kMinus | JoyCons::kPlus))) gameMenuUntil = now + 120;
                jcLastButtons[h] = jc[h].buttons;
                jcMotion[h] = true;
                const Quat raw = {jc[h].rot[0], jc[h].rot[1], jc[h].rot[2], jc[h].rot[3]};
                // Recentre: Capture (left Joy-Con), holding Home (right Joy-Con), the PS4's
                // touchpad click / PS button, the launcher's button, or connecting.
                bool pressed = false;
                if (h == 0 || jc[h].ps4) {
                    pressed = down & (h == 0 ? JoyCons::kCapture : JoyCons::kHome);
                } else {
                    // Right Joy-Con Home: a tap opens the game's menu (like Tab).
                    const bool homeHeld = jc[h].buttons & JoyCons::kHome;
                    if (down & JoyCons::kHome) homeDownAt = now, homeRecentred = false;
                    if (homeHeld && !homeRecentred && now - homeDownAt >= 800) pressed = homeRecentred = true;
                    if (homeDownAt && !homeHeld) {
                        if (!homeRecentred) gameMenuUntil = now + 120;
                        homeDownAt = 0;
                    }
                }
                // Circle / Square, or the Joy-Con side-rail buttons, nudge the laser angle.
                if (down & (h == 0 ? JoyCons::kLSR : JoyCons::kRSR)) setJoyAim(joyAim_ + 5);
                if (down & (h == 0 ? JoyCons::kLSL : JoyCons::kRSL)) setJoyAim(joyAim_ - 5);
                // Arms lower / higher, 5 cm a press: PS4 D-pad down / up, left Joy-Con down / right.
                if (down & (JoyCons::kArmDown | (h == 0 ? JoyCons::kDown : 0))) setArmDrop(armDrop_ + 0.05f);
                if (down & (JoyCons::kArmUp | (h == 0 ? JoyCons::kRight : 0))) setArmDrop(armDrop_ - 0.05f);
                if (jc[h].epoch != jcEpoch[h]) jcCentered[h] = false, jcEpoch[h] = jc[h].epoch;
                if (pressed) {
                    // Both hands, whichever was pressed: centring only one left the other
                    // pointing where it happened to face when it connected.
                    poseRecentre[h] = true;
                    recenterRequested_ = true;
                }
                if (!jcCentered[h] || pressed || recenterAll) {
                    const float fwd[3] = {0, 0, -1};
                    float f[3];
                    rotate(raw, fwd, f);
                    jcYaw[h] = -std::atan2(-f[0], -f[2]);  // turn its heading to straight ahead
                    jcCentered[h] = true;
                    jcAvgHeading[h] = 0;
                    swing[h] = Swing{};
                }
                {
                    // Auto-centre. Nothing can check the heading (no compass), so it
                    // always creeps a little. In play your hands point forward on average,
                    // so: average the heading over the last ~5 s, and ease that average
                    // (not where you point right now) back to straight ahead, 1/6 of it a
                    // second, capped at 3 degrees a second. Reaching sideways barely moves it; creep is removed.
                    // Only near level: tipped past straight down, "forward" points behind you,
                    // and counting that turned the hand a little more with every swing.
                    const Quat turned = mul(yawQ(jcYaw[h]), raw);
                    if (const float w = levelness(turned); w > 0)
                        jcAvgHeading[h] += (headingOf(turned) - jcAvgHeading[h]) * w * dt / 5.0f;
                    const float cap = 3.0f * 3.14159265f / 180.0f * dt;
                    const float c = std::clamp(jcAvgHeading[h] * dt / 6.0f, -cap, cap);
                    jcYaw[h] -= c;
                    jcAvgHeading[h] -= c;
                }
                if (!std::isfinite(jcYaw[h])) jcYaw[h] = 0;
                const Quat rel = mul(yawQ(jcYaw[h]), raw);
                jcRot[h] = mul(bodyYaw, rel);
                // Playing? A button, the stick, or a turn of more than about 2 degrees.
                const float dot = std::fabs(raw.w * jcLastRaw[h].w + raw.x * jcLastRaw[h].x +
                                            raw.y * jcLastRaw[h].y + raw.z * jcLastRaw[h].z);
                if (dot < 0.99985f || jc[h].buttons || jc[h].stick[0] || jc[h].stick[1] || jc[h].look[0] || jc[h].look[1]) {
                    lastActivity = now;
                    jcLastRaw[h] = raw;
                }
            }
        }
        if (camHand[0] || camHand[1]) lastActivity = now;
        if (lastActivity && now - lastActivity < 120000 && now - lastKeepAwake > 20000) {
            lastKeepAwake = now;
            SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);  // screen-off and sleep
            LASTINPUTINFO li{sizeof(li)};
            if (GetLastInputInfo(&li) && GetTickCount() - li.dwTime > 20000) {
                // The screen saver only watches input: nudge the mouse by nothing.
                INPUT in{};
                in.type = INPUT_MOUSE;
                in.mi.dwFlags = MOUSEEVENTF_MOVE;
                SendInput(1, &in, sizeof(in));
            }
        }

        // Jump: both hands slam down together.
        if (jcMotion[0] && jcMotion[1] && turnArms_ && gorilla_ && layers_.load().jump) {
            float down[2] = {-jc[0].vel[1], -jc[1].vel[1]};
            if (sitting_) for (int h = 0; h < 2; ++h) down[h] = JumpSense::flickSpeed(turnArm[h].tipRate);
            const bool held = (jc[0].buttons & JoyCons::kZL) && (jc[1].buttons & JoyCons::kZR);
            if (const float power = jumpSense.update(down, held, nowTime, realArms_ && !sitting_ ? 2.0f : 1.5f); power > 0) jumpStart = nowTime, jumpPower = power;
        }
        const double jumpTime = nowTime - jumpStart;
        const bool jumping = jumpTime < kJumpSet + kJumpPush;
        if (jumping) {
            const float ground = headHeight - controllerGround() - 0.015f;
            const float depth = kJumpLeast + (kJumpMost - kJumpLeast) * jumpPower;
            const float f = std::clamp(float((jumpTime - kJumpSet) / kJumpPush), 0.0f, 1.0f);
            for (int h = 0; h < 2; ++h) {
                float target[3];
                toWorld(h == 0 ? -0.24f : 0.24f, 0, -0.10f + 0.35f * depth * f, target);  // a little forward too
                target[1] = ground - depth * f;
                const float k = f > 0 ? 1.0f : 1 - std::exp(-70.0f * dt);
                for (int i = 0; i < 3; ++i) hand[h][i] += (target[i] - hand[h][i]) * k;
                resting[h] = false;
            }
        }

        for (int h = 0; h < 2 && !slamming && !jumping; ++h) {
            if (jcMotion[h] && turnArms_) {
                const Quat local = mul(Quat{bodyYaw.w, -bodyYaw.x, -bodyYaw.y, -bodyYaw.z}, jcRot[h]);
                const float fwd[3] = {0, 0, -1};
                float d[3], v[3];
                rotate(local, fwd, d);
                rotate(yawQ(jcYaw[h]), jc[h].vel, v);
                TurnArm::Input in;
                // Which way it points, read near level and kept while it's tipped: a swing stays
                // in its direction, and rolling the wrist on the way down doesn't throw it sideways.
                if (jcAimEpoch[h] != jcEpoch[h] || recenterAll) jcAim[h] = 0, jcAimEpoch[h] = jcEpoch[h];
                const float towards = std::remainder(headingOf(local) - jcAim[h], 2 * kPi);
                jcAim[h] = std::remainder(jcAim[h] + towards * levelness(local) * (1 - std::exp(-dt / 0.025f)), 2 * kPi);
                in.heading = std::clamp(-jcAim[h], -1.2f, 1.2f);  // + = right
                in.tip = std::atan2(-d[1], d[0] * std::sin(in.heading) - d[2] * std::cos(in.heading));
                in.thrust = v[0] * d[0] + v[1] * d[1] + v[2] * d[2];
                in.gorilla = gorilla_;
                in.pressing = in.gorilla && (jc[h].buttons & (h == 0 ? JoyCons::kZL : JoyCons::kZR));
                in.ground = headHeight - controllerGround();
                if ((in.real = realArms_)) {
                    const RealGain g = realGain(turnGain_, sitting_);
                    const float turn[4] = {local.w, local.x, local.y, local.z}, up[3] = {0, 1, 0};
                    float big[4], f[3], u[3];
                    biggerTurn(turn, g.turn, big);
                    const Quat q = {big[0], big[1], big[2], big[3]};
                    rotate(q, fwd, f);
                    rotate(q, up, u);
                    realArm(h, f, u, in.place);
                    in.push = g.push;
                }
                in.shoulder = headHeight - 0.28f;
                in.reach = reach;
                in.gain = turnGain_;
                in.on = layers_;
                in.sitting = sitting_;
                // Has the hand just touched something? The game buzzes the controller then.
                if (const uint32_t n = shared_->buzzes[h]; n != buzzes[h]) buzzes[h] = n, touched[h] = true;
                in.touched = std::exchange(touched[h], false);
                in.otherHolds = jcMotion[1 - h] && turnArm[1 - h].grips();
                TurnArm& a = turnArm[h];
                a.update(h, in, dt);
                armAngle_[h] = a.angle * 180.0f / kPi;
                armHeading_[h] = in.heading * 180.0f / kPi;
                if (jcMotion[1 - h])  // the arms never cross, wherever they point
                    a.side = h == 0 ? std::min(a.side, turnArm[1].side - 0.12f) : std::max(a.side, turnArm[0].side + 0.12f);
                float target[3];
                toWorld(a.side, 0, -a.ahead, target);
                target[1] = a.y;
                const float k = 1 - std::exp(-60.0f * dt);
                for (int i = 0; i < 3; ++i) hand[h][i] += (target[i] - hand[h][i]) * k;
                resting[h] = false;
                continue;
            }
            if (jcMotion[h] && !jc[h].ps4) {
                // Joy-Cons: the hand rests at your side, elbow bent, and moves as far as the
                // Joy-Con's own sensors say your hand moved (swing.h). Turning the Joy-Con
                // only turns the hand. When you stop, the hand eases back to rest.
                Swing& w = swing[h];
                const bool gorilla = gorilla_;
                const bool pressing = jc[h].buttons & (h == 0 ? JoyCons::kZL : JoyCons::kZR);
                const bool planted = gorilla && pressing;
                const float scale = reach * mocapGain_ * (gorilla ? 1.15f : 1.0f);

                // Movement since the last loop, carried on at the last speed between reports.
                const float age = std::clamp(float(nowTime - jc[h].sampleTime), 0.0f, 0.03f);
                float step[3], speed = 0, length = 0;
                for (int i = 0; i < 3; ++i) {
                    const double at = jc[h].travel[i] + double(jc[h].vel[i]) * age;
                    step[i] = w.started ? float(at - w.last[i]) : 0.0f;
                    w.last[i] = at;
                    speed += jc[h].vel[i] * jc[h].vel[i];
                    length += step[i] * step[i];
                }
                w.started = true;
                speed = std::sqrt(speed);
                if (length > 0.25f) step[0] = step[1] = step[2] = 0;  // the sensor restarted
                float body[3];
                rotate(yawQ(jcYaw[h]), step, body);

                const float shoulderY = headHeight - 0.3f - armDrop_;
                const float ground = headHeight - handDrop_ - armDrop_;
                const float hover = ground + (gorilla ? 0.07f : -0.02f);
                const float restY = std::max(shoulderY - 0.42f * scale, hover);
                if (planted && !gtPressed[h]) {
                    w.wall = w.move[1] > 0.2f * scale;
                    w.plantY = w.move[1];
                }
                const bool onGround = planted && !w.wall;
                for (int i = 0; i < 3; ++i) {
                    float m = body[i] * kSwingGain * scale;
                    if (onGround && i == 2) m = std::max(m, 0.0f);  // never slides forward: that throws you back
                    w.move[i] += m;
                }

                // The webcam pulls the hand to where it really is. Its picture is a moment
                // old, so it's compared with where the hand was then.
                const CamHand& cam = camState[h];
                const bool camSees = camHand[h] && nowTime - cam.at < 0.35;
                if (camSees && cam.at != w.usedAt) {
                    const float since = std::clamp(float(cam.at - w.usedAt), 0.0f, 0.1f);
                    w.usedAt = cam.at;
                    const Mocap* m = mocap_;
                    const float aspect = m ? m->aspect() : 4.0f / 3.0f;
                    const Swing::Past* then = nullptr;
                    for (const auto& p : w.past)
                        if (p.at > 0 && (!then || std::fabs(p.at - (cam.at - kCameraDelay)) < std::fabs(then->at - (cam.at - kCameraDelay))))
                            then = &p;
                    if (cam.posed && then) {  // your poses say where it is
                        float place[3], rest[3];
                        placeBlend(h, cam.blend, scale, 0, place);
                        placeBlend(h, {}, scale, 0, rest);
                        for (int i = 0; i < 3; ++i) w.fix[i] = place[i] - rest[i] - then->move[i];
                        w.seen = false;
                    } else if (!w.seen && then) {  // where it is now counts as where the hand is now
                        w.seen = true;
                        w.refU = cam.rawU, w.refV = cam.rawV, w.refSize = cam.rawSize;
                    } else if (w.seen && then) {
                        // Real sizes, from the palm: about 9.5 cm from wrist to middle knuckle.
                        // A hand further away looks nearer the middle: undo that as well.
                        const float gain = kSwingGain * scale;
                        const float refZ = std::clamp(kLens * kPalm / w.refSize, 0.3f, 2.5f);
                        const float z = std::clamp(refZ + then->move[2] / gain, 0.5f * refZ, 2.0f * refZ);
                        auto across = [&](float p, float middle, float depth) { return (middle - p) * depth / kLens; };
                        const float at[3] = {
                            (across(cam.rawU, camMiddle, z) - across(w.refU, camMiddle, refZ)) * aspect * gain,
                            (across(cam.rawV, 0.5f, z) - across(w.refV, 0.5f, refZ)) * gain,
                            std::clamp(kLens * kPalm / cam.rawSize - refZ, -0.5f, 0.5f) * gain};
                        for (int i = 0; i < 3; ++i) w.fix[i] = at[i] - then->move[i];
                        // Your resting place drifts as you shift about: follow it slowly.
                        const float follow = since / 20.0f;
                        w.refU += (cam.rawU - w.refU) * follow;
                        w.refV += (cam.rawV - w.refV) * follow;
                        w.refSize += (cam.rawSize - w.refSize) * follow;
                    }
                }
                if (!camSees) w.fix[0] = w.fix[1] = w.fix[2] = 0;
                for (int i = 0; i < 3; ++i) {
                    // Depth, from the hand's size, is the camera's weak side: trust it less.
                    float m = w.fix[i] * (1 - std::exp(-dt / (i == 2 ? kFixDepthTime : kFixTime)));
                    w.fix[i] -= m;
                    if (onGround) m = i == 2 ? std::max(m, 0.0f) : 0.0f;
                    w.move[i] += m;
                    for (auto& p : w.past) p.move[i] += m;
                }

                if (!planted && !camSees) {  // back to rest: slowly during a swing, sooner once it's over
                    const float home = std::exp(-dt / (speed > 0.3f ? 2.5f : 0.7f));
                    for (float& m : w.move) m *= home;
                }
                const float reached = std::hypot(w.move[0], w.move[1], w.move[2]), armLength = 0.75f * scale;
                if (reached > armLength)
                    for (float& m : w.move) m *= armLength / reached;
                w.past[w.pastNext].at = nowTime;
                std::memcpy(w.past[w.pastNext].move, w.move, sizeof(w.move));
                w.pastNext = (w.pastNext + 1) % 96;

                float y = std::max(restY + w.move[1], hover);
                float forward = 0.10f - w.move[2];
                if (planted && w.wall) {
                    forward += 0.12f;  // into the wall in front
                    y = restY + w.move[1];
                } else if (planted) {
                    // On the ground. Pushing down pushes you up; lifting well clear lets go.
                    const float rise = w.move[1] - w.plantY;
                    y = ground - 0.015f + (rise < 0 ? std::max(rise * 0.5f, -0.3f) : std::max(rise - 0.12f, 0.0f));
                }
                float target[3];
                const float side = (h == 0 ? -0.22f : 0.22f) * scale + w.move[0];
                toWorld(h == 0 ? std::min(side, -0.05f) : std::max(side, 0.05f), 0, -forward, target);
                target[1] = y;
                if (gtPressed[h] != pressing) gtReleased[h] = now;
                gtPressed[h] = pressing;
                // Quickly onto the ground, or the start of the push is lost in the air. It goes
                // only 1.5 cm deep, so this doesn't throw you up. Off it at once too.
                const bool easing = gorilla && now - gtReleased[h] < 250;
                const float k = 1 - std::exp(-60.0f * dt);
                const float ky = 1 - std::exp(-(easing ? 45.0f : 60.0f) * dt);
                for (int i = 0; i < 3; ++i) hand[h][i] += (target[i] - hand[h][i]) * (i == 1 ? ky : k);
                resting[h] = false;
                continue;
            }
            if (jcMotion[h] && !camHand[h]) {
                // The arm, like Gorilla Tag's own (GorillaLocomotion): a hand touching
                // something moves you by exactly as much as it moves, the other way.
                // Controller centred: elbows bent, hands at your sides. Tip it forward /
                // down: the hand reaches out in front, down to the ground. Tip it up: the
                // hand reaches forward and up. Turn it: the arm swings left / right.
                // Trigger held: the hand goes onto the ground (or onto a wall in front, if
                // you were reaching up) and tipping the controller back drags it back,
                // walking you forward. It never slides forward while down (that is what
                // throws you backward), and it lifts clear before it swings forward again.
                const Quat local = mul(Quat{bodyYaw.w, -bodyYaw.x, -bodyYaw.y, -bodyYaw.z}, jcRot[h]);
                const float fwd[3] = {0, 0, -1}, rgt[3] = {1, 0, 0};
                float dir[3], rv[3];
                rotate(local, fwd, dir);
                rotate(local, rgt, rv);
                const float tip = -std::asin(std::clamp(dir[1], -1.0f, 1.0f));  // + = nose down
                // Heading from the controller's right side: still clear pointing straight down.
                const float heading = std::clamp(std::atan2(rv[2], rv[0]), -1.2f, 1.2f);  // + = right
                const bool gorilla = gorilla_;
                const float drop = armDrop_;  // the arm lower offset
                const float scale = reach * mocapGain_ * (gorilla ? 1.15f : 1.0f);
                const float shoulderY = headHeight - 0.3f - drop;
                const float ground = headHeight - handDrop_ - drop;
                const float hover = ground + (gorilla ? 0.10f : -0.02f);
                const float restY = std::max(shoulderY - 0.42f * scale, hover);
                const float R = 0.6f * scale;
                const bool pressing = jc[h].buttons & (h == 0 ? JoyCons::kZL : JoyCons::kZR);
                if (pressing && !gtPressed[h]) gtWall[h] = tip < -0.17f, gtReachMin[h] = 9;
                const float sTip = std::sin(std::clamp(1.4f * std::fabs(tip), 0.0f, 1.5708f));
                float d = 0.10f + R * sTip;                                       // forward
                float y = tip >= 0 ? restY + (hover - restY) * sTip                // down to the ground
                                   : restY + (shoulderY + 0.35f * scale - restY) * sTip;  // up
                if (gorilla && pressing) {
                    if (gtWall[h]) {
                        d += 0.12f;  // into the wall in front
                    } else {
                        // On the ground; tipping back past centre carries the hand behind you.
                        d = 0.10f + R * std::sin(std::clamp(1.4f * tip, -0.6f, 1.5708f));
                        d = gtReachMin[h] = std::min(gtReachMin[h], d);  // never slides forward
                        y = ground - 0.015f;
                    }
                }
                const float side = (h == 0 ? -0.22f : 0.22f) * scale;
                float target[3];
                toWorld(side + d * std::sin(heading), 0, -d * std::cos(heading), target);
                target[1] = y;
                if (gtPressed[h] != pressing) gtReleased[h] = now;  // (press or let go)
                gtPressed[h] = pressing;
                const float k = std::min(1.0f, 80.0f * dt);
                // Gorilla Tag, just after pressing or letting go: ease onto the ground (a
                // hand slammed down launches you up); on letting go, lift first and only
                // then swing forward (a hand dragged forward on the ground throws you back).
                const float since = float(now - gtReleased[h]);
                const bool easing = gorilla && since < 350;
                const float ky = easing ? std::min(1.0f, (pressing ? 14.0f : 30.0f) * dt) : k;
                const float kf = easing && !pressing ? (since < 120 ? 0.0f : std::min(1.0f, 10.0f * dt)) : k;
                for (int i = 0; i < 3; ++i) hand[h][i] += (target[i] - hand[h][i]) * (i == 1 ? ky : kf);
                resting[h] = false;
                continue;
            }
            if (camHand[h]) {
                // Glide from the previous camera frame's spot to the latest one over the
                // time between frames: smooth, steady hand speed (the game turns hand speed
                // into launches) for about one camera frame of delay.
                CamHand& c = camState[h];
                const float age = float(nowTime - c.at);
                const float f = std::clamp(age / c.interval, 0.0f, 1.0f);
                float l[3];
                for (int i = 0; i < 3; ++i) l[i] = c.glide ? c.prev[i] + (c.local[i] - c.prev[i]) * f : c.local[i];
                // A late or missing frame (fast hands blur and get lost): let the swing
                // coast on, slowing to a stop within 0.08 s and 15 cm, on top of the ground.
                const float late = age - c.interval;
                if (c.glide && late > 0) {
                    const float e = std::min(late, 0.08f);
                    const float speed = std::sqrt(c.vel[0] * c.vel[0] + c.vel[1] * c.vel[1] + c.vel[2] * c.vel[2]);
                    float coast = e * (1.0f - e / 0.16f);  // decelerating
                    if (speed * coast > 0.15f) coast = 0.15f / speed;
                    for (int i = 0; i < 3; ++i) l[i] += c.vel[i] * coast;
                    const float floor = camGround - (c.posed ? 0.10f : 0.04f);
                    if (l[1] < floor) l[2] += floor - l[1], l[1] = floor;
                }
                std::memcpy(c.shown, l, sizeof(l));
                l[0] = h == 0 ? std::min(l[0], -0.05f) : std::max(l[0], 0.05f);  // arms never cross
                if (gorilla_ && !jcHand[h]) {
                    // Gorilla Tag, no trigger to hold: a hand at the ground grabs it only while
                    // it pulls back or pushes down. Swinging forward it stays just above, or it
                    // would drag you backward.
                    const float ground = camGround;
                    if (l[1] > ground + 0.02f) {
                        c.planted = false;
                    } else if (!c.planted) {
                        if (c.vel[2] > 0.2f || c.vel[1] < -0.8f) c.planted = true, c.plantBack = l[2];
                    } else {
                        c.plantBack = std::max(c.plantBack, l[2]);
                        if (l[2] < c.plantBack - 0.03f) c.planted = false;
                        else l[2] = c.plantBack;  // never slides forward
                    }
                    // Pushing down lifts you, but only by half: a slam would throw you straight up.
                    const float touch = ground - 0.015f;
                    l[1] = c.planted ? touch + 0.5f * std::min(l[1] - touch, 0.0f) : std::max(l[1], ground + 0.07f);
                }
                // Looking up tilts it too, so hands land on walls in front of you.
                float local[3] = {l[0], headHeight + l[1] * ct - l[2] * st, l[1] * st + l[2] * ct};
                float target[3];
                toWorld(local[0], local[1], local[2], target);
                target[1] = local[1];
                if (jcHand[h] && gorilla_) {
                    // Controller + camera, Gorilla Tag: the camera places the hand, the
                    // controller turns it. Without the trigger the hand stays just above the
                    // ground, so only a held trigger grabs and pushes.
                    const bool pressing = jc[h].buttons & (h == 0 ? JoyCons::kZL : JoyCons::kZR);
                    const float ground = headHeight + camGround;
                    if (!pressing) target[1] = std::max(target[1], ground + 0.08f);
                }
                // Right after the hand is (re)found it catches up quickly instead of jumping.
                const float k = std::min(1.0f, (c.glide ? 35.0f : 20.0f) * dt);
                for (int i = 0; i < 3; ++i) hand[h][i] += (target[i] - hand[h][i]) * k;
                resting[h] = false;
                continue;
            }
            const Contact* finger = nullptr;
            for (const auto& c : contacts)
                if (c.second.zone == h) finger = &c.second;
            float local[3];
            float speed;
            if (finger) {
                const float zoneX = finger->x * 3.0f - float(h);  // 0..1 across this hand's zone
                const float gx = (h == 0 ? -0.3f : 0.3f) + (zoneX - 0.5f) * 0.7f;
                const float gz = (-0.75f + finger->y * 1.4f) * reach;  // top of the pad = forward
                const float gy = -handDrop_;                            // below the head
                // Tilt the ground plane up around the head when looking up.
                local[0] = gx;
                local[1] = headHeight + gy * ct - gz * st;
                local[2] = gy * st + gz * ct;
                speed = 60.0f;
            } else {
                // Resting: in front of the chest, pointing where you look (to aim lasers).
                local[0] = h == 0 ? -0.18f : 0.18f;
                local[1] = headHeight - 0.3f;
                local[2] = -0.3f * reach;
                speed = 12.0f;
            }
            resting[h] = !finger;
            float target[3];
            toWorld(local[0], local[1], local[2], target);
            target[1] = local[1];
            // The hand follows your finger closely: fast swipes make fast hands, and the
            // game turns hand speed into launch speed. Down, it moves at a steady speed so
            // touching down doesn't throw you up.
            const float k = std::min(1.0f, speed * dt);
            hand[h][0] += (target[0] - hand[h][0]) * k;
            hand[h][2] += (target[2] - hand[h][2]) * k;
            const float dy = target[1] - hand[h][1];
            if (dy < 0 && !finger) hand[h][1] += dy * k;
            else if (dy < 0) hand[h][1] += std::max(dy * k, -kHandDownSpeed * dt);
            else hand[h][1] += dy * std::min(1.0f, (finger ? speed : 15.0f) * dt);
        }

        vrlink::State s = {};
        s.magic = vrlink::kMagic;
        s.version = vrlink::kVersion;
        s.active = 1;
        const float head[3] = {0, headHeight, 0};
        setPose(s.head, head, mul(bodyYaw, pitchQ(pitch)));
        // A hand on the ground faces down and forward. A resting hand points at a spot
        // 3 m ahead along your gaze, so both lasers meet in the middle of the view.
        const Quat groundRot = mul(bodyYaw, pitchQ(-0.6f));
        {
            std::lock_guard<std::mutex> lock(nowMutex_);
            std::memcpy(now_, hand, sizeof(now_));
            if (testing_ && nowTime - lastTest >= 1 / 90.0) {
                const bool pads = jcHand[0] || jcHand[1];
                test_.step(hand, headHeight - (pads ? controllerGround() : handDrop_ + (gorilla_ ? armDrop_.load() : 0.0f)),
                           std::min(float(nowTime - lastTest), 0.03f));
                lastTest = nowTime;
                for (int h = 0; h < 2; ++h) {
                    if (test_.touch[h] && !testTouch[h]) touched[h] = true;
                    testTouch[h] = test_.touch[h];
                }
            }
        }
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        const float gaze[3] = {-sy * cp * 3.0f, headHeight + sp * 3.0f, -cy * cp * 3.0f};
        for (int h = 0; h < 2; ++h) {
            Quat rot = groundRot;
            if (jcMotion[h] && !slamming) {
                rot = mul(jcRot[h], pitchQ(joyAim_ * 3.14159265f / 180.0f));
            } else if (camHand[h] && !slamming) {
                // Point from your eyes through your hand, so pointing aims the laser.
                const float d[3] = {hand[h][0], hand[h][1] - headHeight, hand[h][2]};
                const float flat = std::sqrt(d[0] * d[0] + d[2] * d[2]);
                rot = mul(yawQ(std::atan2(-d[0], -d[2])), pitchQ(std::atan2(d[1], flat) + aimTilt_));
            } else if (resting[h]) {
                const float d[3] = {gaze[0] - hand[h][0], gaze[1] - hand[h][1], gaze[2] - hand[h][2]};
                const float flat = std::sqrt(d[0] * d[0] + d[2] * d[2]);
                float yawA = std::atan2(-d[0], -d[2]);
                float pitchA = std::atan2(d[1], flat) + aimTilt_;
                if (h == 1) {  // aim mode turns the right hand's laser
                    yawA += aimYaw;
                    pitchA += aimPitch;
                }
                rot = mul(yawQ(yawA), pitchQ(pitchA));
            }
            setPose(s.hands[h].pose, hand[h], rot);
        }

        // Buttons. Left hand: Q trigger, A grip, Z = X, X = Y, Tab = menu.
        // Right hand: E trigger, D grip, C = A, V = B, Enter = menu.
        // Esc = the left menu button too: on Touch controllers that opens SteamVR's menu.
        // Clicking the touchpad in aim mode pulls the right trigger.
        auto& L = s.hands[0];
        auto& R = s.hands[1];
        if (keys['Q']) L.buttons |= vrlink::kTrigger;
        if (keys['A']) L.buttons |= vrlink::kGrip;
        if (keys['Z']) L.buttons |= vrlink::kPrimary;
        if (keys['X']) L.buttons |= vrlink::kSecondary;
        if (keys[VK_TAB] || keys[VK_ESCAPE]) L.buttons |= vrlink::kMenu;
        if (keys['E']) R.buttons |= vrlink::kTrigger;
        if (keys['D']) R.buttons |= vrlink::kGrip;
        if (keys['C']) R.buttons |= vrlink::kPrimary;
        if (keys['V']) R.buttons |= vrlink::kSecondary;
        if (keys[VK_RETURN]) R.buttons |= vrlink::kMenu;
        if (clicking) R.buttons |= vrlink::kTrigger;
        for (int h = 0; h < 2; ++h) {
            s.hands[h].trigger = jcHand[h] ? 0.0f : mocapTrigger[h];  // round a controller every hand looks like a fist
            s.hands[h].grip = jcHand[h] ? 0.0f : mocapGrip[h];
            if (!jcHand[h]) continue;
            // Joy-Con buttons. Left: ZL trigger, L grip, D-pad left = X, up = Y, - menu
            // (opens SteamVR's menu). Right: ZR trigger, R grip, A, B, + menu. Sticks too.
            const uint32_t b = jc[h].buttons;
            auto& H = s.hands[h];
            const bool left = h == 0;
            const bool trig = b & (left ? JoyCons::kZL : JoyCons::kZR);
            if (gorilla_) {
                // Gorilla Tag: ZL / ZR (L2 / R2) grab with the whole hand (grip + trigger).
                if (trig || (b & (left ? JoyCons::kL : JoyCons::kR))) {
                    H.buttons |= vrlink::kTrigger | vrlink::kGrip;
                    H.trigger = H.grip = 1;
                }
            } else {
                if (trig) H.buttons |= vrlink::kTrigger;
                if (b & (left ? JoyCons::kL : JoyCons::kR)) H.buttons |= vrlink::kGrip;
            }
            if (b & (left ? JoyCons::kLeft : JoyCons::kA)) H.buttons |= vrlink::kPrimary;
            if (b & (left ? JoyCons::kUp : JoyCons::kB)) H.buttons |= vrlink::kSecondary;
            // Menu: - (left Joy-Con) is the game's menu; + is SteamVR's button. PS4 Options
            // and the right Joy-Con's Home press the game's menu (below).
            if (!jc[h].ps4 && (b & (left ? JoyCons::kMinus : JoyCons::kPlus))) H.buttons |= vrlink::kMenu;
            if (b & (left ? JoyCons::kLStick : JoyCons::kRStick)) H.buttons |= vrlink::kStickClick;
            H.stick[0] = jc[h].stick[0];
            H.stick[1] = jc[h].stick[1];
        }
        if (now < gameMenuUntil) s.hands[0].buttons |= vrlink::kMenu;
        // Held, a PS4 Options keeps it pressed (some games open their menu on a long press).
        for (int h = 0; h < 2; ++h)
            if (jcHand[h] && jc[h].ps4 && (jc[h].buttons & (JoyCons::kMinus | JoyCons::kPlus))) s.hands[0].buttons |= vrlink::kMenu;
        s.launcherTick = now;
        write(s);
    }
}
