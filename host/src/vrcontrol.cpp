#include "vrcontrol.h"

// mingw's HID headers lack extern "C".
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr USHORT kPageGeneric = 0x01, kPageDigitizer = 0x0D;
constexpr USHORT kUsageX = 0x30, kUsageY = 0x31;
constexpr USHORT kUsageTouchpad = 0x05, kUsageTipSwitch = 0x42, kUsageContactId = 0x51, kUsageContactCount = 0x54;

constexpr float kPi = 3.14159265f;

struct Quat { float w, x, y, z; };
Quat mul(const Quat& a, const Quat& b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
Quat yawQ(float a) { return {std::cos(a / 2), 0, std::sin(a / 2), 0}; }
Quat pitchQ(float a) { return {std::cos(a / 2), std::sin(a / 2), 0, 0}; }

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
    std::memcpy(shared_, &s, sizeof(s));
    shared_->sequence = sequence;
    shared_->driverTick = driverTick;
    MemoryBarrier();
    shared_->sequence = sequence + 1;  // even: done
}

constexpr float kHandDownSpeed = 4.0f;  // m/s
constexpr float kSlamReachMs = 60.0f;   // Space: hands get into place...
constexpr float kSlamPushMs = 110.0f;   // ...then push this long
constexpr float kSlamLength = 1.2f;     // and this far (m)

void VrControl::loop() {
    float yaw = 0, pitch = 0;
    float hand[2][3] = {{-0.25f, 0.75f, -0.35f}, {0.25f, 0.75f, -0.35f}};
    std::map<ULONG, Contact> lastContacts;
    ULONGLONG last = GetTickCount64();
    const float headHeight = 1.1f;
    float aimYaw = 0, aimPitch = 0;  // aim mode's turn of the right hand's laser
    bool wasAiming = false;
    ULONGLONG slamStart = 0, slamUntil = 0;
    float mocapRef[2] = {0, 0};          // each webcam hand's usual size, for depth
    float mocapTrigger[2] = {0, 0}, mocapGrip[2] = {0, 0};

    while (running_) {
        Sleep(4);
        const ULONGLONG now = GetTickCount64();
        const float dt = std::min(0.05f, float(now - last) / 1000.0f);
        last = now;

        std::map<ULONG, Contact> contacts;
        bool keys[256];
        {
            std::lock_guard<std::mutex> lock(mutex_);
            // A finger that hasn't been reported for a while has lifted.
            for (auto it = contacts_.begin(); it != contacts_.end();)
                it = now - it->second.lastSeen > 150 ? contacts_.erase(it) : std::next(it);
            contacts = contacts_;
            std::memcpy(keys, keys_, sizeof(keys));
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

        // Webcam hands.
        Mocap::Hand cam[2];
        bool camHand[2] = {false, false};
        float aspect = 4.0f / 3.0f;
        if (Mocap* m = mocap_; m && m->running()) {
            m->hands(cam);
            aspect = m->aspect();
            for (int h = 0; h < 2; ++h)
                camHand[h] = cam[h].seen && cam[h].time + 250 > now && !(h == 1 && (aiming || clicking));
        }
        for (int h = 0; h < 2; ++h) {
            mocapTrigger[h] = mocapGrip[h] = 0;
            if (!camHand[h]) continue;
            const auto& pts = cam[h].pts;
            // Joint k in units of the camera image's height.
            auto dist = [&](int a, int b) {
                const float dx = (pts[a][0] - pts[b][0]) * aspect, dy = pts[a][1] - pts[b][1],
                            dz = (pts[a][2] - pts[b][2]) * aspect;
                return std::sqrt(dx * dx + dy * dy + dz * dz);
            };
            const float palm = std::max(1e-3f, dist(0, 9));
            // A straight finger's tip is about 2 palm-lengths from the wrist, a curled one under 1.
            auto curl = [&](int tip) { return std::clamp((1.75f - dist(tip, 0) / palm) / 0.8f, 0.0f, 1.0f); };
            const float pinch = std::clamp((0.45f - dist(4, 8) / palm) / 0.25f, 0.0f, 1.0f);
            mocapTrigger[h] = std::max(curl(8), pinch);
            mocapGrip[h] = (curl(12) + curl(16) + curl(20)) / 3.0f;
        }

        for (int h = 0; h < 2 && !slamming; ++h) {
            if (camHand[h]) {
                // Where your hand is in the picture places the virtual hand; how big it
                // looks (compared with usual) says how far forward you reach.
                const auto& pts = cam[h].pts;
                const int palmPts[5] = {0, 5, 9, 13, 17};
                float u = 0, v = 0;
                for (int k : palmPts) u += pts[k][0] / 5, v += pts[k][1] / 5;
                const float dx = (pts[9][0] - pts[0][0]) * aspect, dy = pts[9][1] - pts[0][1];
                const float size = std::max(1e-3f, std::sqrt(dx * dx + dy * dy));
                if (mocapRef[h] <= 0) mocapRef[h] = size;
                mocapRef[h] += (size - mocapRef[h]) * std::min(1.0f, dt / 20.0f);  // adapts over ~20 s
                const float g = mocapGain_ * reach;
                const float forward = std::clamp(0.55f * (1.0f - mocapRef[h] / size), -0.3f, 0.45f);
                const float span = handDrop_ + 0.45f;  // top of the picture to the bottom, in metres
                // The camera faces you, so your right hand is on the left of its picture.
                const float gx = (0.5f - u) * aspect * 0.8f * g;
                const float gy = 0.2f - span / 2 - (v - 0.5f) * span * g;  // relative to the head
                const float gz = -(0.35f + forward * g);
                float local[3] = {gx, headHeight + gy * ct - gz * st, gy * st + gz * ct};  // looking up tilts it too
                float target[3];
                toWorld(local[0], local[1], local[2], target);
                target[1] = local[1];
                const float k = std::min(1.0f, 30.0f * dt);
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
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        const float gaze[3] = {-sy * cp * 3.0f, headHeight + sp * 3.0f, -cy * cp * 3.0f};
        for (int h = 0; h < 2; ++h) {
            Quat rot = groundRot;
            if (camHand[h] && !slamming) {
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
            s.hands[h].trigger = mocapTrigger[h];
            s.hands[h].grip = mocapGrip[h];
        }
        s.launcherTick = now;
        write(s);
    }
}
