// The app library: APK files the user has added, kept in %USERPROFILE%\Parallax\Apps.
#pragma once

#include <windows.h>
#include <string>
#include <vector>

struct ApkEntry {
    std::wstring name;        // file name without ".apk"
    std::wstring path;        // full path to the .apk
    unsigned long long bytes; // file size
};

namespace library {

// %USERPROFILE%\Parallax (created if missing).
std::wstring rootFolder();
// %USERPROFILE%\Parallax\Apps (created if missing).
std::wstring appsFolder();
// %USERPROFILE%\Parallax\settings.ini
std::wstring settingsFile();

// All .apk files in the apps folder, sorted by name.
std::vector<ApkEntry> scan();

// Copies an .apk into the apps folder. On failure returns false and sets `error`.
bool addApk(const std::wstring& source, std::wstring& error);

// Deletes the .apk from the apps folder, and its <name>_data folder if it has one.
bool removeApk(const ApkEntry& entry);

} // namespace library
