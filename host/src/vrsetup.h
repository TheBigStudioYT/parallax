// Installs Parallax's SteamVR driver (the virtual headset) and registers it with SteamVR.
#pragma once

#include <string>

namespace vrsetup {

// SteamVR's folder, or "" if SteamVR isn't installed.
std::wstring steamVrFolder();

// Where Parallax keeps the driver: %USERPROFILE%\Parallax\vr-driver\parallax
std::wstring driverFolder();

// True when the driver files are in place and registered with SteamVR.
bool isInstalled();

// True when the installed driver is the one built into this copy of Parallax.
bool isUpToDate();

// True while SteamVR is running (driver changes need a SteamVR restart).
bool steamVrRunning();

bool install(std::wstring& error);
bool uninstall(std::wstring& error);

} // namespace vrsetup
