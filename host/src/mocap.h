// Webcam hand tracking ("webcam hands"): reads a webcam with Media Foundation and finds
// up to two hands with Google's MediaPipe Hands models (palm detector, then 21 hand
// joints), run by ONNX Runtime. onnxruntime.dll sits next to parallax-host.exe; the two
// models are embedded in the exe (assets/mocap/).
//
// Everything runs on one worker thread. VrControl reads the latest hands to move the
// virtual controllers; the launcher reads a small preview to show what the camera sees.
#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class Mocap {
public:
    struct Hand {
        bool seen = false;
        ULONGLONG time = 0;  // GetTickCount64() of the frame it was found in
        double at = 0;       // when that frame arrived (JoyCons::nowSeconds(): GetTickCount64
                             // moves in 16 ms steps, too coarse to glide between frames)
        // 21 joints (MediaPipe order: 0 wrist, 4 thumb tip, 8 index tip, ...). x and y
        // are 0..1 across the camera image (not mirrored); z is relative depth in the
        // same units as x.
        float pts[21][3] = {};
    };

    // A PS4 controller's light bar seen by the camera: left green, right magenta.
    struct Light {
        bool seen = false;
        ULONGLONG time = 0;
        double at = 0;
        float u = 0, v = 0;  // centre, 0..1 across the image (not mirrored)
        float size = 0;      // sqrt of its area, in units of the image height
    };

    ~Mocap() { stop(); }

    static std::vector<std::wstring> cameras();

    bool start(int camera);  // false if ONNX Runtime or the models can't be loaded
    void stop();
    bool running() const { return running_; }

    // Index 0 = your left hand, 1 = your right hand.
    void hands(Hand out[2]);
    void lights(Light out[2]);
    float aspect() const { return aspect_; }  // camera width / height
    float fps() const { return fps_; }
    // Some webcams send a mirrored picture, which swaps your hands. Flip turns it back
    // (check: in the preview your right hand should get the coral skeleton).
    void setFlip(bool f) { flip_ = f; }
    // Sharp mode: a short exposure, so fast hands blur less (needs good light). Takes
    // effect when the camera starts.
    void setSharp(bool s) { sharp_ = s; }
    std::wstring status();  // what it's doing, or why it stopped

    // A small copy of the latest camera image (BGRA, top-down, not mirrored).
    bool preview(std::vector<uint8_t>& bgra, int& w, int& h);

private:
    struct Frame {
        int w = 0, h = 0;
        std::vector<uint8_t> rgb;  // top-down
        double at = 0;             // when it arrived (seconds)
    };
    struct Track {
        float cx, cy, size, rot;  // the hand's crop in camera pixels
        float pts[21][3];         // camera pixels
        float right = 0.5f;       // smoothed "this is a right hand" score
        float presence = 0;
        bool fresh = true;           // just found by the palm detector
        float px = 0, py = 0;        // palm centre last frame (camera pixels)
        float vx = 0, vy = 0;        // its movement per frame, to predict the next crop
        int side = -1;               // whose hand: 0 left, 1 right, -1 not decided yet
    };

    void run(int camera);
    bool loadModels(std::wstring& error);
    void unloadModels();
    void process(const Frame& camera);
    const Frame& brighten(const Frame& f);  // f itself if it is bright enough
    void findLights(const Frame& f);
    void assignSides(const Frame& f);
    void setStatus(const std::wstring& s);

    std::atomic<bool> running_{false};
    std::thread thread_;

    std::mutex mutex_;  // guards the fields below
    Hand hands_[2];
    Light lights_[2];
    std::wstring status_;
    std::vector<uint8_t> preview_;
    int previewW_ = 0, previewH_ = 0;

    std::atomic<float> aspect_{4.0f / 3.0f}, fps_{0};
    std::atomic<bool> flip_{false}, sharp_{false};

    // Worker-thread only.
    std::vector<Track> tracks_;
    Frame bright_;
    int frameNo_ = 0;
    struct LastSeen { double at = -100; float x = 0, y = 0; } lastSeen_[2];  // per side (camera pixels)
    float doubt_ = 0;       // seconds the hands have looked swapped
    double lastFrame_ = 0;
    struct Ort;
    Ort* ort_ = nullptr;
};
