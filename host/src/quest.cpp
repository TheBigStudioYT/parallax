#include "quest.h"

#include <urlmon.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>

#include "library.h"

namespace fs = std::filesystem;

namespace quest {
namespace {

const wchar_t* kToolsUrl = L"https://dl.google.com/android/repository/platform-tools-latest-windows.zip";

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}

std::wstring quote(const std::wstring& s) { return L"\"" + s + L"\""; }

std::wstring trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    size_t b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? std::wstring() : s.substr(a, b - a + 1);
}

std::vector<std::wstring> lines(const std::wstring& s) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t end = s.find(L'\n', start);
        std::wstring line = trim(s.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
        if (!line.empty()) out.push_back(line);
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return out;
}

bool startsWith(const std::wstring& s, const std::wstring& prefix) {
    return s.compare(0, prefix.size(), prefix) == 0;
}

// Runs a command without a console window and collects what it prints.
// `tick` (optional) is called about 5 times a second while it runs.
bool run(const std::wstring& cmdline, std::wstring& output, DWORD timeoutMs = 60000,
         const std::function<void()>& tick = nullptr, DWORD* exitCode = nullptr) {
    output.clear();
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return false;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi = {};
    std::wstring cmd = cmdline;  // CreateProcessW may modify it
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                             nullptr, &si, &pi);
    CloseHandle(writePipe);
    if (!ok) {
        CloseHandle(readPipe);
        return false;
    }

    std::string raw;
    ULONGLONG start = GetTickCount64(), lastTick = 0;
    bool timedOut = false;
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char buf[4096];
            DWORD got = 0;
            if (ReadFile(readPipe, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) && got)
                raw.append(buf, got);
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) {
            // drain whatever is left
            char buf[4096];
            DWORD got = 0;
            while (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
                   ReadFile(readPipe, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) && got)
                raw.append(buf, got);
            break;
        }
        ULONGLONG now = GetTickCount64();
        if (tick && now - lastTick >= 200) {
            lastTick = now;
            tick();
        }
        if (now - start > timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            timedOut = true;
            break;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    if (exitCode) *exitCode = code;
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(readPipe);
    output = widen(raw);
    return !timedOut;
}

std::wstring adbCmd(const std::wstring& adb, const std::wstring& serial, const std::wstring& args) {
    return quote(adb) + (serial.empty() ? L"" : L" -s " + quote(serial)) + L" " + args;
}

std::wstring env(const wchar_t* name) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : std::wstring();
}

bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

unsigned long long fileSize(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return 0;
    return (static_cast<unsigned long long>(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
}

unsigned long long folderSize(const std::wstring& p) {
    unsigned long long total = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(p, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec))
        if (it->is_regular_file(ec)) total += it->file_size(ec);
    return total;
}

// "com.someStudio.CoolGame" -> "Cool Game"
std::wstring readableName(const std::wstring& id) {
    std::vector<std::wstring> parts;
    size_t start = 0;
    while (true) {
        size_t dot = id.find(L'.', start);
        parts.push_back(id.substr(start, dot == std::wstring::npos ? std::wstring::npos : dot - start));
        if (dot == std::wstring::npos) break;
        start = dot + 1;
    }
    const wchar_t* generic[] = {L"game", L"app", L"quest", L"android", L"oculus", L"vr", L"main", L"release"};
    std::wstring pick = parts.back();
    for (int i = int(parts.size()) - 1; i > 0; --i) {
        std::wstring lower = parts[size_t(i)];
        for (auto& c : lower) c = wchar_t(std::towlower(c));
        bool isGeneric = std::any_of(std::begin(generic), std::end(generic),
                                     [&](const wchar_t* g) { return lower == g; });
        if (!isGeneric) { pick = parts[size_t(i)]; break; }
    }
    std::wstring out;
    for (size_t i = 0; i < pick.size(); ++i) {
        wchar_t c = pick[i];
        if (c == L'_' || c == L'-') { out += L' '; continue; }
        if (i > 0 && std::iswupper(c) && std::iswlower(pick[i - 1])) out += L' ';
        out += c;
    }
    if (!out.empty()) out[0] = wchar_t(std::towupper(out[0]));
    return trim(out);
}

std::wstring safeFileName(std::wstring s) {
    for (auto& c : s)
        if (wcschr(L"<>:\"/\\|?*", c) || c < 32) c = L'_';
    return s.empty() ? L"App" : s;
}

} // namespace

std::wstring toolsFolder() {
    return library::rootFolder() + L"\\platform-tools";
}

std::wstring findAdb() {
    std::wstring own = toolsFolder() + L"\\adb.exe";
    if (fileExists(own)) return own;
    std::wstring studio = env(L"LOCALAPPDATA") + L"\\Android\\Sdk\\platform-tools\\adb.exe";
    if (fileExists(studio)) return studio;
    wchar_t found[MAX_PATH];
    if (SearchPathW(nullptr, L"adb.exe", nullptr, MAX_PATH, found, nullptr)) return found;
    return {};
}

std::wstring downloadTools(const Progress& progress, std::wstring& error) {
    const std::wstring root = library::rootFolder();
    const std::wstring zip = root + L"\\platform-tools.zip";
    progress(-1, L"Downloading Android tools from Google (about 7 MB)...");
    if (FAILED(URLDownloadToFileW(nullptr, kToolsUrl, zip.c_str(), 0, nullptr))) {
        error = L"The download didn't work. Check your internet connection and try again.";
        return {};
    }

    progress(-1, L"Unpacking...");
    std::wstring out;
    DWORD code = 1;
    std::wstring tar = env(L"SystemRoot") + L"\\System32\\tar.exe";  // built into Windows 10 and 11
    if (fileExists(tar)) run(quote(tar) + L" -xf " + quote(zip) + L" -C " + quote(root), out, 120000, nullptr, &code);
    if (code != 0 || !fileExists(toolsFolder() + L"\\adb.exe"))
        run(L"powershell -NoProfile -NonInteractive -Command \"Expand-Archive -Force -LiteralPath '" + zip +
                L"' -DestinationPath '" + root + L"'\"",
            out, 180000);
    DeleteFileW(zip.c_str());

    std::wstring adb = toolsFolder() + L"\\adb.exe";
    if (!fileExists(adb)) {
        error = L"Couldn't unpack the Android tools.";
        return {};
    }
    return adb;
}

std::vector<Device> listDevices(const std::wstring& adb, std::wstring& error) {
    std::vector<Device> devices;
    std::wstring out;
    run(adbCmd(adb, L"", L"start-server"), out, 30000);
    if (!run(adbCmd(adb, L"", L"devices"), out, 15000)) {
        error = L"adb didn't respond.";
        return devices;
    }
    for (const auto& line : lines(out)) {
        if (startsWith(line, L"List of devices") || startsWith(line, L"*")) continue;
        size_t tab = line.find_first_of(L"\t ");
        if (tab == std::wstring::npos) continue;
        Device d;
        d.serial = line.substr(0, tab);
        d.state = trim(line.substr(tab + 1));
        if (d.state == L"device") {
            std::wstring model;
            run(adbCmd(adb, d.serial, L"shell getprop ro.product.model"), model, 10000);
            d.model = trim(model);
        }
        devices.push_back(d);
    }
    return devices;
}

std::vector<Package> listPackages(const std::wstring& adb, const std::wstring& serial, std::wstring& error) {
    std::vector<Package> pkgs;
    std::wstring out;
    if (!run(adbCmd(adb, serial, L"shell pm list packages -3"), out, 30000)) {
        error = L"The headset didn't answer.";
        return pkgs;
    }
    const wchar_t* system[] = {L"com.oculus.", L"com.meta.", L"com.facebook.", L"horizonos.", L"com.android."};
    for (const auto& line : lines(out)) {
        if (!startsWith(line, L"package:")) continue;
        std::wstring id = line.substr(8);
        if (std::any_of(std::begin(system), std::end(system), [&](const wchar_t* p) { return startsWith(id, p); }))
            continue;
        pkgs.push_back({id, readableName(id)});
    }
    std::sort(pkgs.begin(), pkgs.end(), [](const Package& a, const Package& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return pkgs;
}

std::wstring importPackage(const std::wstring& adb, const std::wstring& serial, const Package& pkg,
                           const Progress& progress, std::wstring& error) {
    std::wstring out;
    progress(-1, L"Finding " + pkg.name + L" on the headset...");
    run(adbCmd(adb, serial, L"shell pm path " + pkg.id), out, 15000);
    std::vector<std::wstring> apks;
    for (const auto& line : lines(out))
        if (startsWith(line, L"package:")) apks.push_back(line.substr(8));
    if (apks.empty()) {
        error = L"Couldn't find " + pkg.name + L" on the headset.";
        return {};
    }
    // base.apk first, then any split APKs
    std::stable_partition(apks.begin(), apks.end(), [](const std::wstring& p) {
        return p.size() >= 9 && p.compare(p.size() - 9, 9, L"/base.apk") == 0;
    });

    const std::wstring name = safeFileName(pkg.name);
    const std::wstring apps = library::appsFolder();
    const std::wstring dest = apps + L"\\" + name + L".apk";
    const std::wstring dataDir = apps + L"\\" + name + L"_data";
    if (fileExists(dest)) {
        error = pkg.name + L" is already in your library.";
        return {};
    }

    // Sizes, for the progress bar
    unsigned long long total = 0;
    std::vector<unsigned long long> sizes;
    for (const auto& apk : apks) {
        run(adbCmd(adb, serial, L"shell stat -c %s " + quote(apk)), out, 10000);
        unsigned long long s = _wcstoui64(trim(out).c_str(), nullptr, 10);
        sizes.push_back(s);
        total += s;
    }
    const std::wstring obb = L"/sdcard/Android/obb/" + pkg.id;
    unsigned long long obbBytes = 0;
    run(adbCmd(adb, serial, L"shell du -s -k " + quote(obb)), out, 15000);
    if (out.find(L"No such file") == std::wstring::npos) obbBytes = _wcstoui64(trim(out).c_str(), nullptr, 10) * 1024;
    total += obbBytes;
    if (total == 0) total = 1;

    unsigned long long done = 0;
    auto cleanup = [&] {
        DeleteFileW((dest + L".part").c_str());
        std::error_code ec;
        fs::remove_all(dataDir, ec);
    };
    auto report = [&](unsigned long long now) {
        progress(std::min(1.0f, float(double(now) / double(total))),
                 L"Copying " + pkg.name + L"...  " + std::to_wstring(now / (1024 * 1024)) + L" of " +
                     std::to_wstring(total / (1024 * 1024)) + L" MB");
    };

    for (size_t i = 0; i < apks.size(); ++i) {
        std::wstring local;
        if (i == 0) {
            local = dest + L".part";
        } else {
            std::error_code ec;
            fs::create_directories(dataDir + L"\\splits", ec);
            local = dataDir + L"\\splits\\" + apks[i].substr(apks[i].find_last_of(L'/') + 1);
        }
        DWORD code = 1;
        run(adbCmd(adb, serial, L"pull " + quote(apks[i]) + L" " + quote(local)), out, 3600000,
            [&] { report(done + fileSize(local)); }, &code);
        if (code != 0 || !fileExists(local)) {
            cleanup();
            error = L"Copying stopped. Is the headset still plugged in?";
            return {};
        }
        done += sizes[i] ? sizes[i] : fileSize(local);
        report(done);
    }

    if (obbBytes > 0) {
        std::error_code ec;
        fs::create_directories(dataDir + L"\\obb", ec);
        DWORD code = 1;
        unsigned long long before = done;
        run(adbCmd(adb, serial, L"pull " + quote(obb) + L" " + quote(dataDir + L"\\obb")), out, 7200000,
            [&] { report(before + folderSize(dataDir + L"\\obb")); }, &code);
        if (code != 0) {
            cleanup();
            error = L"Copying the game's data stopped. Is the headset still plugged in?";
            return {};
        }
    }

    if (!MoveFileExW((dest + L".part").c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        cleanup();
        error = L"Couldn't save " + pkg.name + L" in the apps folder.";
        return {};
    }
    progress(1, L"Done.");
    return name;
}

} // namespace quest
