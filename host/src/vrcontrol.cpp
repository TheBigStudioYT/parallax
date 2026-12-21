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
    RAWINPUTDEVICE devices[2] = {
        {kPageDigitizer, kUsageTouchpad, RIDEV_INPUTSINK, hwnd},
        {kPageGeneric, 0x06, RIDEV_INPUTSINK, hwnd},  // keyboard
    };
    if (!RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE))) return false;
    running_ = true;
    thread_ = std::thread([this] { loop(); });
    return true;
}

void VrControl::stop() {
    if (!running_) return;
    running_ = false;
    if (thread_.joinable()) thread_.join();
    RAWINPUTDEVICE devices[2] = {
        {kPageDigitizer, kUsageTouchpad, RIDEV_REMOVE, nullptr},
        {kPageGeneric, 0x06, RIDEV_REMOVE, nullptr},
    };
    RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE));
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
            keys_[vk] = !(in->data.keyboard.Flags & RI_KEY_BREAK);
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

void VrControl::loop() {
    float yaw = 0, pitch = 0;
    float hand[2][3] = {{-0.25f, 0.75f, -0.35f}, {0.25f, 0.75f, -0.35f}};
    std::map<ULONG, Contact> lastContacts;
    ULONGLONG last = GetTickCount64();
    const float headHeight = 1.1f;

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
        lastContacts = contacts;

        const Quat bodyYaw = yawQ(yaw);
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        auto toWorld = [&](float lx, float ly, float lz, float out[3]) {  // body space -> standing space
            out[0] = lx * cy + lz * sy;
            out[1] = ly;
            out[2] = -lx * sy + lz * cy;
        };

        // Hands: a finger in a hand's zone puts that hand on the ground under it.
        const float reach = reach_;
        bool resting[2] = {true, true};
        for (int h = 0; h < 2; ++h) {
            const Contact* finger = nullptr;
            for (const auto& c : contacts)
                if (c.second.zone == h) finger = &c.second;
            float local[3];
            float speed;
            if (finger) {
                const float zoneX = finger->x * 3.0f - float(h);  // 0..1 across this hand's zone
                local[0] = (h == 0 ? -0.3f : 0.3f) + (zoneX - 0.5f) * 0.5f;
                local[1] = 0.02f;  // the ground
                local[2] = (-0.6f + finger->y * 0.75f) * reach;  // top of the pad = forward
                speed = 30.0f;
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
            const float k = std::min(1.0f, speed * dt);
            for (int i = 0; i < 3; ++i) hand[h][i] += (target[i] - hand[h][i]) * k;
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
            if (resting[h]) {
                const float d[3] = {gaze[0] - hand[h][0], gaze[1] - hand[h][1], gaze[2] - hand[h][2]};
                const float flat = std::sqrt(d[0] * d[0] + d[2] * d[2]);
                const float aimYaw = std::atan2(-d[0], -d[2]);
                const float aimPitch = std::atan2(d[1], flat);
                rot = mul(yawQ(aimYaw), pitchQ(aimPitch + aimTilt_));
            }
            setPose(s.hands[h].pose, hand[h], rot);
        }

        // Buttons. Left hand: Q trigger, A grip, Z = X, X = Y, Tab = menu.
        // Right hand: E trigger, D grip, C = A, V = B, Enter = menu.
        // Esc = the right hand's system button, which opens SteamVR's dashboard (a pause).
        auto& L = s.hands[0];
        auto& R = s.hands[1];
        if (keys['Q']) L.buttons |= vrlink::kTrigger;
        if (keys['A']) L.buttons |= vrlink::kGrip;
        if (keys['Z']) L.buttons |= vrlink::kPrimary;
        if (keys['X']) L.buttons |= vrlink::kSecondary;
        if (keys[VK_TAB]) L.buttons |= vrlink::kMenu;
        if (keys['E']) R.buttons |= vrlink::kTrigger;
        if (keys['D']) R.buttons |= vrlink::kGrip;
        if (keys['C']) R.buttons |= vrlink::kPrimary;
        if (keys['V']) R.buttons |= vrlink::kSecondary;
        if (keys[VK_RETURN] || keys[VK_ESCAPE]) R.buttons |= vrlink::kMenu;
        s.launcherTick = now;
        write(s);
    }
}
