#include "joycon.h"

#include <setupapi.h>
// mingw's HID headers lack extern "C".
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace {

constexpr USHORT kNintendo = 0x057E, kJoyConL = 0x2006, kJoyConR = 0x2007;
// Sony: DualShock 4 (first and second model) and its USB wireless adapter.
constexpr USHORT kSony = 0x054C, kDs4A = 0x05C4, kDs4B = 0x09CC, kDs4Dongle = 0x0BA0;
constexpr float kMovingLevel = 0.1f;  // Joy-Cons: how firmly to level while moving (1 = as when still)
constexpr float kDegToRad = 3.14159265f / 180.0f;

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
void toWorld(const float q[4], const float v[3], float out[3]) {
    const float qc[4] = {q[0], -q[1], -q[2], -q[3]}, p[4] = {0, v[0], v[1], v[2]};
    float t[4], r[4];
    qmul(q, p, t);
    qmul(t, qc, r);
    out[0] = r[1], out[1] = r[2], out[2] = r[3];
}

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
// top end forward, buttons up). Sensor X runs toward its top (shoulder button) end; Z
// leaves the button face on the left Joy-Con and the back on the right one.
void toController(int side, const float s[3], float c[3]) {
    if (side == 0) c[0] = -s[1], c[1] = s[2], c[2] = -s[0];
    else c[0] = s[1], c[1] = -s[2], c[2] = -s[0];
}

}  // namespace

struct JoyCons::Device {
    std::wstring path;
    HANDLE handle = INVALID_HANDLE_VALUE;
    std::atomic<int> side{0};
    bool ps4 = false, bluetooth = false, dongle = false;
    std::atomic<bool> lightDirty{true};  // lightbar colour to (re)send
    USHORT inLen = 0, outLen = 0, featureLen = 0;
    uint8_t counter = 0;
    std::thread thread;
    std::atomic<bool> alive{true};
};

// --- motion -------------------------------------------------------------------------

// One motion sample, already in controller axes (x right, y up, z back): accelerometer in
// g, gyro in degrees a second (offset not yet removed). Shared by Joy-Cons and PS4 pads.
void JoyCons::fuse(Fusion& f, const float accRaw[3], const float gyroRaw[3], float dt, float levelling) {
    {

        // Gyro offset. "Still" means the reading barely changes (not that it's near zero:
        // a Joy-Con's offset can be several degrees a second). A hand turning slowly looks
        // just like an offset, so the offset is only measured while the Joy-Con lies on
        // something (the gyro barely jitters and the accelerometer doesn't wobble). The
        // looser "held still" test gives a first estimate if it hasn't been put down yet.
        // While playing, the filter below keeps trimming what's left.
        const float accLen = std::sqrt(accRaw[0] * accRaw[0] + accRaw[1] * accRaw[1] + accRaw[2] * accRaw[2]);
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
            const float rate = f.tableLearnt ? 0.01f : 1.0f;  // the first time, take it at once
            for (int i = 0; i < 3; ++i) f.bias[i] += (f.tableSum[i] / f.tableCount - f.bias[i]) * rate;
            for (float& v : f.integral) v = 0;  // measured directly now
            f.biasLearnt = f.tableLearnt = true;
        } else if (!f.biasLearnt && !f.haveCalibration && f.stillTime > 1.0f) {
            for (int i = 0; i < 3; ++i) f.bias[i] = f.avg[i];
            f.biasLearnt = true;
        }

        float acc[3], raw[3], gyro[3];
        for (int i = 0; i < 3; ++i) raw[i] = (gyroRaw[i] - f.bias[i]) * kDegToRad, acc[i] = accRaw[i];
        if (accLen < 0.2f) return;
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
            f.up[0] = f.up[2] = 0, f.up[1] = 1;
            f.started = true;
            return;
        }

        // The gyro uses the accelerometer's axes (one sensor chip; the same as
        // JoyShockLibrary, whose gravity fusion depends on it). No guessing at signs: an
        // earlier self-check misjudged during fast swings. Invert in Settings if needed.
        // Scale: 0.070 dps a count, the LSM6DS3 datasheet value (also the Linux driver's).
        const float rate = std::sqrt(raw[0] * raw[0] + raw[1] * raw[1] + raw[2] * raw[2]);
        for (int i = 0; i < 3; ++i) gyro[i] = raw[i];

        // Mahony: nudge the gyro so the estimated up follows the measured up, only when
        // the accelerometer is reading gravity (about 1 g, not turning fast: a swing adds
        // its own acceleration). The integral slowly learns what's left of the offset;
        // over a game every axis spends time level, so all three get trimmed.
        const float world[3] = {0, 1, 0};
        float est[3], err[3];
        toBody(f.q, world, est);
        cross(up, est, err);
        // (Gains tuned on simulated 60 s sessions: kp 3, ki 0.02.)
        const float trust = std::clamp(1.0f - 10.0f * std::fabs(accLen - 1.0f), 0.0f, 1.0f) *
                            std::clamp(1.0f - rate / 4.0f, 0.0f, 1.0f);
        const float kp = 3.0f * trust * levelling, ki = 0.02f * trust * levelling;
        for (int i = 0; i < 3; ++i)
            f.integral[i] = std::clamp(f.integral[i] + ki * err[i] * dt, -0.1f, 0.1f);  // at most ~6 dps
        const float w[3] = {gyro[0] + kp * err[0] + f.integral[0], gyro[1] + kp * err[1] + f.integral[1],
                            gyro[2] + kp * err[2] + f.integral[2]};
        // The turn over this sample, exactly (a hard swing turns 6 degrees in one).
        const float half = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]) * dt * 0.5f;
        const float part = half > 1e-6f ? std::sin(half) / half * dt * 0.5f : dt * 0.5f;
        const float dq[4] = {std::cos(half), w[0] * part, w[1] * part, w[2] * part};
        float t[4];
        qmul(f.q, dq, t);
        std::copy(t, t + 4, f.q);

        // The nudge above needs calm moments, and hard swings have none: a right hand in real
        // play ended up 25 degrees tilted. But however a hand swings about, it stays with you,
        // so its pushes cancel out: averaged over a second or two what is left is gravity, and
        // that should point up.
        float push[3];
        toWorld(f.q, acc, push);
        for (int i = 0; i < 3; ++i) f.up[i] += (push[i] - f.up[i]) * dt / 1.5f;
        const float n = std::max(0.3f, std::sqrt(f.up[0] * f.up[0] + f.up[1] * f.up[1] + f.up[2] * f.up[2]));
        const float tx = -f.up[2] / n * dt * 0.5f, tz = f.up[0] / n * dt * 0.5f;
        const float level[4] = {1, tx, 0, tz};
        qmul(level, f.q, t);
        std::copy(t, t + 4, f.q);
        qnorm(f.q);
        const float ux = f.up[0], uy = f.up[1], uz = f.up[2];  // (the average turns with it)
        f.up[0] = ux - 2 * tz * uy, f.up[1] = uy + 2 * (tz * ux - tx * uz), f.up[2] = uz + 2 * tx * uy;
    }
}

void JoyCons::setCalibration(int side, const uint8_t* c, bool user) {
    std::lock_guard<std::mutex> lock(mutex_);
    Fusion& f = fusion_[side & 1];
    if (f.haveUserCalibration && !user) return;  // the user's own calibration wins
    float origin[3], scale[3], accScale[3];
    for (int i = 0; i < 3; ++i) {
        const int accSpan = le16(c + 6 + 2 * i) - le16(c + 2 * i);  // 4 g, at +-8 g
        accScale[i] = accSpan > 14000 && accSpan < 19000 ? 4.0f / float(accSpan) : 1 / 4096.0f;
        const int zero = le16(c + 12 + 2 * i), span = le16(c + 18 + 2 * i) - zero;
        if (span < 5000 || span > 25000 || zero < -2000 || zero > 2000) return;  // blank / broken
        origin[i] = float(zero);
        scale[i] = 936.0f / float(span);  // degrees a second per count (+-2000 range)
    }
    std::copy(origin, origin + 3, f.gyroOrigin);
    std::copy(scale, scale + 3, f.gyroScale);
    std::copy(accScale, accScale + 3, f.jcAccScale);
    f.haveCalibration = true;
    f.haveUserCalibration |= user;
    if (!f.tableLearnt) {  // the stored zero point beats a guess made while held
        for (float& b : f.bias) b = 0;
        for (float& v : f.integral) v = 0;
        f.biasLearnt = true;
    }
}

bool JoyCons::hasCalibration(int side) {
    std::lock_guard<std::mutex> lock(mutex_);
    return fusion_[side & 1].haveCalibration;
}

double JoyCons::nowSeconds() {
    static const double period = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / double(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) * period;
}

void JoyCons::startRecording() {
    std::lock_guard<std::mutex> lock(mutex_);
    record_ = {'P', 'J', 'C', 'R', 1, 0, 0, 0};
    record_.reserve(400000);  // 30 s of both
    recordStart_ = nowSeconds();
    recording_ = true;
}

std::vector<uint8_t> JoyCons::stopRecording() {
    std::lock_guard<std::mutex> lock(mutex_);
    recording_ = false;
    return std::exchange(record_, {});
}

void JoyCons::record(int side, const uint8_t* d, size_t n) {
    if (!recording_) return;
    const uint32_t us = uint32_t((nowSeconds() - recordStart_) * 1e6);
    for (int i = 0; i < 4; ++i) record_.push_back(uint8_t(us >> (8 * i)));
    record_.push_back(uint8_t(side));
    record_.insert(record_.end(), d, d + std::min<size_t>(n, 49));
    record_.resize(record_.size() + 49 - std::min<size_t>(n, 49));
}

std::string JoyCons::calibrationText() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string s;
    char b[64];
    for (const Fusion& f : fusion_) {
        auto three = [&](const char* name, const float* v) {
            std::snprintf(b, sizeof(b), " %s %.6g %.6g %.6g", name, double(v[0]), double(v[1]), double(v[2]));
            s += b;
        };
        three("gyro0", f.gyroOrigin), three("gyro", f.gyroScale), three("bias", f.bias);
        three("acc0", f.accOrigin), three("ps4acc", f.accScale), three("acc", f.jcAccScale);
        std::snprintf(b, sizeof(b), " range %g |", double(f.accRange));
        s += b;
    }
    return s;
}

void JoyCons::handleReport(int side, const uint8_t* d, size_t n) {
    // A reply to "read SPI flash" (0x10): address at 15..18, length 19, data from 20.
    if (n >= 46 && d[0] == 0x21 && d[14] == 0x10 && (d[13] & 0x80)) {
        const uint32_t addr = d[15] | (d[16] << 8) | (d[17] << 16) | (uint32_t(d[18]) << 24);
        if (addr == 0x6020 && d[19] >= 24) setCalibration(side, d + 20, false);
        if (addr == 0x8026 && d[19] >= 26 && d[20] == 0xB2 && d[21] == 0xA1) setCalibration(side, d + 22, true);
        return;
    }
    if (n < 49 || d[0] != 0x30) return;
    std::lock_guard<std::mutex> lock(mutex_);
    State& st = states_[side];
    st.connected = true;
    st.time = GetTickCount64();
    st.battery = std::min(4, (d[2] >> 5) & 7);
    st.buttons = uint32_t(d[3]) | (uint32_t(d[4]) << 8) | (uint32_t(d[5]) << 16);
    const uint8_t* sp = d + (side == 0 ? 6 : 9);
    const int sx = sp[0] | ((sp[1] & 0xF) << 8), sy = (sp[1] >> 4) | (sp[2] << 4);
    float v[2];
    stick(fusion_[side].sticks[0], (sx - 2048) / 1400.0f, (sy - 2048) / 1400.0f, 0.015f, v);
    // The left Joy-Con's stick is that hand's thumbstick; the right one's turns your view.
    st.stick[0] = side == 0 ? v[0] : 0;
    st.stick[1] = side == 0 ? v[1] : 0;
    st.look[0] = side == 1 ? v[0] : 0;
    st.look[1] = side == 1 ? v[1] : 0;

    record(side, d, 49);

    Fusion& f = fusion_[side];
    for (int k = 0; k < 3; ++k) {  // three samples, 5 ms apart
        const uint8_t* m = d + 13 + k * 12;
        float accRaw[3], gyroRaw[3], acc[3], gyro[3];
        for (int i = 0; i < 3; ++i) {
            accRaw[i] = le16(m + 2 * i) * f.jcAccScale[i] * f.accRange;
            gyroRaw[i] = (le16(m + 6 + 2 * i) - f.gyroOrigin[i]) * f.gyroScale[i];
        }
        toController(side, accRaw, acc);
        toController(side, gyroRaw, gyro);
        {  // Half a second of about 2 g (or half) without turning: that's gravity, misread.
            const float g = std::sqrt(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
            const bool turning = std::fabs(gyro[0]) + std::fabs(gyro[1]) + std::fabs(gyro[2]) > 90.0f;
            f.rangeVotes = turning ? 0 : g > 1.6f && g < 2.4f ? std::max(f.rangeVotes, 0) + 1
                                       : g > 0.4f && g < 0.6f ? std::min(f.rangeVotes, 0) - 1 : 0;
            if (std::abs(f.rangeVotes) > 100) {
                f.accRange = f.rangeVotes > 0 ? 1.0f : 2.0f;
                f.rangeVotes = 0;
                f.started = false;
                f.swing.reset();
            }
        }
        // A slow push looks like a tilt to the accelerometer; levelling firmly while the
        // hand moves would turn the push into a tilt and lose it.
        fuse(f, acc, gyro, 0.005f, f.swing.still() ? 1.0f : kMovingLevel);
        for (int i = 0; i < 3; ++i) gyro[i] -= f.bias[i];
        f.swing.update(acc, gyro, f.q, 0.005f);
    }
    std::memcpy(st.rot, f.q, sizeof(st.rot));
    std::copy(f.swing.travel().begin(), f.swing.travel().end(), st.travel);
    std::copy(f.swing.velocity().begin(), f.swing.velocity().end(), st.vel);
    st.sampleTime = nowSeconds();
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
        subcommand(d->handle, d->outLen, d->counter, 0x41, {0x03, 0x03, 0x01, 0x01});  // gyro 2000 dps, accelerometer 16 g
        subcommand(d->handle, d->outLen, d->counter, 0x03, {0x30});  // full 60 Hz reports
        subcommand(d->handle, d->outLen, d->counter, 0x30, {uint8_t(d->side == 0 ? 0x01 : 0x08)});  // a player light
    };
    setup();
    // Ask for the stored calibration: factory (0x6020, 24 bytes) and the user's (0x8026:
    // a 2-byte "is set" mark, then 24 bytes). Asked again until the answer comes.
    auto askCalibration = [&] {
        subcommand(d->handle, d->outLen, d->counter, 0x10, {0x20, 0x60, 0x00, 0x00, 24});
        subcommand(d->handle, d->outLen, d->counter, 0x10, {0x26, 0x80, 0x00, 0x00, 26});
    };
    askCalibration();
    int calTries = 1;
    ULONGLONG lastAsk = GetTickCount64();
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
            } else if (buf[0] == 0x21) {
                handleReport(d->side, buf.data(), got);  // subcommand replies (calibration)
            }
        } else {
            break;
        }
        // Silent for 4 s even after asking again (a Bluetooth hiccup can leave the
        // connection open but dead): close it, and the scanner opens it afresh.
        if (GetTickCount64() - lastReport > 4000) break;
        if (calTries < 5 && !hasCalibration(d->side) && GetTickCount64() - lastAsk > 1500) {
            askCalibration();
            ++calTries;
            lastAsk = GetTickCount64();
        }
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

// --- PS4 controllers ------------------------------------------------------------------
//
// Layout from the Linux driver (hid-playstation) and SDL: after the report ID (and two more
// bytes over Bluetooth) come sticks, 3 button bytes, L2, R2, a sensor clock (5.33 us a
// tick), temperature, gyro x y z, accelerometer x y z, ..., battery. Its motion axes are
// already ours: x right, y up out of the touchpad, z toward you; gyro right-handed.

namespace {

uint32_t ps4Buttons(int side, const uint8_t* c) {
    const uint8_t b0 = c[4], b1 = c[5], b2 = c[6];
    const bool left = side == 0;
    uint32_t b = 0;
    auto set = [&](bool on, uint32_t l, uint32_t r) { if (on) b |= left ? l : r; };
    set(b1 & 0x0C || c[7] > 60 || c[8] > 60, JoyCons::kZL, JoyCons::kZR);  // L2 / R2: trigger
    set(b1 & 0x03, JoyCons::kL, JoyCons::kR);                               // L1 / R1: grip
    set(b0 & 0x20, JoyCons::kLeft, JoyCons::kA);                            // Cross: primary (A / X)
    set(b0 & 0x80, JoyCons::kUp, JoyCons::kB);                              // Triangle: secondary (B / Y)
    set(b1 & 0x20, JoyCons::kMinus, JoyCons::kPlus);                        // Options: menu
    set(b1 & 0xC0, JoyCons::kLStick, JoyCons::kRStick);                     // L3 / R3: stick click
    set(b2 & 0x03, JoyCons::kCapture, JoyCons::kHome);                      // PS / touchpad click: recentre
    set(b0 & 0x40, JoyCons::kLSR, JoyCons::kRSR);                           // Circle: laser angle up
    set(b0 & 0x10, JoyCons::kLSL, JoyCons::kRSL);                           // Square: laser angle down
    const int hat = b0 & 0x0F;                                                // D-pad: arms lower / higher
    if (hat == 3 || hat == 4 || hat == 5) b |= JoyCons::kArmDown;
    if (hat == 0 || hat == 1 || hat == 7) b |= JoyCons::kArmUp;
    return b;
}

constexpr uint32_t kPs4Share = 1u << 31;  // internal: Share swaps the hands

uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n) {
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

}  // namespace

void JoyCons::setPs4Calibration(int side, const uint8_t* d, size_t n, bool bt) {
    if (n < 35) return;
    auto at = [&](int i) { return float(le16(d + i)); };
    float bias[3] = {at(1), at(3), at(5)}, plus[3], minus[3];
    for (int i = 0; i < 3; ++i) {
        // Bluetooth: pitch+ yaw+ roll+ pitch- yaw- roll-. USB: pitch+ pitch- yaw+ ...
        plus[i] = bt ? at(7 + 2 * i) : at(7 + 4 * i);
        minus[i] = bt ? at(13 + 2 * i) : at(9 + 4 * i);
    }
    const float speed2x = at(19) + at(21);
    std::lock_guard<std::mutex> lock(mutex_);
    Fusion& f = fusion_[side];
    bool ok = speed2x > 100;
    float gs[3], ao[3], as[3];
    for (int i = 0; i < 3; ++i) {
        const float den = std::fabs(plus[i] - bias[i]) + std::fabs(minus[i] - bias[i]);
        gs[i] = den > 0 ? speed2x / den : 0;
        ok &= gs[i] > 0.03f && gs[i] < 0.12f && std::fabs(bias[i]) < 1000;
        const float range = at(23 + 4 * i) - at(25 + 4 * i);  // +1 g reading - (-1 g) reading
        ao[i] = at(23 + 4 * i) - range / 2;
        as[i] = range != 0 ? 2 / range : 0;
        ok &= range > 10000 && range < 24000 && std::fabs(ao[i]) < 3000;
    }
    if (!ok) {  // a copy controller with no or bad calibration: keep the nominal values
        f.haveCalibration = true;
        return;
    }
    for (int i = 0; i < 3; ++i) {
        f.gyroOrigin[i] = bias[i];
        f.gyroScale[i] = gs[i];
        f.accOrigin[i] = ao[i];
        f.accScale[i] = as[i];
    }
    f.haveCalibration = true;
    if (!f.tableLearnt) {
        for (float& v : f.bias) v = 0;
        for (float& v : f.integral) v = 0;
        f.biasLearnt = false;
    }
}

void JoyCons::handlePs4Report(int side, const uint8_t* d, size_t n, bool bt) {
    const uint8_t* c = nullptr;  // the common part
    if (bt && d[0] == 0x11 && n >= 3 + 32) c = d + 3;
    else if (!bt && d[0] == 0x01 && n >= 1 + 32) c = d + 1;
    if (!c) return;
    std::lock_guard<std::mutex> lock(mutex_);
    State& st = states_[side];
    Fusion& f = fusion_[side];
    st.connected = true;
    st.ps4 = true;
    record(side + 2, c, size_t(d + n - c));
    st.time = GetTickCount64();
    const int level = c[29] & 0x0F;  // 0..10 (11 = full, on the cable)
    st.battery = std::clamp((level * 4 + 5) / 10, 0, 4);
    uint32_t b = ps4Buttons(side, c);
    if (c[5] & 0x10) b |= kPs4Share;
    f.lastPs4Buttons = b;
    st.buttons = b & ~kPs4Share;
    // Left stick: this hand's thumbstick. Right stick: turns and tilts your view. Up = +y.
    // (Filtered after the motion below, which works out the time step.)
    const float lsx = (c[0] - 128) / 110.0f, lsy = -(c[1] - 128) / 110.0f;
    const float rsx = (c[2] - 128) / 110.0f, rsy = -(c[3] - 128) / 110.0f;

    // Motion: one sample a report (every 4 ms or so); time from the controller's clock.
    const int stamp = c[9] | (c[10] << 8);
    float dt = 0.004f;
    if (f.lastStamp >= 0) {
        const int ticks = (stamp - f.lastStamp) & 0xFFFF;
        const float t = ticks * (16.0f / 3.0f) * 1e-6f;
        if (t > 0.0005f && t < 0.05f) dt = t;
        else if (ticks == 0) { f.lastStamp = stamp; return; }  // the same sample again
    }
    f.lastStamp = stamp;
    stick(f.sticks[0], lsx, lsy, dt, st.stick);
    stick(f.sticks[1], rsx, rsy, dt, st.look);
    float acc[3], gyro[3];
    for (int i = 0; i < 3; ++i) {
        gyro[i] = (le16(c + 12 + 2 * i) - f.gyroOrigin[i]) * f.gyroScale[i];
        acc[i] = (le16(c + 18 + 2 * i) - f.accOrigin[i]) * f.accScale[i];
    }
    fuse(f, acc, gyro, dt, 1.0f);
    std::memcpy(st.rot, f.q, sizeof(st.rot));
    // Quick moves, like the Joy-Cons' (swing.h expects a sample every 5 ms or so).
    for (int i = 0; i < 3; ++i) f.swingAcc[i] += acc[i] * dt, f.swingGyro[i] += (gyro[i] - f.bias[i]) * dt;
    f.swingTime += dt;
    if (f.swingTime >= 0.0045f) {
        for (int i = 0; i < 3; ++i) f.swingAcc[i] /= f.swingTime, f.swingGyro[i] /= f.swingTime;
        f.swing.update(f.swingAcc, f.swingGyro, f.q, f.swingTime);
        for (int i = 0; i < 3; ++i) f.swingAcc[i] = f.swingGyro[i] = 0;
        f.swingTime = 0;
        std::copy(f.swing.travel().begin(), f.swing.travel().end(), st.travel);
        std::copy(f.swing.velocity().begin(), f.swing.velocity().end(), st.vel);
        st.sampleTime = nowSeconds();
    }
}

// Sticks. A worn stick doesn't come back to the middle ("stick drift"): it rests a little
// off, and the game sees a small push all the time. So: learn where it rests (it sits
// perfectly still there for a while, which a thumb doesn't), measure from there, and
// ignore anything inside the dead zone (round, not per axis, so diagonals stay smooth).
void JoyCons::stick(StickCal& c, float x, float y, float dt, float out[2]) {
    const float dz = std::clamp(float(deadZone_), 0.0f, 0.6f);
    if (!c.init) {
        // Connected while resting (most likely): start from there if it's near the middle.
        if (std::hypot(x, y) < 0.4f) c.cx = x, c.cy = y;
        c.lx = x, c.ly = y;
        c.init = true;
    }
    const bool still = std::fabs(x - c.lx) < 0.02f && std::fabs(y - c.ly) < 0.02f;
    c.steady = still ? c.steady + dt : 0;
    c.lx = x, c.ly = y;
    // Sitting dead still (a thumb always wobbles) not far from the real middle: that's where
    // it rests now, so ease the middle onto it. Far out it's a push held, so leave it.
    if (c.steady > 1.5f && std::hypot(x, y) < 0.45f) {
        const float k = std::min(1.0f, dt / 0.5f);
        c.cx += (x - c.cx) * k;
        c.cy += (y - c.cy) * k;
    }
    const float dx = x - c.cx, dy = y - c.cy, r = std::hypot(dx, dy);
    if (r <= dz || r < 1e-6f) {
        out[0] = out[1] = 0;
        return;
    }
    // Room left toward the edge from where it rests (less on the side it drifts to), so a
    // full push still reads full.
    const float toward = (c.cx * dx + c.cy * dy) / r;
    const float m = std::min(1.0f, (r - dz) / std::max(0.1f, 1.0f - dz - toward)) / r;
    out[0] = std::clamp(dx * m, -1.0f, 1.0f);
    out[1] = std::clamp(dy * m, -1.0f, 1.0f);
}

// Share on either PS4 controller: swap which hand each one is (or move a lone one across).
void JoyCons::swapPs4Hands() {
    std::lock_guard<std::mutex> lock(devicesMutex_);
    Device* ps[2] = {};
    bool joyCon = false;
    for (Device* d : devices_) {
        if (!d->alive) continue;
        if (!d->ps4) joyCon = true;
        else ps[d->side & 1] = d;
    }
    if (joyCon) return;  // a Joy-Con holds the other hand
    std::lock_guard<std::mutex> lock2(mutex_);
    std::swap(states_[0], states_[1]);
    std::swap(fusion_[0], fusion_[1]);
    for (int h = 0; h < 2; ++h) {
        if (!ps[h]) continue;
        ps[h]->side = 1 - h;
        ps[h]->lightDirty = true;
        // Buttons are stored as that hand's Joy-Con bits: redo them for the new side.
        states_[1 - h].buttons = 0;
        fusion_[1 - h].lastPs4Buttons = 0;
    }
    for (int h = 0; h < 2; ++h) {
        states_[h].epoch++;  // recentre the moved hands
        if (!ps[1 - h]) states_[h].connected = false;
    }
}

void JoyCons::ps4Loop(Device* d) {
    auto readCalibration = [&] {
        // Reading this also switches a Bluetooth PS4 controller to its full reports
        // (with motion); until then it sends short ones without.
        std::vector<uint8_t> f(std::max<USHORT>(d->featureLen, 64), 0);
        f[0] = d->bluetooth ? 0x05 : 0x02;
        if (HidD_GetFeature(d->handle, f.data(), ULONG(d->featureLen ? d->featureLen : f.size())))
            setPs4Calibration(d->side, f.data(), f.size(), d->bluetooth || d->dongle);  // (SDL: the adapter uses the Bluetooth order)
    };
    auto sendLight = [&] {
        // Left hand green, right magenta: colours the webcam can follow (they stand out
        // from skin and rooms), so the camera can track where each controller is.
        const bool left = d->side == 0;
        const uint8_t r = left ? 0 : 255, g = left ? 255 : 0, bl = left ? 40 : 200;
        std::vector<uint8_t> o;
        if (d->bluetooth) {
            o.assign(78, 0);
            o[0] = 0x11;
            o[1] = 0xC0;  // HID data + CRC follow
            o[3] = 0x03;  // motors + light valid
            o[8] = r, o[9] = g, o[10] = bl;
            const uint8_t seed = 0xA2;
            uint32_t crc = crc32(0, &seed, 1);
            crc = crc32(crc, o.data(), 74);
            for (int i = 0; i < 4; ++i) o[74 + i] = uint8_t(crc >> (8 * i));
        } else {
            o.assign(32, 0);
            o[0] = 0x05;
            o[1] = 0x03;
            o[6] = r, o[7] = g, o[8] = bl;
        }
        if (d->outLen > o.size()) o.resize(d->outLen, 0);
        writeReport(d->handle, o);
    };
    readCalibration();
    std::vector<uint8_t> buf(std::max<USHORT>(d->inLen, 80));
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ULONGLONG lastFull = GetTickCount64(), lastReport = GetTickCount64();
    uint32_t prevButtons = 0;
    while (running_ && d->alive) {
        if (d->lightDirty.exchange(false)) sendLight();
        ResetEvent(ov.hEvent);
        DWORD got = 0;
        BOOL ok = ReadFile(d->handle, buf.data(), DWORD(buf.size()), nullptr, &ov);
        if (!ok && GetLastError() != ERROR_IO_PENDING) break;
        if (WaitForSingleObject(ov.hEvent, 200) != WAIT_OBJECT_0) {
            CancelIo(d->handle);
            GetOverlappedResult(d->handle, &ov, &got, TRUE);
        } else if (GetOverlappedResult(d->handle, &ov, &got, FALSE) && got) {
            lastReport = GetTickCount64();
            const bool full = d->bluetooth ? buf[0] == 0x11 : buf[0] == 0x01;
            if (full) {
                const int side = d->side;
                handlePs4Report(side, buf.data(), got, d->bluetooth);
                lastFull = lastReport;
                uint32_t now;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    now = fusion_[side].lastPs4Buttons;
                }
                const bool share = (now & kPs4Share) && !(prevButtons & kPs4Share);
                prevButtons = now;
                if (share) swapPs4Hands();
            }
        } else {
            break;
        }
        if (GetTickCount64() - lastReport > 4000) break;
        if (GetTickCount64() - lastFull > 1500) {  // short reports only: ask again
            readCalibration();
            d->lightDirty = true;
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
                if (lower.find(L"057e") == std::wstring::npos && lower.find(L"054c") == std::wstring::npos)
                    continue;  // not Nintendo's or Sony's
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
                bool ps4 = false;
                const bool gotAttr = HidD_GetAttributes(h, &attr);
                if (gotAttr && attr.VendorID == kNintendo)
                    side = attr.ProductID == kJoyConL ? 0 : attr.ProductID == kJoyConR ? 1 : -1;
                if (gotAttr && attr.VendorID == kSony &&
                    (attr.ProductID == kDs4A || attr.ProductID == kDs4B || attr.ProductID == kDs4Dongle)) {
                    ps4 = true;
                    side = 0;  // the first free hand: left, then right
                }
                if (side >= 0 && ps4 != (kind_ == kKindPs4)) side = -1;  // not the kind chosen
                bool taken = false;
                {
                    std::lock_guard<std::mutex> lock(devicesMutex_);
                    for (Device* d : devices_) taken |= d->side == side;
                    if (ps4 && taken) {
                        side = 1;
                        taken = false;
                        for (Device* d : devices_) taken |= d->side == side;
                    }
                }
                if (side < 0 || taken) {  // not a controller we know, or that hand is in use
                    CloseHandle(h);
                    continue;
                }
                auto* d = new Device();
                d->path = path;
                d->handle = h;
                d->side = side;
                d->ps4 = ps4;
                d->dongle = ps4 && attr.ProductID == kDs4Dongle;
                // Bluetooth HID devices carry the HID service's ID in their path.
                d->bluetooth = lower.find(L"00001124-0000-1000-8000-00805f9b34fb") != std::wstring::npos ||
                               lower.find(L"bthenum") != std::wstring::npos;
                PHIDP_PREPARSED_DATA pp = nullptr;
                if (HidD_GetPreparsedData(h, &pp)) {
                    HIDP_CAPS caps{};
                    if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
                        d->inLen = caps.InputReportByteLength;
                        d->outLen = caps.OutputReportByteLength;
                        d->featureLen = caps.FeatureReportByteLength;
                    }
                    HidD_FreePreparsedData(pp);
                }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    fusion_[side] = Fusion();
                    states_[side] = State();
                }
                std::lock_guard<std::mutex> lock(devicesMutex_);
                devices_.push_back(d);
                d->thread = std::thread(ps4 ? &JoyCons::ps4Loop : &JoyCons::readLoop, this, d);
            }
            SetupDiDestroyDeviceInfoList(set);
        }
        for (int i = 0; i < 20 && running_; ++i) Sleep(100);  // look again in 2 s
    }
}

void JoyCons::setKind(int kind) {
    kind = kind == kKindPs4 ? kKindPs4 : kKindJoyCon;
    if (kind_.exchange(kind) == kind) return;
    // Let go of the other kind; the scanner forgets them and looks for the new kind.
    std::lock_guard<std::mutex> lock(devicesMutex_);
    for (Device* d : devices_) d->alive = false;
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
