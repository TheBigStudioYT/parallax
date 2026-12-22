#include "quickstart.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <bluetoothapis.h>

#include <algorithm>
#include <cwctype>

#include "vrsetup.h"
#include "zipread.h"

namespace quick {

namespace {

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = towlower(c);
    return s;
}

std::wstring exePath() {
    wchar_t p[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, p, DWORD(std::size(p)));
    return std::wstring(p, n);
}

std::wstring folderOf(const std::wstring& p) { return p.substr(0, p.find_last_of(L"\\/") + 1); }

bool writeFile(const std::wstring& path, const std::vector<uint8_t>& data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD done = 0;
    const BOOL ok = WriteFile(h, data.data(), DWORD(data.size()), &done, nullptr) && done == data.size();
    CloseHandle(h);
    return ok;
}

bool readFile(const std::wstring& path, std::vector<uint8_t>& data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    data.resize(size_t(size.QuadPart));
    DWORD got = 0;
    const BOOL ok = data.empty() || (ReadFile(h, data.data(), DWORD(data.size()), &got, nullptr) && got == data.size());
    CloseHandle(h);
    return ok;
}

// The version a Parallax exe carries: its "PARALLAX_VERSION=" mark (v0.8.9 on), else the
// highest "v0.x.y" written in UTF-16 (the version shown in the sidebar).
std::wstring versionInExe(const std::vector<uint8_t>& d) {
    static const char mark[] = "PARALLAX_VERSION=";
    auto it = std::search(d.begin(), d.end(), mark, mark + sizeof(mark) - 1);
    if (it != d.end()) {
        std::wstring v = L"v";
        for (auto p = it + sizeof(mark) - 1; p != d.end() && (isdigit(*p) || *p == '.'); ++p) v += wchar_t(*p);
        if (versionNumber(v)) return v;
    }
    std::wstring best;
    for (size_t i = 0; i + 12 < d.size(); i += 2) {
        if (d[i] != 'v' || d[i + 1] != 0 || !isdigit(d[i + 2]) || d[i + 3] != 0) continue;
        std::wstring v = L"v";
        size_t j = i + 2;
        while (j + 1 < d.size() && d[j + 1] == 0 && (isdigit(d[j]) || d[j] == '.')) v += wchar_t(d[j]), j += 2;
        if (versionNumber(v) > versionNumber(best)) best = v;
    }
    return best;
}

}  // namespace

long versionNumber(const std::wstring& v) {
    int a = 0, b = 0, c = 0;
    if (swscanf(v.c_str(), L"v%d.%d.%d", &a, &b, &c) != 3) return 0;
    return a * 1000000L + b * 1000L + c;
}

std::vector<BtController> bluetoothControllers() {
    std::vector<BtController> out;
    BLUETOOTH_DEVICE_SEARCH_PARAMS sp{};
    sp.dwSize = sizeof(sp);
    sp.fReturnAuthenticated = TRUE;
    sp.fReturnRemembered = TRUE;
    sp.fReturnConnected = TRUE;
    sp.fReturnUnknown = FALSE;
    sp.fIssueInquiry = FALSE;
    BLUETOOTH_DEVICE_INFO info{};
    info.dwSize = sizeof(info);
    HBLUETOOTH_DEVICE_FIND f = BluetoothFindFirstDevice(&sp, &info);
    if (!f) return out;
    do {
        const std::wstring n = lower(info.szName);
        int kind = -2;
        if (n.find(L"joy-con") != std::wstring::npos || n.find(L"joycon") != std::wstring::npos) kind = 0;
        else if (n.find(L"wireless controller") != std::wstring::npos || n.find(L"dualshock") != std::wstring::npos ||
                 n.find(L"ps4") != std::wstring::npos)
            kind = 1;
        else if (n.find(L"controller") != std::wstring::npos || n.find(L"gamepad") != std::wstring::npos)
            kind = -1;
        if (kind != -2) out.push_back({info.szName, info.fConnected != FALSE, kind});
        info.dwSize = sizeof(info);
    } while (BluetoothFindNextDevice(f, &info));
    BluetoothFindDeviceClose(f);
    return out;
}

void launchSteamVr() {
    if (vrsetup::steamVrRunning()) return;
    ShellExecuteW(nullptr, L"open", L"steam://rungameid/250820", nullptr, nullptr, SW_SHOWNORMAL);
}

bool restart(void* hwnd) {
    // The new copy waits for this one to close (it frees the VR link and the controllers).
    const std::wstring cmd = L"\"" + exePath() + L"\" --wait-pid " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring buf = cmd;
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, folderOf(exePath()).c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    PostMessageW(HWND(hwnd), WM_CLOSE, 0, 0);
    return true;
}

bool findUpdate(Update& out, const wchar_t* current, std::wstring& error) {
    PWSTR dl = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl))) {
        error = L"Couldn't find your Downloads folder.";
        return false;
    }
    const std::wstring folder = std::wstring(dl) + L"\\";
    CoTaskMemFree(dl);
    const std::wstring self = lower(exePath());
    std::wstring best;
    FILETIME bestTime{};
    for (const wchar_t* pattern : {L"parallax*.zip", L"parallax-host*.exe"}) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((folder + pattern).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring p = folder + fd.cFileName;
            if (lower(p) == self || (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (best.empty() || CompareFileTime(&fd.ftLastWriteTime, &bestTime) > 0) best = p, bestTime = fd.ftLastWriteTime;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (best.empty()) {
        error = L"No Parallax download found in " + folder +
                L"\n\nDownload the zip from the Parallax download page (it saves as parallax-host.zip), then click Update again.";
        return false;
    }
    std::vector<uint8_t> exe;
    if (lower(best).size() > 4 && lower(best).substr(lower(best).size() - 4) == L".zip") {
        if (!zip::read(best, "parallax-host.exe", exe)) {
            error = best + L"\n\ndoesn't hold parallax-host.exe (or isn't a complete download).";
            return false;
        }
    } else if (!readFile(best, exe)) {
        error = L"Couldn't read " + best;
        return false;
    }
    if (exe.size() < 2 || exe[0] != 'M' || exe[1] != 'Z') {
        error = best + L"\n\nisn't a Parallax program.";
        return false;
    }
    out.path = best;
    out.version = versionInExe(exe);
    out.newer = versionNumber(out.version) > versionNumber(current);
    return true;
}

bool installUpdate(const Update& u, void* hwnd, std::wstring& error) {
    std::vector<uint8_t> exe, ort;
    const bool isZip = lower(u.path).size() > 4 && lower(u.path).substr(lower(u.path).size() - 4) == L".zip";
    if (isZip ? !zip::read(u.path, "parallax-host.exe", exe) : !readFile(u.path, exe)) {
        error = L"Couldn't read the update.";
        return false;
    }
    if (isZip) zip::read(u.path, "onnxruntime.dll", ort);
    const std::wstring self = exePath(), dir = folderOf(self);
    // A running program can't be overwritten, but it can be renamed: move this copy aside.
    const std::wstring aside = dir + L"parallax-host.old.exe";
    DeleteFileW(aside.c_str());
    if (!MoveFileExW(self.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        error = L"Couldn't replace " + self + L" (is the folder read-only?).";
        return false;
    }
    if (!writeFile(self, exe)) {
        MoveFileExW(aside.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING);  // put it back
        error = L"Couldn't write the new " + self;
        return false;
    }
    if (!ort.empty()) {
        const std::wstring dll = dir + L"onnxruntime.dll", dllAside = dir + L"onnxruntime.old.dll";
        DeleteFileW(dllAside.c_str());
        if (GetFileAttributesW(dll.c_str()) != INVALID_FILE_ATTRIBUTES) MoveFileExW(dll.c_str(), dllAside.c_str(), MOVEFILE_REPLACE_EXISTING);
        writeFile(dll, ort);
    }
    if (!restart(hwnd)) {
        error = L"Updated. Start Parallax again to use it.";
        return false;
    }
    return true;
}

void cleanUpOldCopies() {
    const std::wstring dir = folderOf(exePath());
    for (int i = 0; i < 20; ++i) {  // the old copy may still be closing
        const bool a = DeleteFileW((dir + L"parallax-host.old.exe").c_str()) ||
                       GetFileAttributesW((dir + L"parallax-host.old.exe").c_str()) == INVALID_FILE_ATTRIBUTES;
        const bool b = DeleteFileW((dir + L"onnxruntime.old.dll").c_str()) ||
                       GetFileAttributesW((dir + L"onnxruntime.old.dll").c_str()) == INVALID_FILE_ATTRIBUTES;
        if (a && b) return;
        Sleep(100);
    }
}

}  // namespace quick
