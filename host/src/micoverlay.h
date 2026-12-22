// A little always-on-top box in the corner of the screen while you play: a mic button
// (mutes / unmutes Windows' default microphone, which games' voice chat uses) and a
// speaker with a meter of how loud your mic is: what the other players hear.
// Ctrl+M toggles the mic from anywhere.
#pragma once

#include <windows.h>

struct IMMDeviceEnumerator;
struct IAudioEndpointVolume;
struct IAudioMeterInformation;

class MicOverlay {
public:
    ~MicOverlay() { destroy(); }
    void show(bool on);  // creates the window the first time
    bool visible() const { return hwnd_ && IsWindowVisible(hwnd_); }
    void toggleMute();
    bool muted();

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    void destroy();
    bool device();  // (re)opens the default microphone
    void release();
    void paint(HDC dc);
    void place();

    HWND hwnd_ = nullptr;
    IMMDeviceEnumerator* enumerator_ = nullptr;
    IAudioEndpointVolume* volume_ = nullptr;
    IAudioMeterInformation* meter_ = nullptr;
    ULONGLONG lastOpen_ = 0;
    float level_ = 0;   // smoothed 0..1
    bool muted_ = false;
    bool haveMic_ = false;
    int dpi_ = 96;
};
