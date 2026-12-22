// A small window for the motion controller settings you type in.
#pragma once

#include <windows.h>

struct JoySettings {
    int laserAngle = 20;      // degrees the laser is lifted from the PS4 controller's front edge
    float armDrop = 0.35f;    // arm lower offset, metres (hands reach lower)
    int deadZone = 20;        // stick dead zone, % of full tilt (stops stick drift)
};

// Shows the window over `owner` and waits. Returns true (and fills `s`) on Save.
bool editJoySettings(HWND owner, JoySettings& s);
