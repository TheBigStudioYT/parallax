#include "android.h"

#include <bcrypt.h>
#include <wininet.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include "proc.h"
#include "quest.h"

namespace fs = std::filesystem;

namespace droid {
namespace {

using namespace sys;

const wchar_t* kRepoBase = L"https://dl.google.com/android/repository/";
const wchar_t* kRepoXml = L"https://dl.google.com/android/repository/repository2-3.xml";
const wchar_t* kImageXml = L"https://dl.google.com/android/repository/sys-img/google_apis/sys-img2-3.xml";
const wchar_t* kImageBase = L"https://dl.google.com/android/repository/sys-img/google_apis/";
const wchar_t* kAvdName = L"Parallax";
const wchar_t* kSerial = L"emulator-5584";
const wchar_t* kPort = L"5584";

// Quest 3 runs an Android 12L/14-based system. These x86_64 images can also run apps
// built for ARM chips (Google's ARM translation), which every Quest app is.
const int kApiPreference[] = {32, 33, 31, 30, 34};

std::wstring avdFolder() { return sdkFolder() + L"\\avd"; }
std::wstring emulatorExe() { return sdkFolder() + L"\\emulator\\emulator.exe"; }
std::wstring imageMarker() { return sdkFolder() + L"\\system-image.txt"; }  // which image we installed
std::wstring logFile() { return sdkFolder() + L"\\emulator.log"; }
std::wstring stampFile() { return sdkFolder() + L"\\installed.ini"; }

std::wstring adb() { return quest::findAdb(); }

std::wstring adbCmd(const std::wstring& args) { return quote(adb()) + L" -s " + kSerial + L" " + args; }

std::wstring readText(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return {};
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    return widen(s);
}

bool writeText(const std::wstring& path, const std::wstring& text) {
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), &s[0], n, nullptr, nullptr);
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    fclose(f);
    return ok;
}

std::wstring lastLines(const std::wstring& text, int count) {
    auto all = lines(text);
    std::wstring out;
    for (size_t i = all.size() > size_t(count) ? all.size() - size_t(count) : 0; i < all.size(); ++i)
        out += all[i] + L"\n";
    return trim(out);
}

// --- downloads -------------------------------------------------------------

struct Download {
    std::wstring url;
    std::wstring sha1;  // lowercase hex, may be empty
    unsigned long long size = 0;
};

// Streams a URL into a file (not the browser cache: the system image is over 1 GB),
// checking its SHA-1 when known.
bool downloadFile(const Download& d, const std::wstring& dest, const std::function<void(unsigned long long)>& onBytes,
                  std::wstring& error) {
    HINTERNET net = InternetOpenW(L"Parallax", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!net) { error = L"Couldn't start a download."; return false; }
    HINTERNET url = InternetOpenUrlW(net, d.url.c_str(), nullptr, 0,
                                     INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_SECURE, 0);
    if (!url) {
        InternetCloseHandle(net);
        error = L"Couldn't reach dl.google.com. Check your internet connection.";
        return false;
    }
    DWORD status = 0, len = sizeof(status);
    HttpQueryInfoW(url, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, nullptr);
    if (status != 200) {
        InternetCloseHandle(url);
        InternetCloseHandle(net);
        error = L"The download failed (HTTP " + std::to_wstring(status) + L").";
        return false;
    }

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!d.sha1.empty() && BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, 0) == 0)
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0);

    FILE* f = _wfopen(dest.c_str(), L"wb");
    bool ok = f != nullptr;
    unsigned long long total = 0;
    std::vector<unsigned char> buf(1 << 20);
    while (ok) {
        DWORD got = 0;
        if (!InternetReadFile(url, buf.data(), DWORD(buf.size()), &got)) {
            ok = false;
            error = L"The download was interrupted. Try again.";
            break;
        }
        if (got == 0) break;
        if (fwrite(buf.data(), 1, got, f) != got) {
            ok = false;
            error = L"Couldn't save the download. Is the disk full?";
            break;
        }
        if (hash) BCryptHashData(hash, buf.data(), got, 0);
        total += got;
        onBytes(total);
    }
    if (f) fclose(f);
    InternetCloseHandle(url);
    InternetCloseHandle(net);

    if (ok && hash) {
        unsigned char digest[20];
        BCryptFinishHash(hash, digest, 20, 0);
        wchar_t hex[41];
        for (int i = 0; i < 20; ++i) swprintf(hex + i * 2, 3, L"%02x", digest[i]);
        if (d.sha1 != hex) {
            ok = false;
            error = L"The download was damaged (checksum mismatch). Try again.";
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) DeleteFileW(dest.c_str());
    return ok;
}

bool fetchText(const std::wstring& url, std::wstring& text, std::wstring& error) {
    std::wstring tmp = sdkFolder() + L"\\repo.tmp";
    if (!downloadFile({url, L"", 0}, tmp, [](unsigned long long) {}, error)) return false;
    text = readText(tmp);
    DeleteFileW(tmp.c_str());
    return !text.empty();
}

// --- Google's package list (repository XML) -------------------------------

std::wstring tagValue(const std::wstring& xml, const std::wstring& tag) {
    size_t a = xml.find(L"<" + tag);
    if (a == std::wstring::npos) return {};
    a = xml.find(L'>', a);
    size_t b = xml.find(L"</" + tag + L">", a);
    if (a == std::wstring::npos || b == std::wstring::npos) return {};
    return trim(xml.substr(a + 1, b - a - 1));
}

// Finds <remotePackage path="..."> on the stable channel and its Windows x64 archive.
bool findPackage(const std::wstring& xml, const std::wstring& path, const std::wstring& base, Download& out) {
    const std::wstring open = L"<remotePackage path=\"" + path + L"\"";
    size_t at = 0;
    while ((at = xml.find(open, at)) != std::wstring::npos) {
        size_t end = xml.find(L"</remotePackage>", at);
        if (end == std::wstring::npos) return false;
        std::wstring pkg = xml.substr(at, end - at);
        at = end;
        // channel-0 is "Stable"; a package with no channel is stable too.
        size_t ch = pkg.find(L"<channelRef ref=\"");
        if (ch != std::wstring::npos && pkg.compare(ch + 17, 10, L"channel-0\"") != 0) continue;

        size_t a = 0;
        while ((a = pkg.find(L"<archive>", a)) != std::wstring::npos) {
            size_t b = pkg.find(L"</archive>", a);
            if (b == std::wstring::npos) break;
            std::wstring arch = pkg.substr(a, b - a);
            a = b;
            std::wstring os = tagValue(arch, L"host-os"), cpu = tagValue(arch, L"host-arch");
            if (!os.empty() && os != L"windows") continue;
            if (!cpu.empty() && cpu != L"x64") continue;
            std::wstring url = tagValue(arch, L"url");
            if (url.empty()) continue;
            out.url = url.find(L"://") != std::wstring::npos ? url : base + url;
            out.sha1 = tagValue(arch, L"checksum");
            out.size = _wcstoui64(tagValue(arch, L"size").c_str(), nullptr, 10);
            return true;
        }
    }
    return false;
}

struct Plan {
    Download tools, emulator, image;
    int api = 0;
};

bool makePlan(Plan& plan, std::wstring& error) {
    std::wstring repo, images;
    if (!fetchText(kRepoXml, repo, error) || !fetchText(kImageXml, images, error)) {
        if (error.empty()) error = L"Couldn't get Google's list of Android downloads.";
        return false;
    }
    if (!findPackage(repo, L"emulator", kRepoBase, plan.emulator)) {
        error = L"Couldn't find the Android Emulator for Windows in Google's list.";
        return false;
    }
    findPackage(repo, L"platform-tools", kRepoBase, plan.tools);
    for (int api : kApiPreference) {
        std::wstring path = L"system-images;android-" + std::to_wstring(api) + L";google_apis;x86_64";
        if (findPackage(images, path, kImageBase, plan.image)) {
            plan.api = api;
            return true;
        }
    }
    error = L"Couldn't find a suitable Android system image in Google's list.";
    return false;
}

std::wstring versionName(int api) {
    switch (api) {
    case 30: return L"Android 11 (API 30)";
    case 31: return L"Android 12 (API 31)";
    case 32: return L"Android 12L (API 32)";
    case 33: return L"Android 13 (API 33)";
    case 34: return L"Android 14 (API 34)";
    }
    return L"Android (API " + std::to_wstring(api) + L")";
}

bool unzipInto(const std::wstring& zipPath, const std::wstring& dest, std::wstring& error) {
    std::error_code ec;
    fs::create_directories(dest, ec);
    std::wstring out;
    DWORD code = 1;
    std::wstring tar = env(L"SystemRoot") + L"\\System32\\tar.exe";  // built into Windows 10 and 11
    if (fileExists(tar)) run(quote(tar) + L" -xf " + quote(zipPath) + L" -C " + quote(dest), out, 1800000, nullptr, &code);
    if (code != 0) {
        code = 1;
        run(L"powershell -NoProfile -NonInteractive -Command \"Expand-Archive -Force -LiteralPath '" + zipPath +
                L"' -DestinationPath '" + dest + L"'\"",
            out, 3600000, nullptr, &code);
    }
    if (code != 0) {
        error = L"Couldn't unpack a download. Is the disk full?";
        return false;
    }
    return true;
}

bool createAvd(int api, std::wstring& error) {
    std::error_code ec;
    const std::wstring avd = avdFolder() + L"\\" + kAvdName + L".avd";
    fs::create_directories(avd, ec);
    fs::create_directories(sdkFolder() + L"\\platforms", ec);  // the emulator expects it to exist
    const std::wstring sysdir = L"system-images\\android-" + std::to_wstring(api) + L"\\google_apis\\x86_64\\";
    std::wstring ini =
        L"avd.ini.encoding=UTF-8\r\n"
        L"path=" + avd + L"\r\n"
        L"path.rel=avd\\" + kAvdName + L".avd\r\n"
        L"target=android-" + std::to_wstring(api) + L"\r\n";
    // A landscape tablet-sized screen; Quest apps' 2D panels are landscape.
    std::wstring config =
        L"AvdId=Parallax\r\n"
        L"avd.ini.displayname=Parallax\r\n"
        L"abi.type=x86_64\r\n"
        L"hw.cpu.arch=x86_64\r\n"
        L"hw.cpu.ncore=4\r\n"
        L"image.sysdir.1=" + sysdir + L"\r\n"
        L"tag.id=google_apis\r\n"
        L"tag.display=Google APIs\r\n"
        L"target=android-" + std::to_wstring(api) + L"\r\n"
        L"hw.ramSize=4096\r\n"
        L"vm.heapSize=512\r\n"
        L"disk.dataPartition.size=16G\r\n"
        L"sdcard.size=1G\r\n"
        L"hw.lcd.width=1600\r\n"
        L"hw.lcd.height=900\r\n"
        L"hw.lcd.density=240\r\n"
        L"hw.initialOrientation=landscape\r\n"
        L"hw.keyboard=yes\r\n"
        L"hw.mainKeys=no\r\n"
        L"hw.gpu.enabled=yes\r\n"
        L"hw.gpu.mode=auto\r\n"
        L"hw.audioInput=no\r\n"
        L"hw.camera.back=none\r\n"
        L"hw.camera.front=none\r\n"
        L"showDeviceFrame=no\r\n"
        L"PlayStore.enabled=false\r\n";
    if (!writeText(avdFolder() + L"\\" + kAvdName + L".ini", ini) || !writeText(avd + L"\\config.ini", config)) {
        error = L"Couldn't create Parallax's Android device.";
        return false;
    }
    return true;
}

// --- the running emulator --------------------------------------------------

std::mutex gProcMutex;
HANDLE gEmulator = nullptr;  // the emulator process Parallax started, if any
HANDLE gJob = nullptr;       // holds the emulator and the Android VM it starts
std::wstring gStuckLine;     // set when the emulator prints the same line over and over

void setSdkEnvironment() {
    SetEnvironmentVariableW(L"ANDROID_SDK_ROOT", sdkFolder().c_str());
    SetEnvironmentVariableW(L"ANDROID_HOME", sdkFolder().c_str());
    SetEnvironmentVariableW(L"ANDROID_AVD_HOME", avdFolder().c_str());
    // The emulator keeps its settings in %USERPROFILE%\.android, which normally comes with
    // Android Studio. Without it, the emulator retries forever and never starts Android.
    CreateDirectoryW((env(L"USERPROFILE") + L"\\.android").c_str(), nullptr);
}

// Copies the emulator's output into emulator.log, at most kLogCap bytes (it can print
// the same error millions of times), and notices when it's stuck repeating one line.
constexpr unsigned long long kLogCap = 4ull << 20;
void pumpLog(HANDLE pipe) {
    FILE* f = _wfopen(logFile().c_str(), L"wb");
    unsigned long long written = 0;
    std::string pending, last;
    unsigned repeats = 0;
    char buf[8192];
    DWORD got = 0;
    while (ReadFile(pipe, buf, sizeof(buf), &got, nullptr) && got > 0) {
        if (f && written < kLogCap) {
            size_t n = size_t(std::min<unsigned long long>(got, kLogCap - written));
            fwrite(buf, 1, n, f);
            fflush(f);
            written += n;
            if (written >= kLogCap) {
                fputs("\n[Parallax: log cut off here]\n", f);
                fflush(f);
            }
        }
        pending.append(buf, got);
        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.empty()) continue;
            repeats = line == last ? repeats + 1 : 0;
            last = line;
            if (repeats == 500) {
                std::lock_guard<std::mutex> lock(gProcMutex);
                std::wstring w = trim(widen(line)), squeezed;
                for (wchar_t c : w)
                    if (!(c == L' ' && !squeezed.empty() && squeezed.back() == L' ')) squeezed += c;
                gStuckLine = squeezed;
            }
        }
    }
    if (f) fclose(f);
    CloseHandle(pipe);
}

bool emulatorAlive() {
    std::lock_guard<std::mutex> lock(gProcMutex);
    return gEmulator && WaitForSingleObject(gEmulator, 0) == WAIT_TIMEOUT;
}

std::wstring shell(const std::wstring& command, DWORD timeoutMs = 30000) {
    std::wstring out;
    run(adbCmd(L"shell " + command), out, timeoutMs);
    return trim(out);
}

std::wstring accelProblem() {
    std::wstring out;
    DWORD code = 1;
    run(quote(emulatorExe()) + L" -accel-check", out, 60000, nullptr, &code);
    if (code == 0) return {};
    return L"Android needs your PC's virtualization feature, and it isn't available.\n\n"
           L"1. Open \"Turn Windows features on or off\", tick \"Windows Hypervisor Platform\", click OK and restart.\n"
           L"2. If that's already on, turn on virtualization (Intel VT-x or AMD-V/SVM) in your PC's BIOS settings.\n\n"
           L"Details from the emulator:\n" + lastLines(out, 4);
}

// A stamp of the APK file, so an unchanged app isn't reinstalled every time.
std::wstring stampOf(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return {};
    wchar_t buf[96];
    swprintf(buf, 96, L"%lu-%lu-%lu-%lu", d.nFileSizeHigh, d.nFileSizeLow, d.ftLastWriteTime.dwHighDateTime,
             d.ftLastWriteTime.dwLowDateTime);
    return buf;
}

std::wstring explainInstallFailure(const std::wstring& out, const ApkInfo& info) {
    if (out.find(L"NO_MATCHING_ABIS") != std::wstring::npos)
        return L"This app is built for a chip type this Android can't run (" +
               (info.abis.empty() ? std::wstring(L"unknown") : info.abis.front()) + L").";
    if (out.find(L"OLDER_SDK") != std::wstring::npos)
        return L"This app needs a newer version of Android than Parallax uses.";
    if (out.find(L"INSUFFICIENT_STORAGE") != std::wstring::npos)
        return L"Android ran out of storage space for this app.";
    if (out.find(L"INVALID_APK") != std::wstring::npos || out.find(L"PARSE_FAILED") != std::wstring::npos)
        return L"Android says this APK is damaged or incomplete. If the game came with split APKs, "
               L"import it from the headset instead.";
    if (out.find(L"MISSING_SPLIT") != std::wstring::npos)
        return L"This game is split into several APKs and only one is here. Import it from the headset "
               L"so Parallax gets all the parts.";
    return L"Android couldn't install the app:\n" + lastLines(out, 3);
}

} // namespace

std::wstring sdkFolder() {
    std::wstring dir = library::rootFolder() + L"\\android-sdk";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool isSetUp() {
    return fileExists(emulatorExe()) && !adb().empty() && fileExists(imageMarker()) &&
           fileExists(avdFolder() + L"\\" + kAvdName + L".ini");
}

bool planSetup(SetupPlan& plan, std::wstring& error) {
    Plan p;
    if (!makePlan(p, error)) return false;
    plan.androidVersion = versionName(p.api);
    plan.bytes = p.emulator.size + p.image.size + (adb().empty() ? p.tools.size : 0);
    return true;
}

bool setUp(const Progress& progress, std::wstring& error) {
    progress(-1, L"Getting Google's list of Android downloads...");
    Plan plan;
    if (!makePlan(plan, error)) return false;
    const std::wstring sdk = sdkFolder();

    struct Part {
        const wchar_t* label;
        Download* d;
        std::wstring into;
        bool needed;
    };
    const std::wstring imageParent = sdk + L"\\system-images\\android-" + std::to_wstring(plan.api) + L"\\google_apis";
    std::vector<Part> parts = {
        {L"Android tools", &plan.tools, sdk, adb().empty() && !plan.tools.url.empty()},
        {L"Android Emulator", &plan.emulator, sdk, !fileExists(emulatorExe())},
        {L"Android system", &plan.image, imageParent, !fileExists(imageParent + L"\\x86_64\\system.img")},
    };
    unsigned long long total = 0, done = 0;
    for (const auto& part : parts)
        if (part.needed) total += part.d->size;
    if (total == 0) total = 1;

    for (const auto& part : parts) {
        if (!part.needed) continue;
        const std::wstring zipPath = sdk + L"\\download.zip";
        const std::wstring label = part.label;
        bool ok = downloadFile(*part.d, zipPath,
                               [&](unsigned long long bytes) {
                                   unsigned long long now = done + bytes;
                                   progress(float(double(now) / double(total)),
                                            L"Downloading " + label + L"...  " + std::to_wstring(now >> 20) + L" of " +
                                                std::to_wstring(total >> 20) + L" MB");
                               },
                               error);
        if (!ok) return false;
        done += part.d->size;
        progress(float(double(done) / double(total)), L"Unpacking " + label + L"...");
        ok = unzipInto(zipPath, part.into, error);
        DeleteFileW(zipPath.c_str());
        if (!ok) return false;
    }

    if (!fileExists(emulatorExe())) {
        error = L"The Android Emulator didn't unpack correctly.";
        return false;
    }
    if (!createAvd(plan.api, error)) return false;
    writeText(imageMarker(), versionName(plan.api));
    return true;
}

bool isRunning() {
    if (adb().empty()) return false;
    std::wstring out;
    run(quote(adb()) + L" devices", out, 15000);
    for (const auto& line : lines(out))
        if (startsWith(line, kSerial) && line.find(L"device") != std::wstring::npos &&
            line.find(L"offline") == std::wstring::npos)
            return true;
    return false;
}

bool start(const Progress& progress, std::wstring& error) {
    std::wstring out;
    run(quote(adb()) + L" start-server", out, 30000);
    if (isRunning() && shell(L"getprop sys.boot_completed") == L"1") return true;

    if (!emulatorAlive()) {
        progress(-1, L"Checking your PC can run Android...");
        std::wstring problem = accelProblem();
        if (!problem.empty()) {
            error = problem;
            return false;
        }

        progress(-1, L"Starting Android...");
        setSdkEnvironment();
        SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
        HANDLE readPipe = nullptr, writePipe = nullptr;
        if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
            error = L"Couldn't start the Android Emulator.";
            return false;
        }
        SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
        {
            std::lock_guard<std::mutex> lock(gProcMutex);
            gStuckLine.clear();
        }
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = writePipe;
        si.hStdError = writePipe;
        PROCESS_INFORMATION pi = {};
        std::wstring cmd = quote(emulatorExe()) + L" -avd " + kAvdName + L" -port " + kPort +
                           L" -no-boot-anim -gpu auto -netdelay none -netspeed full";
        std::wstring dir = sdkFolder() + L"\\emulator";
        BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                 nullptr, dir.c_str(), &si, &pi);
        CloseHandle(writePipe);
        if (!ok) {
            CloseHandle(readPipe);
            error = L"Couldn't start the Android Emulator.";
            return false;
        }
        // A job object, so Parallax can stop the emulator together with the VM it starts.
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job) AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        std::thread(pumpLog, readPipe).detach();
        std::lock_guard<std::mutex> lock(gProcMutex);
        if (gEmulator) CloseHandle(gEmulator);
        if (gJob) CloseHandle(gJob);
        gEmulator = pi.hProcess;
        gJob = job;
    }

    // The first boot sets Android up and can take several minutes; later starts are quick.
    const ULONGLONG begin = GetTickCount64();
    while (GetTickCount64() - begin < 10 * 60 * 1000) {
        if (!emulatorAlive() && !isRunning()) {
            error = L"The Android Emulator closed while starting.\n\n" + lastLines(readText(logFile()), 5);
            return false;
        }
        std::wstring stuck;
        {
            std::lock_guard<std::mutex> lock(gProcMutex);
            stuck = gStuckLine;
            if (!stuck.empty()) {
                if (gJob) TerminateJobObject(gJob, 1);
                else if (gEmulator) TerminateProcess(gEmulator, 1);
            }
        }
        if (!stuck.empty()) {
            error = L"The Android Emulator got stuck repeating this error, so Parallax stopped it:\n\n" + stuck;
            return false;
        }
        unsigned secs = unsigned((GetTickCount64() - begin) / 1000);
        progress(-1, L"Starting Android... " + std::to_wstring(secs) + L"s  (the first start takes a few minutes)");
        if (isRunning() && shell(L"getprop sys.boot_completed", 10000) == L"1") {
            shell(L"input keyevent 82");  // dismiss the lock screen
            return true;
        }
        Sleep(2000);
    }
    error = L"Android took too long to start. Try again; if it keeps happening, your PC may be too slow "
            L"or short on memory.";
    return false;
}

void stop() {
    if (adb().empty()) return;
    std::wstring cmd = adbCmd(L"emu kill");
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

bool installApp(const ApkEntry& app, ApkInfo& info, const Progress& progress, std::wstring& error) {
    progress(-1, L"Reading " + app.name + L"...");
    if (!apk::inspect(app.path, info, error)) return false;

    // Skip the install when this exact file is already on the device.
    const std::wstring stamp = stampOf(app.path);
    wchar_t saved[128] = {};
    GetPrivateProfileStringW(L"Installed", info.package.c_str(), L"", saved, 128, stampFile().c_str());
    if (!stamp.empty() && stamp == saved && startsWith(shell(L"pm path " + info.package), L"package:"))
        return true;

    // ARM translation check: Quest apps ship 64-bit ARM code.
    if (!info.abis.empty()) {
        std::wstring supported = shell(L"getprop ro.product.cpu.abilist");
        bool any = false;
        for (const auto& abi : info.abis) any = any || supported.find(abi) != std::wstring::npos;
        if (!any) {
            error = L"This Android can't run apps built for " + info.abis.front() + L" (it supports: " + supported +
                    L").";
            return false;
        }
    }

    const std::wstring dataDir = library::appsFolder() + L"\\" + app.name + L"_data";
    std::vector<std::wstring> splits;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dataDir + L"\\splits", ec); !ec && it != fs::directory_iterator();
         it.increment(ec))
        if (it->path().extension() == L".apk") splits.push_back(it->path().wstring());

    progress(-1, L"Installing " + app.name + L" into Android...");
    std::wstring args = splits.empty() ? L"install -r -g " : L"install-multiple -r -g ";
    args += quote(app.path);
    for (const auto& s : splits) args += L" " + quote(s);
    std::wstring out;
    run(adbCmd(args), out, 30 * 60 * 1000);
    if (out.find(L"UPDATE_INCOMPATIBLE") != std::wstring::npos) {
        // A different build with the same name is installed: replace it.
        shell(L"pm uninstall " + info.package, 60000);
        run(adbCmd(args), out, 30 * 60 * 1000);
    }
    if (out.find(L"Success") == std::wstring::npos) {
        error = explainInstallFailure(out, info);
        return false;
    }

    // Game data (OBB files) imported from a headset.
    const std::wstring obb = dataDir + L"\\obb\\" + info.package;
    if (fs::is_directory(obb, ec)) {
        progress(-1, L"Copying " + app.name + L"'s game data into Android...");
        run(adbCmd(L"push " + quote(obb) + L" /sdcard/Android/obb/"), out, 60 * 60 * 1000);
    }

    WritePrivateProfileStringW(L"Installed", info.package.c_str(), stamp.c_str(), stampFile().c_str());
    return true;
}

bool launch(const ApkInfo& info, std::wstring& error) {
    // Phone apps use the LAUNCHER category; Quest apps use Meta's VR category or OpenXR's.
    const wchar_t* categories[] = {L"android.intent.category.LAUNCHER", L"com.oculus.intent.category.VR",
                                   L"org.khronos.openxr.intent.category.IMMERSIVE_HMD",
                                   L"android.intent.category.DEFAULT"};
    for (const wchar_t* category : categories) {
        std::wstring out = shell(L"monkey -p " + info.package + L" -c " + category + L" 1");
        if (out.find(L"Events injected: 1") != std::wstring::npos) return true;
    }
    error = L"Android couldn't find a way to open this app.";
    return false;
}

} // namespace droid
