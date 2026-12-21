// Runs APKs in Google's official Android Emulator, which Parallax downloads (with the
// person's consent) and keeps in %USERPROFILE%\Parallax\android-sdk.
//
// This is step 1 of running Quest apps: Android runs in the emulator's own window.
// VR apps still need Parallax's OpenXR layer (step 3) to show anything.
//
// Every function here blocks, so call them from a worker thread.
#pragma once

#include <windows.h>
#include <functional>
#include <string>

#include "apkinfo.h"
#include "library.h"

namespace droid {

// 0..1, or negative when unknown, plus what is happening.
using Progress = std::function<void(float, const std::wstring&)>;

std::wstring sdkFolder();

// True when the emulator, the Android system image and adb are all downloaded.
bool isSetUp();

// What a first-time setup will download, for the consent prompt. Sets error if the
// download list couldn't be fetched.
struct SetupPlan {
    std::wstring androidVersion;   // e.g. "Android 12L (API 32)"
    unsigned long long bytes = 0;  // total download size
};
bool planSetup(SetupPlan& plan, std::wstring& error);

// Downloads and unpacks everything and creates Parallax's virtual device.
bool setUp(const Progress& progress, std::wstring& error);

// Starts the emulator (if it isn't running) and waits until Android has booted.
bool start(const Progress& progress, std::wstring& error);
bool isRunning();
void stop();  // asks the emulator to shut down; returns at once

// Installs the APK (with its split APKs and game data from <name>_data, if any),
// skipping it when that exact file is already installed. Fills `info`.
bool installApp(const ApkEntry& app, ApkInfo& info, const Progress& progress, std::wstring& error);

// Opens an installed app.
bool launch(const ApkInfo& info, std::wstring& error);

} // namespace droid
