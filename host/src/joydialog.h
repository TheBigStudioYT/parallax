// A small window for the Joy-Con settings you type in: auto-centre and laser angle, plus
// reversing turn / tilt / twist.
#pragma once

#include <windows.h>

struct JoySettings {
    float centerTime = 25;    // seconds to ease back to straight ahead; 0 = off
    float centerMax = 10;     // the fastest it eases back, degrees a second
    int laserAngle = 20;      // degrees the laser is lifted from the Joy-Con's top end
    bool invTurn = false, invTilt = false, invTwist = false;
};

// Shows the window over `owner` and waits. Returns true (and fills `s`) on Save.
bool editJoySettings(HWND owner, JoySettings& s);
