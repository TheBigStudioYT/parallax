#include "vrsetup.h"

#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <vector>

#include "library.h"
#include "proc.h"
#include "resource_ids.h"

namespace fs = std::filesystem;

namespace vrsetup {
namespace {

using namespace sys;

// %LOCALAPPDATA%\openvr\openvrpaths.vrpath is the JSON file SteamVR (and vrpathreg)
// use to find the runtime and extra drivers.
std::wstring vrpathFile() { return env(L"LOCALAPPDATA") + L"\\openvr\\openvrpaths.vrpath"; }

std::wstring readUtf8(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return {};
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    return widen(s);
}

// The strings in one JSON array, e.g. "runtime": ["C:\\...\\SteamVR"]. Enough for this file.
std::vector<std::wstring> jsonArray(const std::wstring& json, const std::wstring& key) {
    std::vector<std::wstring> out;
    size_t k = json.find(L"\"" + key + L"\"");
    if (k == std::wstring::npos) return out;
    size_t open = json.find(L'[', k), close = json.find(L']', k);
    if (open == std::wstring::npos || close == std::wstring::npos || close < open) return out;
    size_t p = open;
    while (true) {
        size_t a = json.find(L'"', p + 1);
        if (a == std::wstring::npos || a > close) break;
        std::wstring value;
        size_t i = a + 1;
        for (; i < close && json[i] != L'"'; ++i) {
            if (json[i] == L'\\' && i + 1 < close) ++i;  // \\ -> \ (paths only use this escape)
            value += json[i];
        }
        out.push_back(value);
        p = i;
    }
    return out;
}

std::wstring normalize(std::wstring p) {
    std::replace(p.begin(), p.end(), L'/', L'\\');
    while (!p.empty() && p.back() == L'\\') p.pop_back();
    for (auto& c : p) c = wchar_t(std::towlower(c));
    return p;
}

std::wstring vrpathreg() { return steamVrFolder() + L"\\bin\\win64\\vrpathreg.exe"; }

bool resourceBytes(int id, const void** bytes, DWORD* size) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));  // RT_RCDATA
    HGLOBAL data = res ? LoadResource(nullptr, res) : nullptr;
    *size = res ? SizeofResource(nullptr, res) : 0;
    *bytes = data ? LockResource(data) : nullptr;
    return *bytes != nullptr;
}

bool writeResource(int id, const std::wstring& path) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));  // RT_RCDATA
    if (!res) return false;
    HGLOBAL data = LoadResource(nullptr, res);
    DWORD size = SizeofResource(nullptr, res);
    const void* bytes = data ? LockResource(data) : nullptr;
    if (!bytes) return false;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(bytes, 1, size, f) == size;
    fclose(f);
    return ok;
}

} // namespace

std::wstring steamVrFolder() {
    for (const auto& runtime : jsonArray(readUtf8(vrpathFile()), L"runtime"))
        if (fileExists(runtime + L"\\bin\\win64\\vrpathreg.exe")) return runtime;
    // Not run yet: try Steam's default library.
    wchar_t steam[MAX_PATH] = {};
    DWORD size = sizeof(steam);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, steam,
                     &size) == ERROR_SUCCESS) {
        std::wstring folder = std::wstring(steam) + L"\\steamapps\\common\\SteamVR";
        std::replace(folder.begin(), folder.end(), L'/', L'\\');
        if (fileExists(folder + L"\\bin\\win64\\vrpathreg.exe")) return folder;
    }
    return {};
}

std::wstring driverFolder() { return library::rootFolder() + L"\\vr-driver\\parallax"; }

bool isInstalled() {
    if (!fileExists(driverFolder() + L"\\bin\\win64\\driver_parallax.dll")) return false;
    const std::wstring mine = normalize(driverFolder());
    for (const auto& d : jsonArray(readUtf8(vrpathFile()), L"external_drivers"))
        if (normalize(d) == mine) return true;
    return false;
}

bool isUpToDate() {
    // Compare the installed DLL with ours, re-reading it only when the file changes.
    static FILETIME seenTime{};
    static ULONGLONG seenSize = ~0ull;
    static bool same = false;
    const std::wstring path = driverFolder() + L"\\bin\\win64\\driver_parallax.dll";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return false;
    const ULONGLONG size = (ULONGLONG(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (size == seenSize && CompareFileTime(&info.ftLastWriteTime, &seenTime) == 0) return same;
    seenSize = size;
    seenTime = info.ftLastWriteTime;
    same = false;
    const void* bytes = nullptr;
    DWORD ourSize = 0;
    if (!resourceBytes(IDR_VR_DRIVER_DLL, &bytes, &ourSize) || ourSize != size) return same;
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return same;
    std::vector<char> data(ourSize);
    same = fread(data.data(), 1, ourSize, f) == ourSize && std::memcmp(data.data(), bytes, ourSize) == 0;
    fclose(f);
    return same;
}

bool steamVrRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e = {};
    e.dwSize = sizeof(e);
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &e); ok && !found; ok = Process32NextW(snap, &e))
        found = _wcsicmp(e.szExeFile, L"vrserver.exe") == 0;
    CloseHandle(snap);
    return found;
}

bool install(std::wstring& error) {
    if (steamVrFolder().empty()) {
        error = L"SteamVR isn't installed. Install it from Steam (it's free), run it once, then try again.";
        return false;
    }
    const std::wstring root = driverFolder();
    std::error_code ec;
    fs::create_directories(root + L"\\bin\\win64", ec);
    fs::create_directories(root + L"\\resources\\settings", ec);
    if (!writeResource(IDR_VR_DRIVER_DLL, root + L"\\bin\\win64\\driver_parallax.dll") ||
        !writeResource(IDR_VR_DRIVER_MANIFEST, root + L"\\driver.vrdrivermanifest") ||
        !writeResource(IDR_VR_DRIVER_SETTINGS, root + L"\\resources\\settings\\default.vrsettings")) {
        error = steamVrRunning() ? L"Couldn't update the driver while SteamVR is running. Close SteamVR and try again."
                                 : L"Couldn't write the driver files.";
        return false;
    }
    std::wstring out;
    DWORD code = 1;
    run(quote(vrpathreg()) + L" adddriver " + quote(root), out, 30000, nullptr, &code);
    if (!isInstalled()) {
        error = L"SteamVR didn't accept the driver:\n" + trim(out);
        return false;
    }
    return true;
}

bool uninstall(std::wstring& error) {
    if (!steamVrFolder().empty()) {
        std::wstring out;
        run(quote(vrpathreg()) + L" removedriver " + quote(driverFolder()), out, 30000);
    }
    std::error_code ec;
    fs::remove_all(driverFolder(), ec);
    if (isInstalled()) {
        error = L"Couldn't remove the driver. Close SteamVR and try again.";
        return false;
    }
    return true;
}

} // namespace vrsetup
