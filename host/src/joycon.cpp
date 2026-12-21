#include "joycon.h"

#include <setupapi.h>
// mingw's HID headers lack extern "C".
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr USHORT kNintendo = 0x057E, kJoyConL = 0x2006, kJoyConR = 0x2007;
constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr float kAccelScale = 0.000244f;  // raw -> g (+-8 g)
constexpr float kGyroScale = 0.070f;      // raw -> degrees/s (+-2000 dps)

int16_t le16(const uint8_t* p) { return int16_t(uint16_t(p[0] | (p[1] << 8))); }

// Quaternion helpers (w, x, y, z).
void qmul(const float a[4], const float b[4], float out[4]) {
    const float r[4] = {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
                        a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
                        a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
                        a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
    std::memcpy(out, r, sizeof(r));
}
void qnorm(float q[4]) {
    const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; ++i) q[i] = n > 0 ? q[i] / n : (i == 0 ? 1.0f : 0.0f);
}
// v' = q^-1 v q: a world vector seen from the body.
void toBody(const float q[4], const float v[3], float out[3]) {
    const float qc[4] = {q[0], -q[1], -q[2], -q[3]}, p[4] = {0, v[0], v[1], v[2]};
    float t[4], r[4];
    qmul(qc, p, t);
    qmul(t, q, r);
    out[0] = r[1], out[1] = r[2], out[2] = r[3];
}
void cross(const float a[3], const float b[3], float out[3]) {
    const float r[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    std::memcpy(out, r, sizeof(r));
}

// The Joy-Con's sensor axes -> controller axes (x right, y up, z back, held like a remote:
// top end forward, buttons up). Sensor X runs along the Joy-Con toward its top (shoulder
// button) end; Z leaves the button face on the left Joy-Con and the back on the right one
// (factory "flat on a table" offsets: Z = +4081 left, -4081 right).
void toController(int side, const float s[3], float c[3]) {
    if (side == 0) {
        c[0] = -s[1], c[1] = s[2], c[2] = -s[0];
    } else {
        c[0] = s[1], c[1] = -s[2], c[2] = -s[0];
    }
}

}  // namespace

struct JoyCons::Device {
    std::wstring path;
    HANDLE handle = INVALID_HANDLE_VALUE;
    int side = 0;
    USHORT inLen = 0, outLen = 0;
    uint8_t counter = 0;
    std::thread thread;
    std::atomic<bool> alive{true};
};

// --- motion -------------------------------------------------------------------------

void JoyCons::handleReport(int side, const uint8_t* d, size_t n) {
    if (n < 49 || d[0] != 0x30) return;
    std::lock_guard<std::mutex> lock(mutex_);
    State& st = states_[side];
    st.connected = true;
    st.time = GetTickCount64();
    st.battery = std::min(4, (d[2] >> 5) & 7);
    st.buttons = uint32_t(d[3]) | (uint32_t(d[4]) << 8) | (uint32_t(d[5]) << 16);
    const uint8_t* sp = d + (side == 0 ? 6 : 9);
    const int sx = sp[0] | ((sp[1] & 0xF) << 8), sy = (sp[1] >> 4) | (sp[2] << 4);
    auto axis = [](int v) {
        float f = (v - 2048) / 1400.0f;
        if (std::fabs(f) < 0.12f) return 0.0f;  // dead zone
        return std::clamp(f, -1.0f, 1.0f);
    };
    st.stick[0] = axis(sx);
    st.stick[1] = axis(sy);

    Fusion& f = fusion_[side];
    for (int k = 0; k < 3; ++k) {  // three samples, 5 ms apart
        const uint8_t* m = d + 13 + k * 12;
        const float accRaw[3] = {le16(m) * kAccelScale, le16(m + 2) * kAccelScale, le16(m + 4) * kAccelScale};
        const float gyroRaw[3] = {le16(m + 6) * kGyroScale, le16(m + 8) * kGyroScale, le16(m + 10) * kGyroScale};
        const float dt = 0.005f;

        // Gyro offset: learnt while the Joy-Con lies still.
        const float accLen = std::sqrt(accRaw[0] * accRaw[0] + accRaw[1] * accRaw[1] + accRaw[2] * accRaw[2]);
        // "Still" means the reading barely changes (not that it's near zero: a Joy-Con's
        // offset can be several degrees a second). A hand turning slowly and steadily
        // looks just like an offset to the gyro, and turning about "up" can't be seen by
        // the accelerometer, so a wrong offset makes the heading creep. So the offset is
        // learnt only while the Joy-Con lies on something: the gyro barely jitters and the
        // accelerometer doesn't wobble (held in a hand, both do). The looser "held still"
        // test is used once, for a first estimate, if it hasn't been put down yet.
        bool still = std::fabs(accLen - 1.0f) < 0.06f;
        bool table = std::fabs(accLen - 1.0f) < 0.04f;
        for (int i = 0; i < 3; ++i) {
            const float dev = std::fabs(gyroRaw[i] - f.avg[i]);
            still &= dev < 2.0f;
            table &= dev < 1.2f && std::fabs(accRaw[i] - f.accAvg[i]) < 0.015f;
            f.avg[i] += (gyroRaw[i] - f.avg[i]) * 0.05f;
            f.accAvg[i] += (accRaw[i] - f.accAvg[i]) * 0.05f;
        }
        f.stillTime = still ? f.stillTime + dt : 0;
        f.tableTime = table ? f.tableTime + dt : 0;
        if (!table) f.tableCount = 0;
        for (int i = 0; i < 3; ++i) f.tableSum[i] = (f.tableCount ? f.tableSum[i] : 0) + (table ? gyroRaw[i] : 0);
        if (table) ++f.tableCount;
        if (f.tableTime > 1.0f) {
            float mean[3], change = 0;
            for (int i = 0; i < 3; ++i) {
                mean[i] = f.tableSum[i] / f.tableCount;
                change = std::max(change, std::fabs(mean[i] - f.bias[i]));
            }
            const float rate = f.tableLearnt ? 0.01f : 1.0f;  // the first time, take it at once
            for (int i = 0; i < 3; ++i) f.bias[i] += (mean[i] - f.bias[i]) * rate;
            if (!f.tableLearnt && (!f.biasLearnt || change > 0.4f)) {
                // Until now it drifted by the offset: start the orientation again.
                f.started = false;
                ++st.epoch;
            }
            f.biasLearnt = f.tableLearnt = true;
        } else if (!f.biasLearnt && f.stillTime > 0.6f) {
            for (int i = 0; i < 3; ++i) f.bias[i] = f.avg[i];
            f.biasLearnt = true;
            f.started = false;
            ++st.epoch;
        }

        float gyroS[3], acc[3], gyro[3];
        for (int i = 0; i < 3; ++i) gyroS[i] = (gyroRaw[i] - f.bias[i]) * kDegToRad;
        toController(side, accRaw, acc);
        toController(side, gyroS, gyro);
        for (int i = 0; i < 3; ++i) gyro[i] *= f.gyroSign[i];
        if (accLen < 0.2f) continue;
        float up[3] = {acc[0] / accLen, acc[1] / accLen, acc[2] / accLen};  // at rest it reads "up"

        if (!f.started) {
            // Start level: turn the measured up onto the world's up (heading arbitrary).
            const float y[3] = {0, 1, 0};
            float axisV[3];
            cross(up, y, axisV);
            const float c = std::clamp(up[1], -1.0f, 1.0f);
            const float s = std::sqrt(std::max(0.0f, (1 - c) / 2)), al = std::sqrt(axisV[0] * axisV[0] + axisV[1] * axisV[1] + axisV[2] * axisV[2]);
            f.q[0] = std::sqrt((1 + c) / 2);
            for (int i = 0; i < 3; ++i) f.q[i + 1] = al > 1e-6f ? axisV[i] / al * s : 0;
            qnorm(f.q);
            std::memcpy(f.lastUp, up, sizeof(up));
            f.started = true;
            continue;
        }

        // Check each gyro axis against the accelerometer: turning about it should move "up"
        // the way the gyro predicts (d up / dt = -w x up). Only an axis that clearly
        // dominates the turn votes; one that keeps disagreeing is flipped. (Turning about
        // the axis that points up can't be checked: that one is checked once it's tilted.)
        if (std::fabs(accLen - 1.0f) < 0.15f) {
            const float meas[3] = {up[0] - f.lastUp[0], up[1] - f.lastUp[1], up[2] - f.lastUp[2]};
            float part[3][3], len[3], total = 0;
            for (int i = 0; i < 3; ++i) {
                float w[3] = {0, 0, 0};
                w[i] = gyro[i];
                cross(w, up, part[i]);
                len[i] = std::sqrt(part[i][0] * part[i][0] + part[i][1] * part[i][1] + part[i][2] * part[i][2]);
                total += len[i];
            }
            for (int i = 0; i < 3; ++i) {
                if (len[i] < 0.6f || len[i] < 0.65f * total) continue;
                const float dot = -(part[i][0] * meas[0] + part[i][1] * meas[1] + part[i][2] * meas[2]);
                f.signVotes[i] = std::clamp(f.signVotes[i] + (dot > 0 ? 1.0f : -1.0f), -200.0f, 200.0f);
                if (f.signVotes[i] < -40) {
                    f.gyroSign[i] = -f.gyroSign[i];
                    f.signVotes[i] = 0;
                }
            }
        }
        std::memcpy(f.lastUp, up, sizeof(up));

        // Mahony: nudge the gyro so the estimated up follows the measured up, but only
        // when the Joy-Con isn't being swung (then the accelerometer reads the swing too).
        const float world[3] = {0, 1, 0};
        float est[3], err[3];
        toBody(f.q, world, est);
        cross(up, est, err);
        const float trust = std::clamp(1.0f - 5.0f * std::fabs(accLen - 1.0f), 0.0f, 1.0f);
        const float kp = 2.0f * trust;
        const float w[3] = {gyro[0] + kp * err[0], gyro[1] + kp * err[1], gyro[2] + kp * err[2]};
        const float dq[4] = {0, w[0] * dt * 0.5f, w[1] * dt * 0.5f, w[2] * dt * 0.5f};
        float t[4];
        qmul(f.q, dq, t);
        for (int i = 0; i < 4; ++i) f.q[i] += t[i];
        qnorm(f.q);
    }
    std::memcpy(st.rot, f.q, sizeof(st.rot));
}

// --- the devices ----------------------------------------------------------------------

namespace {

bool writeReport(HANDLE h, const std::vector<uint8_t>& buf) {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD done = 0;
    BOOL ok = WriteFile(h, buf.data(), DWORD(buf.size()), nullptr, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, 200) == WAIT_OBJECT_0) ok = GetOverlappedResult(h, &ov, &done, FALSE);
        else CancelIo(h);
    }
    CloseHandle(ov.hEvent);
    // Some Bluetooth stacks only take output reports this way.
    if (!ok) ok = HidD_SetOutputReport(h, const_cast<uint8_t*>(buf.data()), ULONG(buf.size()));
    return ok;
}

void subcommand(HANDLE h, USHORT outLen, uint8_t& counter, uint8_t cmd, const std::vector<uint8_t>& args) {
    std::vector<uint8_t> buf(std::max<USHORT>(outLen, 49), 0);
    static const uint8_t rumbleOff[8] = {0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};
    buf[0] = 0x01;
    buf[1] = counter++ & 0x0F;
    std::memcpy(&buf[2], rumbleOff, 8);
    buf[10] = cmd;
    for (size_t i = 0; i < args.size() && 11 + i < buf.size(); ++i) buf[11 + i] = args[i];
    if (outLen) buf.resize(outLen);
    writeReport(h, buf);
    Sleep(30);
}

}  // namespace

void JoyCons::readLoop(Device* d) {
    auto setup = [&] {
        subcommand(d->handle, d->outLen, d->counter, 0x40, {0x01});  // motion sensor on
        subcommand(d->handle, d->outLen, d->counter, 0x03, {0x30});  // full 60 Hz reports
        subcommand(d->handle, d->outLen, d->counter, 0x30, {uint8_t(d->side == 0 ? 0x01 : 0x08)});  // a player light
    };
    setup();
    std::vector<uint8_t> buf(std::max<USHORT>(d->inLen, 64));
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ULONGLONG lastFull = GetTickCount64(), lastReport = GetTickCount64();
    while (running_ && d->alive) {
        ResetEvent(ov.hEvent);
        DWORD got = 0;
        BOOL ok = ReadFile(d->handle, buf.data(), DWORD(buf.size()), nullptr, &ov);
        if (!ok && GetLastError() != ERROR_IO_PENDING) break;  // unplugged / turned off
        if (WaitForSingleObject(ov.hEvent, 200) != WAIT_OBJECT_0) {
            CancelIo(d->handle);
            GetOverlappedResult(d->handle, &ov, &got, TRUE);
        } else if (GetOverlappedResult(d->handle, &ov, &got, FALSE) && got) {
            if (buf[0] == 0x30) {
                handleReport(d->side, buf.data(), got);
                lastFull = lastReport = GetTickCount64();
            }
        } else {
            break;
        }
        // Silent for 4 s even after asking again (a Bluetooth hiccup can leave the
        // connection open but dead): close it, and the scanner opens it afresh.
        if (GetTickCount64() - lastReport > 4000) break;
        // Not in full report mode (just connected, or another app changed it): ask again.
        if (GetTickCount64() - lastFull > 1500) {
            setup();
            lastFull = GetTickCount64();
        }
    }
    CloseHandle(ov.hEvent);
    d->alive = false;
    std::lock_guard<std::mutex> lock(mutex_);
    states_[d->side].connected = false;
}

void JoyCons::scan() {
    while (running_) {
        // Forget Joy-Cons that went away.
        {
            std::lock_guard<std::mutex> lock(devicesMutex_);
            for (auto it = devices_.begin(); it != devices_.end();) {
                if (!(*it)->alive) {
                    if ((*it)->thread.joinable()) (*it)->thread.join();
                    CloseHandle((*it)->handle);
                    delete *it;
                    it = devices_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        GUID hid;
        HidD_GetHidGuid(&hid);
        HDEVINFO set = SetupDiGetClassDevsW(&hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set != INVALID_HANDLE_VALUE) {
            SP_DEVICE_INTERFACE_DATA iface{};
            iface.cbSize = sizeof(iface);
            for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid, i, &iface); ++i) {
                DWORD need = 0;
                SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &need, nullptr);
                std::vector<uint8_t> mem(need + sizeof(wchar_t));
                auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(mem.data());
                detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
                if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, nullptr, nullptr)) continue;
                const std::wstring path = detail->DevicePath;
                std::wstring lower = path;
                for (auto& ch : lower) ch = towlower(ch);
                if (lower.find(L"057e") == std::wstring::npos) continue;  // not Nintendo's
                {
                    std::lock_guard<std::mutex> lock(devicesMutex_);
                    bool known = false;
                    for (Device* d : devices_) known |= d->path == path;
                    if (known) continue;
                }
                HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
                if (h == INVALID_HANDLE_VALUE) continue;
                HIDD_ATTRIBUTES attr{};
                attr.Size = sizeof(attr);
                int side = -1;
                if (HidD_GetAttributes(h, &attr) && attr.VendorID == kNintendo)
                    side = attr.ProductID == kJoyConL ? 0 : attr.ProductID == kJoyConR ? 1 : -1;
                bool taken = false;
                {
                    std::lock_guard<std::mutex> lock(devicesMutex_);
                    for (Device* d : devices_) taken |= d->side == side;
                }
                if (side < 0 || taken) {  // not a Joy-Con, or that side is already in use
                    CloseHandle(h);
                    continue;
                }
                auto* d = new Device();
                d->path = path;
                d->handle = h;
                d->side = side;
                PHIDP_PREPARSED_DATA pp = nullptr;
                if (HidD_GetPreparsedData(h, &pp)) {
                    HIDP_CAPS caps{};
                    if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
                        d->inLen = caps.InputReportByteLength;
                        d->outLen = caps.OutputReportByteLength;
                    }
                    HidD_FreePreparsedData(pp);
                }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    fusion_[side] = Fusion();
                }
                std::lock_guard<std::mutex> lock(devicesMutex_);
                devices_.push_back(d);
                d->thread = std::thread(&JoyCons::readLoop, this, d);
            }
            SetupDiDestroyDeviceInfoList(set);
        }
        for (int i = 0; i < 20 && running_; ++i) Sleep(100);  // look again in 2 s
    }
}

void JoyCons::start() {
    if (running_) return;
    running_ = true;
    scanner_ = std::thread(&JoyCons::scan, this);
}

void JoyCons::stop() {
    if (!running_) return;
    running_ = false;
    if (scanner_.joinable()) scanner_.join();
    std::lock_guard<std::mutex> lock(devicesMutex_);
    for (Device* d : devices_) {
        d->alive = false;
        if (d->thread.joinable()) d->thread.join();
        CloseHandle(d->handle);
        delete d;
    }
    devices_.clear();
    std::lock_guard<std::mutex> lock2(mutex_);
    states_[0].connected = states_[1].connected = false;
}

JoyCons::State JoyCons::state(int side) {
    std::lock_guard<std::mutex> lock(mutex_);
    return states_[side & 1];
}
