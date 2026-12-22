// A small window for the Joy-Con settings you type in: auto-centre and laser angle, plus
// reversing turn / tilt / twist.
#pragma once

#include <windows.h>

struct JoySettings {
    float centerTime = 6;     // seconds to ease the average heading back to straight ahead; 0 = off
    float centerMax = 3;      // the fastest it eases back, degrees a second
    int laserAngle = 20;      // degrees the laser is lifted from the Joy-Con's top end
    float armDrop = 0.35f;    // arm lower offset, metres (hands reach lower)
    int deadZone = 20;        // stick dead zone, % of full tilt (stops stick drift)
    bool invTurn = false, invTilt = false, invTwist = false;
};

// Shows the window over `owner` and waits. Returns true (and fills `s`) on Save.
bool editJoySettings(HWND owner, JoySettings& s);
