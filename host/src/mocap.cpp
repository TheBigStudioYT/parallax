#include "mocap.h"
#include "joycon.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <strmif.h>
#include <algorithm>
#include <cmath>
#include <cstring>

// MinGW's headers lack some of the MSVC annotations onnxruntime_c_api.h uses.
#ifndef _stdcall
#define _stdcall __stdcall
#endif
#ifndef _Frees_ptr_opt_
#define _Frees_ptr_opt_
#endif
#ifndef _Ret_maybenull_
#define _Ret_maybenull_
#endif
#ifndef _Check_return_
#define _Check_return_
#endif
#ifndef _Success_
#define _Success_(x)
#endif
#ifndef _Inout_updates_
#define _Inout_updates_(x)
#endif
#include "onnxruntime_c_api.h"
#include "resource_ids.h"

namespace {

constexpr float kPi = 3.14159265358979f;

template <class T>
void release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

float normAngle(float a) { return a - 2 * kPi * std::floor((a + kPi) / (2 * kPi)); }

// Bilinear sample of a rotated square (centre cx,cy, side `size`, turned by `rot`) of an
// RGB image into an out x out x 3 float image with values 0..1. Outside the image is black.
// Shrinking averages all the pixels it covers (skipping them kept a dark picture's noise).
void sampleCrop(const uint8_t* rgb, int w, int h, float cx, float cy, float size, float rot, int out, float* dst) {
    const float c = std::cos(rot), s = std::sin(rot);
    const int n = std::clamp(int(size / out + 0.5f), 1, 4);  // n x n samples a pixel
    const float weight = 1.0f / (255.0f * n * n);
    for (int j = 0; j < out; ++j)
        for (int i = 0; i < out; ++i) {
            float acc[3] = {0, 0, 0};
            for (int sub = 0; sub < n * n; ++sub) {
                const float lx = ((i + (sub % n + 0.5f) / n) / out - 0.5f) * size;
                const float ly = ((j + (sub / n + 0.5f) / n) / out - 0.5f) * size;
                const float x = cx + lx * c - ly * s - 0.5f, y = cy + lx * s + ly * c - 0.5f;
                const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
                const float fx = x - x0, fy = y - y0;
                const float wts[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
                const int xs[4] = {x0, x0 + 1, x0, x0 + 1}, ys[4] = {y0, y0, y0 + 1, y0 + 1};
                for (int k = 0; k < 4; ++k) {
                    if (xs[k] < 0 || xs[k] >= w || ys[k] < 0 || ys[k] >= h) continue;
                    const uint8_t* p = rgb + (size_t(ys[k]) * w + xs[k]) * 3;
                    for (int ch = 0; ch < 3; ++ch) acc[ch] += wts[k] * p[ch];
                }
            }
            float* d = dst + (size_t(j) * out + i) * 3;
            for (int ch = 0; ch < 3; ++ch) d[ch] = acc[ch] * weight;
        }
}

// The palm detector's 2016 anchors (MediaPipe SSD settings for the 192x192 model).
std::vector<float> palmAnchors() {
    std::vector<float> a;
    const int strides[2] = {8, 16}, per[2] = {2, 6};
    for (int l = 0; l < 2; ++l) {
        const int g = 192 / strides[l];
        for (int y = 0; y < g; ++y)
            for (int x = 0; x < g; ++x)
                for (int k = 0; k < per[l]; ++k) {
                    a.push_back((x + 0.5f) / g);
                    a.push_back((y + 0.5f) / g);
                }
    }
    return a;
}

bool resourceBytes(int id, const void*& data, DWORD& size) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!res) return false;
    HGLOBAL g = LoadResource(nullptr, res);
    size = SizeofResource(nullptr, res);
    data = g ? LockResource(g) : nullptr;
    return data && size;
}

std::wstring exeDir() {
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path, n);
    return s.substr(0, s.find_last_of(L"\\/") + 1);
}

uint8_t clamp8(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }

void yuvToRgb(int y, int u, int v, uint8_t* out) {
    const int c = y - 16, d = u - 128, e = v - 128;
    out[0] = clamp8((298 * c + 409 * e + 128) >> 8);
    out[1] = clamp8((298 * c - 100 * d - 208 * e + 128) >> 8);
    out[2] = clamp8((298 * c + 516 * d + 128) >> 8);
}

}  // namespace

// --- ONNX Runtime ------------------------------------------------------------------

struct Mocap::Ort {
    HMODULE dll = nullptr;
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSession* palm = nullptr;
    OrtSession* hand = nullptr;
    OrtMemoryInfo* mem = nullptr;
    std::vector<float> anchors = palmAnchors();

    bool ok(OrtStatus* st, std::wstring* error = nullptr) {
        if (!st) return true;
        if (error) {
            const char* m = api->GetErrorMessage(st);
            *error = L"ONNX Runtime: " + std::wstring(m, m + std::strlen(m));
        }
        api->ReleaseStatus(st);
        return false;
    }

    // Runs a model with one 1 x n x n x 3 input; copies each output into outs[i].
    bool run(OrtSession* s, std::vector<float>& input, int n, const char* const* outNames, size_t outCount,
             std::vector<float>* outs) {
        const int64_t shape[4] = {1, n, n, 3};
        OrtValue* in = nullptr;
        if (!ok(api->CreateTensorWithDataAsOrtValue(mem, input.data(), input.size() * sizeof(float), shape, 4,
                                                    ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in)))
            return false;
        const char* inName = "input_1";
        std::vector<OrtValue*> out(outCount, nullptr);
        const bool good = ok(api->Run(s, nullptr, &inName, &in, 1, outNames, outCount, out.data()));
        api->ReleaseValue(in);
        for (size_t i = 0; i < outCount; ++i) {
            if (good && out[i]) {
                float* p = nullptr;
                OrtTensorTypeAndShapeInfo* info = nullptr;
                size_t count = 0;
                if (ok(api->GetTensorMutableData(out[i], reinterpret_cast<void**>(&p))) &&
                    ok(api->GetTensorTypeAndShape(out[i], &info))) {
                    ok(api->GetTensorShapeElementCount(info, &count));
                    api->ReleaseTensorTypeAndShapeInfo(info);
                    outs[i].assign(p, p + count);
                }
            }
            if (out[i]) api->ReleaseValue(out[i]);
        }
        return good;
    }
};

bool Mocap::loadModels(std::wstring& error) {
    auto* o = new Ort();
    ort_ = o;
    // Load it by full path: Windows 11 has an older onnxruntime.dll of its own.
    const std::wstring path = exeDir() + L"onnxruntime.dll";
    o->dll = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!o->dll) {
        error = L"onnxruntime.dll is missing. Keep it in the same folder as parallax-host.exe (it comes in the zip).";
        return false;
    }
    using GetBase = const OrtApiBase*(ORT_API_CALL*)();
    auto getBase = reinterpret_cast<GetBase>(reinterpret_cast<void*>(GetProcAddress(o->dll, "OrtGetApiBase")));
    o->api = getBase ? getBase()->GetApi(ORT_API_VERSION) : nullptr;
    if (!o->api) {
        error = L"onnxruntime.dll is too old. Use the one that comes in Parallax's zip.";
        return false;
    }
    const OrtApi* api = o->api;
    if (!o->ok(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "parallax", &o->env), &error)) return false;
    if (!o->ok(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &o->mem), &error)) return false;
    OrtSessionOptions* opts = nullptr;
    if (!o->ok(api->CreateSessionOptions(&opts), &error)) return false;
    o->ok(api->SetIntraOpNumThreads(opts, 2));
    o->ok(api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL));
    const void* data;
    DWORD size;
    bool good = resourceBytes(IDR_MOCAP_PALM_MODEL, data, size) &&
                o->ok(api->CreateSessionFromArray(o->env, data, size, opts, &o->palm), &error) &&
                resourceBytes(IDR_MOCAP_HAND_MODEL, data, size) &&
                o->ok(api->CreateSessionFromArray(o->env, data, size, opts, &o->hand), &error);
    api->ReleaseSessionOptions(opts);
    if (!good && error.empty()) error = L"The hand models are missing from this build.";
    return good;
}

void Mocap::unloadModels() {
    Ort* o = ort_;
    ort_ = nullptr;
    if (!o) return;
    if (o->api) {
        if (o->palm) o->api->ReleaseSession(o->palm);
        if (o->hand) o->api->ReleaseSession(o->hand);
        if (o->mem) o->api->ReleaseMemoryInfo(o->mem);
        if (o->env) o->api->ReleaseEnv(o->env);
    }
    // The DLL stays loaded: ONNX Runtime's thread pools don't like being unloaded.
    delete o;
}

// --- hand tracking -------------------------------------------------------------------

// PS4 light bars: bright, strongly coloured spots, green (left) and magenta (right),
// colours that skin, walls and clothes rarely have that bright. Count matching pixels
// (every 2nd) in a coarse grid, take the busiest cell, and the centre of the matching
// pixels around it.
void Mocap::findLights(const Frame& f) {
    const int W = f.w, H = f.h;
    constexpr int kCell = 16;
    const int gw = (W + kCell - 1) / kCell, gh = (H + kCell - 1) / kCell;
    std::vector<uint16_t> grid[2];
    grid[0].assign(size_t(gw) * gh, 0);
    grid[1].assign(size_t(gw) * gh, 0);
    auto kind = [](const uint8_t* p) -> int {
        const int r = p[0], g = p[1], b = p[2];
        const int mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
        // Lit: bright (plants, clothes and posters are far dimmer than a light bar).
        if (mx < 165 || (mx - mn) * 100 < mx * 40) return -1;
        if (g == mx && g - std::max(r, b) > 70 && r < g * 3 / 4) return 0;              // green
        if (g == mn && r > 150 && b > 120 && r - g > 70 && b - g > 70 && std::abs(r - b) < 110) return 1;  // magenta
        return -1;
    };
    for (int y = 0; y < H; y += 2)
        for (int x = 0; x < W; x += 2) {
            const int k = kind(&f.rgb[(size_t(y) * W + x) * 3]);
            if (k >= 0) ++grid[k][size_t(y / kCell) * gw + x / kCell];
        }
    const ULONGLONG now = GetTickCount64();
    Light found[2];
    for (int k = 0; k < 2; ++k) {
        size_t best = 0;
        for (size_t i = 1; i < grid[k].size(); ++i)
            if (grid[k][i] > grid[k][best]) best = i;
        if (grid[k][best] < 4) continue;  // nothing (at least ~16 pixels)
        const int bx = int(best % gw), by = int(best / gw);
        double sx = 0, sy = 0, n = 0;
        for (int y = std::max(0, (by - 3) * kCell); y < std::min(H, (by + 4) * kCell); y += 2)
            for (int x = std::max(0, (bx - 3) * kCell); x < std::min(W, (bx + 4) * kCell); x += 2)
                if (kind(&f.rgb[(size_t(y) * W + x) * 3]) == k) sx += x, sy += y, n += 1;
        if (n < 4) continue;
        found[k].seen = true;
        found[k].time = now;
        found[k].at = f.at;
        found[k].u = float(sx / n) / W;
        found[k].v = float(sy / n) / H;
        found[k].size = float(std::sqrt(n * 4.0)) / H;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (int k = 0; k < 2; ++k)
        if (found[k].seen) lights_[k] = found[k];
        else if (now - lights_[k].time > 200) lights_[k].seen = false;
}

void Mocap::lights(Light out[2]) {
    std::lock_guard<std::mutex> lock(mutex_);
    out[0] = lights_[0];
    out[1] = lights_[1];
}

// The hand models hardly see anything in a dark picture (a dim room, or sharp mode's short
// exposure): stretch it so its brightest parts are bright, and average the noise that brings out.
const Mocap::Frame& Mocap::brighten(const Frame& f) {
    int counts[256] = {}, n = 0;
    for (size_t i = 0; i + 2 < f.rgb.size(); i += 3 * 7, ++n) ++counts[std::max(f.rgb[i], std::max(f.rgb[i + 1], f.rgb[i + 2]))];
    int top = 255;  // brighter than 95% of the picture (a lamp or window doesn't count)
    for (int above = 0; top > 1 && (above += counts[top]) < n / 20;) --top;
    const float gain = std::min(6.0f, 225.0f / float(top));
    if (gain < 1.2f) return f;
    bright_.w = f.w, bright_.h = f.h, bright_.at = f.at;
    bright_.rgb.resize(f.rgb.size());
    const int stride = f.w * 3;
    const bool smooth = gain > 1.8f;
    uint8_t out[256 * 4];  // by the sum of four pixels
    for (int i = 0; i < 256 * 4; ++i) out[i] = uint8_t(std::min(255.0f, float(i) / 4 * gain));
    for (int y = 0; y < f.h; ++y) {
        const uint8_t* a = &f.rgb[size_t(y) * stride];
        const uint8_t* b = y + 1 < f.h ? a + stride : a;
        uint8_t* d = &bright_.rgb[size_t(y) * stride];
        for (int x = 0; x < stride; ++x) {
            const int r = x + 3 < stride ? x + 3 : x;
            d[x] = out[smooth ? a[x] + a[r] + b[x] + b[r] : a[x] * 4];
        }
    }
    return bright_;
}

void Mocap::process(const Frame& camera) {
    findLights(camera);
    const Frame& f = brighten(camera);
    Ort& o = *ort_;
    const int W = f.w, H = f.h;
    ++frameNo_;

    // The 21 joints of each tracked hand, then next frame's crop from them.
    // A moving hand is looked for where it's heading, in a bigger crop when it's fast.
    auto refine = [&](const std::vector<Track>& in, std::vector<Track>& kept) {
        for (Track t : in) {
            float cx = t.cx, cy = t.cy, size = t.size;
            if (!t.fresh) {
                cx += t.vx, cy += t.vy;
                size *= 1.0f + std::min(0.4f, 1.5f * std::hypot(t.vx, t.vy) / std::max(1.0f, t.size));
            }
            t.cx = cx, t.cy = cy, t.size = size;
            std::vector<float> input(224 * 224 * 3);
            sampleCrop(f.rgb.data(), W, H, t.cx, t.cy, t.size, t.rot, 224, input.data());
            const char* names[3] = {"Identity", "Identity_1", "Identity_2"};
            std::vector<float> outs[3];
            if (!o.run(o.hand, input, 224, names, 3, outs) || outs[0].size() != 63 || outs[1].empty() || outs[2].empty())
                continue;
            t.presence = outs[1][0];
            if (t.presence < 0.5f) continue;  // lost it
            const float c = std::cos(t.rot), s = std::sin(t.rot);
            for (int k = 0; k < 21; ++k) {
                const float lx = (outs[0][k * 3] / 224 - 0.5f) * t.size, ly = (outs[0][k * 3 + 1] / 224 - 0.5f) * t.size;
                t.pts[k][0] = t.cx + lx * c - ly * s;
                t.pts[k][1] = t.cy + lx * s + ly * c;
                t.pts[k][2] = outs[0][k * 3 + 2] / 224 * t.size;
            }
            {
                float pcx = 0, pcy = 0;
                for (int k : {0, 5, 9, 13, 17}) pcx += t.pts[k][0] / 5, pcy += t.pts[k][1] / 5;
                if (!t.fresh) {
                    t.vx += (pcx - t.px - t.vx) * 0.6f;
                    t.vy += (pcy - t.py - t.vy) * 0.6f;
                }
                t.px = pcx, t.py = pcy;
                t.fresh = false;
            }
            // Right-hand score: on an ordinary (not mirrored) camera image, high = right hand.
            t.right += (outs[2][0] - t.right) * 0.3f;

            static const int idx[12] = {0, 1, 2, 3, 5, 6, 9, 10, 13, 14, 17, 18};
            const float r = normAngle(kPi / 2 - std::atan2(-(t.pts[9][1] - t.pts[0][1]), t.pts[9][0] - t.pts[0][0]));
            const float rc = std::cos(r), rs = std::sin(r);
            float mn[2] = {1e9f, 1e9f}, mx[2] = {-1e9f, -1e9f};
            for (int k : idx) {  // the joints' box, in the hand's own (turned) frame
                const float qx = t.pts[k][0] * rc + t.pts[k][1] * rs, qy = -t.pts[k][0] * rs + t.pts[k][1] * rc;
                mn[0] = std::min(mn[0], qx), mx[0] = std::max(mx[0], qx);
                mn[1] = std::min(mn[1], qy), mx[1] = std::max(mx[1], qy);
            }
            const float mx0 = (mn[0] + mx[0]) / 2, my0 = (mn[1] + mx[1]) / 2, bw = mx[0] - mn[0], bh = mx[1] - mn[1];
            t.rot = r;
            t.cx = mx0 * rc - my0 * rs + 0.1f * bh * rs;
            t.cy = mx0 * rs + my0 * rc - 0.1f * bh * rc;
            t.size = std::max(bw, bh) * 2.0f;
            if (t.size < 16) continue;
            bool dup = false;  // two crops sliding onto the same hand
            for (const Track& k : kept) dup |= std::hypot(t.cx - k.cx, t.cy - k.cy) < 0.3f * std::max(t.size, k.size);
            if (!dup) kept.push_back(t);
        }
    };
    std::vector<Track> kept;
    refine(tracks_, kept);
    const bool lost = kept.size() < tracks_.size();
    tracks_ = kept;

    // Look for new hands when fewer than two are tracked: every frame with none or when a
    // hand was just lost (a fast move), every other frame with one. New hands get their
    // joints in this same frame.
    std::vector<Track> newTracks;
    if (tracks_.size() < 2 && (tracks_.empty() || lost || frameNo_ % 2 == 0)) {
        const float side = float(std::max(W, H));
        std::vector<float> input(192 * 192 * 3);
        sampleCrop(f.rgb.data(), W, H, W / 2.0f, H / 2.0f, side, 0, 192, input.data());
        const char* names[2] = {"Identity", "Identity_1"};
        std::vector<float> outs[2];
        if (o.run(o.palm, input, 192, names, 2, outs) && outs[0].size() == 2016 * 18 && outs[1].size() == 2016) {
            struct Det { float score, cx, cy, w, h, kp[7][2]; };
            std::vector<Det> found;
            std::vector<int> order;
            for (int i = 0; i < 2016; ++i)
                if (outs[1][i] > 0.0f) order.push_back(i);  // sigmoid > 0.5
            std::sort(order.begin(), order.end(), [&](int a, int b) { return outs[1][a] > outs[1][b]; });
            for (int i : order) {
                const float* r = &outs[0][size_t(i) * 18];
                const float ax = o.anchors[i * 2], ay = o.anchors[i * 2 + 1];
                auto toPx = [&](float x, float y, float& px, float& py) {
                    px = (x - 0.5f) * side + W / 2.0f;
                    py = (y - 0.5f) * side + H / 2.0f;
                };
                Det d;
                d.score = outs[1][i];
                toPx(r[0] / 192 + ax, r[1] / 192 + ay, d.cx, d.cy);
                d.w = r[2] / 192 * side;
                d.h = r[3] / 192 * side;
                for (int k = 0; k < 7; ++k) toPx(r[4 + 2 * k] / 192 + ax, r[5 + 2 * k] / 192 + ay, d.kp[k][0], d.kp[k][1]);
                bool dup = false;
                for (const Det& e : found) dup |= std::hypot(d.cx - e.cx, d.cy - e.cy) < 0.5f * e.w;
                for (const Track& t : tracks_) dup |= std::hypot(d.cx - t.cx, d.cy - t.cy) < 0.35f * t.size;
                if (!dup) found.push_back(d);
                if (found.size() + tracks_.size() >= 2) break;
            }
            for (const Det& d : found) {
                // The hand's crop: centred past the palm toward the fingers, turned so
                // the fingers point up.
                Track t{};
                t.rot = normAngle(kPi / 2 - std::atan2(-(d.kp[2][1] - d.kp[0][1]), d.kp[2][0] - d.kp[0][0]));
                t.cx = d.cx + 0.5f * d.h * std::sin(t.rot);
                t.cy = d.cy - 0.5f * d.h * std::cos(t.rot);
                t.size = std::max(d.w, d.h) * 2.6f;
                newTracks.push_back(t);
            }
        }
    }
    refine(newTracks, tracks_);

    assignSides(f);
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < tracks_.size(); ++i) {
        Hand& h = hands_[tracks_[i].side];
        h.seen = true;
        h.time = now;
        h.at = f.at;
        for (int k = 0; k < 21; ++k) {
            h.pts[k][0] = tracks_[i].pts[k][0] / W;
            h.pts[k][1] = tracks_[i].pts[k][1] / H;
            h.pts[k][2] = tracks_[i].pts[k][2] / W;
        }
    }
    for (int s = 0; s < 2; ++s)
        if (hands_[s].seen && now - hands_[s].time > 300) hands_[s].seen = false;
}

// Decides which hand is whose, once, when a hand is found; after that it keeps its side. (A
// fist round a controller looks much the same left or right, so asking the picture again
// every frame made the two hands swap places.) Only if the hands look swapped for most of a
// second does it change its mind.
void Mocap::assignSides(const Frame& f) {
    const float dt = std::clamp(float(f.at - lastFrame_), 0.0f, 0.1f);
    lastFrame_ = f.at;
    // How much a track looks like the right hand, -1.5..1.5: its shape, and its place (the
    // camera faces you, so your right hand is on the left of its picture).
    auto shape = [](const Track& t) { return 2.0f * t.right - 1.0f; };
    auto place = [&](const Track& t) { return std::clamp(1.0f - 2.0f * t.px / f.w, -1.0f, 1.0f); };

    if (tracks_.size() == 2) {
        Track &a = tracks_[0], &b = tracks_[1];
        // Which of the two is further to your right; two hands next to each other say little.
        const float order = std::clamp((b.px - a.px) / (0.25f * f.w), -1.0f, 1.0f);
        const float aRight = order + 0.35f * (shape(a) - shape(b));
        if (a.side < 0 && b.side < 0) a.side = aRight > 0 ? 1 : 0, b.side = 1 - a.side;
        else if (a.side < 0) a.side = 1 - b.side;
        else if (b.side < 0 || a.side == b.side) b.side = 1 - a.side;
        const bool swapped = (a.side == 1 ? aRight : -aRight) < -0.4f;
        doubt_ = swapped ? doubt_ + dt : std::max(0.0f, doubt_ - 2 * dt);
        if (doubt_ > 0.7f) std::swap(a.side, b.side), doubt_ = 0;
    } else if (tracks_.size() == 1) {
        Track& t = tracks_[0];
        const float right = 0.6f * shape(t) + place(t);
        if (t.side < 0) {
            // Back after a blurred moment: whichever hand was last seen near here.
            const float near_ = 0.3f * f.h;
            float d[2];
            for (int s = 0; s < 2; ++s)
                d[s] = f.at - lastSeen_[s].at < 1.0 ? std::hypot(t.px - lastSeen_[s].x, t.py - lastSeen_[s].y) : 1e9f;
            const int closer = d[1] < d[0] ? 1 : 0;
            t.side = d[closer] < near_ && d[closer] < 0.6f * d[1 - closer] ? closer : right > 0 ? 1 : 0;
        }
        const bool wrong = (t.side == 1 ? right : -right) < -0.7f;
        doubt_ = wrong ? doubt_ + dt : std::max(0.0f, doubt_ - 2 * dt);
        if (doubt_ > 0.7f) t.side = 1 - t.side, doubt_ = 0;
    } else {
        doubt_ = 0;
    }
    for (const Track& t : tracks_) lastSeen_[t.side] = {f.at, t.px, t.py};
}

// --- the camera ----------------------------------------------------------------------

std::vector<std::wstring> Mocap::cameras() {
    std::vector<std::wstring> names;
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return names;
    IMFAttributes* attr = nullptr;
    IMFActivate** devs = nullptr;
    UINT32 n = 0;
    if (SUCCEEDED(MFCreateAttributes(&attr, 1)) &&
        SUCCEEDED(attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) &&
        SUCCEEDED(MFEnumDeviceSources(attr, &devs, &n))) {
        for (UINT32 i = 0; i < n; ++i) {
            wchar_t* name = nullptr;
            UINT32 len = 0;
            if (SUCCEEDED(devs[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len))) {
                names.emplace_back(name, len);
                CoTaskMemFree(name);
            } else {
                names.push_back(L"Camera " + std::to_wstring(i + 1));
            }
            devs[i]->Release();
        }
        CoTaskMemFree(devs);
    }
    release(attr);
    MFShutdown();
    return names;
}

bool Mocap::start(int camera) {
    stop();
    std::wstring error;
    if (!loadModels(error)) {
        unloadModels();
        setStatus(error);
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        hands_[0] = hands_[1] = Hand();
        lights_[0] = lights_[1] = Light();
        preview_.clear();
    }
    tracks_.clear();
    fps_ = 0;
    setStatus(L"Starting the camera...");
    running_ = true;
    thread_ = std::thread(&Mocap::run, this, camera);
    return true;
}

void Mocap::stop() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    unloadModels();
    std::lock_guard<std::mutex> lock(mutex_);
    hands_[0] = hands_[1] = Hand();
}

void Mocap::setStatus(const std::wstring& s) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_ = s;
}

std::wstring Mocap::status() {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void Mocap::hands(Hand out[2]) {
    std::lock_guard<std::mutex> lock(mutex_);
    out[0] = hands_[0];
    out[1] = hands_[1];
}

bool Mocap::preview(std::vector<uint8_t>& bgra, int& w, int& h) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (preview_.empty()) return false;
    bgra = preview_;
    w = previewW_;
    h = previewH_;
    return true;
}

void Mocap::run(int camera) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    IMFAttributes* attr = nullptr;
    IMFActivate** devs = nullptr;
    UINT32 n = 0;
    IMFMediaSource* source = nullptr;
    IMFSourceReader* reader = nullptr;
    std::wstring failure;

    MFCreateAttributes(&attr, 1);
    attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(MFEnumDeviceSources(attr, &devs, &n)) || n == 0) {
        failure = L"No webcam found.";
    } else {
        const UINT32 pick = UINT32(camera) < n ? UINT32(camera) : 0;
        if (FAILED(devs[pick]->ActivateObject(IID_PPV_ARGS(&source))))
            failure = L"Couldn't open the webcam. Is another app using it? Also check Settings > Privacy > Camera.";
        for (UINT32 i = 0; i < n; ++i) devs[i]->Release();
        CoTaskMemFree(devs);
    }
    release(attr);

    // Read it as RGB (Windows converts for us), near 640x480 for speed.
    int W = 0, H = 0;
    LONG stride = 0;
    bool sharpSet = false;
    GUID subtype = GUID_NULL;
    if (failure.empty()) {
        MFCreateAttributes(&attr, 2);
        attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        attr->SetUINT32(MF_LOW_LATENCY, TRUE);
        if (FAILED(MFCreateSourceReaderFromMediaSource(source, attr, &reader))) failure = L"Couldn't read the webcam.";
        release(attr);
    }
    if (failure.empty()) {
        IMFMediaType* best = nullptr;
        int bestScore = 1 << 30;
        for (DWORD i = 0;; ++i) {
            IMFMediaType* t = nullptr;
            if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &t))) break;
            UINT32 w = 0, h = 0, num = 0, den = 1;
            MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &w, &h);
            MFGetAttributeRatio(t, MF_MT_FRAME_RATE, &num, &den);
            const int fps = den ? int(num / den) : 0;
            const int score = std::abs(int(w) - 640) + std::abs(int(h) - 480) + (fps < 25 ? 2000 : 0) + (fps > 31 ? 50 : 0);
            if (w && h && score < bestScore) {
                bestScore = score;
                release(best);
                best = t;
            } else {
                t->Release();
            }
        }
        if (best) reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, best);
        release(best);
        const GUID wanted[3] = {MFVideoFormat_RGB32, MFVideoFormat_NV12, MFVideoFormat_YUY2};
        for (const GUID& g : wanted) {
            IMFMediaType* t = nullptr;
            MFCreateMediaType(&t);
            t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            t->SetGUID(MF_MT_SUBTYPE, g);
            const bool okType = SUCCEEDED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, t));
            t->Release();
            if (okType) break;
        }
        IMFMediaType* cur = nullptr;
        if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur))) {
            UINT32 w = 0, h = 0;
            MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h);
            W = int(w), H = int(h);
            cur->GetGUID(MF_MT_SUBTYPE, &subtype);
            UINT32 st = 0;
            if (SUCCEEDED(cur->GetUINT32(MF_MT_DEFAULT_STRIDE, &st))) stride = LONG(int32_t(st));
            cur->Release();
        }
        if (W <= 0 || H <= 0 ||
            (subtype != MFVideoFormat_RGB32 && subtype != MFVideoFormat_NV12 && subtype != MFVideoFormat_YUY2))
            failure = L"This webcam's picture format isn't supported.";
        if (!stride) stride = subtype == MFVideoFormat_RGB32 ? W * 4 : subtype == MFVideoFormat_YUY2 ? W * 2 : W;
    }

    if (!failure.empty()) {
        setStatus(failure);
        running_ = false;
    } else {
        aspect_ = float(W) / float(H);
        if (sharp_) {
            // A short exposure: 2^-8 s, or the shortest the camera allows if that's longer.
            IAMCameraControl* cc = nullptr;
            if (SUCCEEDED(source->QueryInterface(IID_IAMCameraControl, reinterpret_cast<void**>(&cc)))) {
                long mn = 0, mx = 0, step = 0, def = 0, flags = 0;
                if (SUCCEEDED(cc->GetRange(CameraControl_Exposure, &mn, &mx, &step, &def, &flags)))
                    sharpSet = SUCCEEDED(cc->Set(CameraControl_Exposure, std::clamp(-8L, mn, mx), CameraControl_Flags_Manual));
                cc->Release();
            }
        }
        setStatus(L"Looking for your hands...");
    }

    Frame frame;
    frame.w = W;
    frame.h = H;
    frame.rgb.resize(size_t(W) * H * 3);
    ULONGLONG fpsStart = GetTickCount64();
    int fpsFrames = 0;
    int failures = 0;
    while (running_) {
        DWORD streamIndex = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample* sample = nullptr;
        HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &streamIndex, &flags, &ts, &sample);
        if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
            if (++failures > 20) {
                setStatus(L"The webcam stopped sending pictures.");
                break;
            }
            Sleep(50);
            continue;
        }
        if (!sample) continue;
        failures = 0;
        frame.at = JoyCons::nowSeconds();

        IMFMediaBuffer* buf = nullptr;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf))) {
            BYTE* base = nullptr;
            LONG pitch = stride;
            IMF2DBuffer* b2 = nullptr;
            bool locked2d = false;
            if (SUCCEEDED(buf->QueryInterface(IID_PPV_ARGS(&b2))) && SUCCEEDED(b2->Lock2D(&base, &pitch))) {
                locked2d = true;
            } else {
                DWORD maxLen = 0, len = 0;
                if (FAILED(buf->Lock(&base, &maxLen, &len))) base = nullptr;
                else if (pitch < 0) base += size_t(-pitch) * (H - 1);  // bottom-up: start at the top row
            }
            if (base) {
                uint8_t* dst = frame.rgb.data();
                const bool flip = flip_;
                for (int y = 0; y < H; ++y) {
                    const BYTE* row = base + ptrdiff_t(y) * pitch;
                    uint8_t* d = dst + size_t(y) * W * 3;
                    if (subtype == MFVideoFormat_RGB32) {
                        for (int x = 0; x < W; ++x) {
                            d[x * 3] = row[x * 4 + 2];
                            d[x * 3 + 1] = row[x * 4 + 1];
                            d[x * 3 + 2] = row[x * 4];
                        }
                    } else if (subtype == MFVideoFormat_YUY2) {
                        for (int x = 0; x + 1 < W; x += 2) {
                            const BYTE* p = row + x * 2;
                            yuvToRgb(p[0], p[1], p[3], d + x * 3);
                            yuvToRgb(p[2], p[1], p[3], d + x * 3 + 3);
                        }
                    } else {  // NV12: Y plane, then interleaved UV at half size
                        const BYTE* uv = base + ptrdiff_t(H) * pitch + ptrdiff_t(y / 2) * pitch;
                        for (int x = 0; x < W; ++x) yuvToRgb(row[x], uv[x & ~1], uv[(x & ~1) + 1], d + x * 3);
                    }
                    if (flip)  // mirror the row back
                        for (int a = 0, b = W - 1; a < b; ++a, --b)
                            for (int ch = 0; ch < 3; ++ch) std::swap(d[a * 3 + ch], d[b * 3 + ch]);
                }
            }
            if (locked2d) b2->Unlock2D();
            else if (base) buf->Unlock();
            release(b2);
            release(buf);

            if (base) {
                process(frame);

                // A small preview for the launcher.
                const int pw = 256, ph = std::max(1, int(256.0f * H / W));
                std::vector<uint8_t> small(size_t(pw) * ph * 4);
                for (int y = 0; y < ph; ++y)
                    for (int x = 0; x < pw; ++x) {
                        const uint8_t* s = &frame.rgb[(size_t(y * H / ph) * W + size_t(x * W / pw)) * 3];
                        uint8_t* d = &small[(size_t(y) * pw + x) * 4];
                        d[0] = s[2], d[1] = s[1], d[2] = s[0], d[3] = 255;
                    }
                Hand hs[2];
                hands(hs);
                std::lock_guard<std::mutex> lock(mutex_);
                preview_.swap(small);
                previewW_ = pw;
                previewH_ = ph;
                status_ = !hs[0].seen && !hs[1].seen ? L"Looking for your hands. Hold them up in front of the camera."
                          : hs[0].seen && hs[1].seen ? L"Tracking both hands."
                          : hs[0].seen              ? L"Tracking your left hand."
                                                    : L"Tracking your right hand.";
                if (sharp_ && !sharpSet) status_ += L" This camera doesn't allow sharp mode.";
            }
            ++fpsFrames;
            const ULONGLONG now = GetTickCount64();
            if (now - fpsStart >= 1000) {
                fps_ = fpsFrames * 1000.0f / float(now - fpsStart);
                fpsFrames = 0;
                fpsStart = now;
            }
        }
        sample->Release();
    }
    running_ = false;
    if (sharpSet) {  // give the camera its automatic exposure back for other apps
        IAMCameraControl* cc = nullptr;
        if (SUCCEEDED(source->QueryInterface(IID_IAMCameraControl, reinterpret_cast<void**>(&cc)))) {
            long v = 0, flags = 0;
            if (SUCCEEDED(cc->Get(CameraControl_Exposure, &v, &flags))) cc->Set(CameraControl_Exposure, v, CameraControl_Flags_Auto);
            cc->Release();
        }
    }
    release(reader);
    if (source) source->Shutdown();
    release(source);
    MFShutdown();
    CoUninitialize();
}
