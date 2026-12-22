// Helpers for "Launch & set up", Restart and Update.
#pragma once

#include <string>
#include <vector>

namespace quick {

// A Bluetooth device that looks like a game controller (paired in Windows, or connected).
struct BtController {
    std::wstring name;
    bool connected = false;
    int kind = -1;  // 0 = Joy-Con, 1 = PS4 controller, -1 = some other controller
};
std::vector<BtController> bluetoothControllers();

// Starts SteamVR through Steam (does nothing if it's already running).
void launchSteamVr();

// Starts this program again (after this copy has closed) and asks this window to close.
bool restart(void* hwnd);

// Looks in the Downloads folder for the newest Parallax zip (or parallax-host.exe).
struct Update {
    std::wstring path;     // the zip / exe found
    std::wstring version;  // e.g. "v0.8.9", or "" if it can't be told
    bool newer = false;    // newer than this copy
};
bool findUpdate(Update& out, const wchar_t* currentVersion, std::wstring& error);
// Puts the update in place of this copy (the running exe is moved aside), then restarts.
bool installUpdate(const Update& u, void* hwnd, std::wstring& error);
// Removes what an earlier update moved aside (call at start).
void cleanUpOldCopies();

// "v0.8.9" -> comparable number; 0 if it isn't a version.
long versionNumber(const std::wstring& v);

}  // namespace quick
