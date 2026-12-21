// Talks to a Quest headset over USB with Google's adb tool, to copy games the
// person owns from their headset into the Parallax library.
//
// Every function here blocks (they run adb), so call them from a worker thread.
#pragma once

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace quest {

struct Device {
    std::wstring serial;
    std::wstring state;  // "device", "unauthorized", "offline", ...
    std::wstring model;  // e.g. "Quest 3" (only when state == "device")
};

struct Package {
    std::wstring id;    // e.g. "com.example.mygame"
    std::wstring name;  // a readable name made from the id
};

// Progress: 0..1, or a negative number when unknown. Text says what is happening.
using Progress = std::function<void(float, const std::wstring&)>;

// Path to adb.exe if it is installed (Parallax's own copy, Android Studio's, or on PATH).
std::wstring findAdb();

// Where Parallax keeps its own copy of the tools.
std::wstring toolsFolder();

// Downloads Google's platform tools into toolsFolder(). Returns adb.exe's path, or "" and sets error.
std::wstring downloadTools(const Progress& progress, std::wstring& error);

std::vector<Device> listDevices(const std::wstring& adb, std::wstring& error);

// Apps the person installed (not Meta's system apps), sorted by name.
std::vector<Package> listPackages(const std::wstring& adb, const std::wstring& serial, std::wstring& error);

// Copies the app's APK (and its game data, if any) into the apps folder.
// Returns the library name it was saved as, or "" and sets error.
std::wstring importPackage(const std::wstring& adb, const std::wstring& serial, const Package& pkg,
                           const Progress& progress, std::wstring& error);

} // namespace quest
