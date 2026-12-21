#include "library.h"

#include <filesystem>

#include <algorithm>
#include <cwctype>

namespace library {

std::wstring rootFolder() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
    std::wstring root = (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : std::wstring(L".");
    root += L"\\Parallax";
    CreateDirectoryW(root.c_str(), nullptr);
    return root;
}

std::wstring appsFolder() {
    std::wstring path = rootFolder() + L"\\Apps";
    CreateDirectoryW(path.c_str(), nullptr);
    return path;
}

std::wstring settingsFile() {
    return rootFolder() + L"\\settings.ini";
}

static bool hasApkExtension(const std::wstring& path) {
    if (path.size() < 4) return false;
    std::wstring ext = path.substr(path.size() - 4);
    for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext == L".apk";
}

// APKs are zip files, so they start with "PK".
static bool looksLikeZip(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char magic[2] = {};
    DWORD read = 0;
    BOOL ok = ReadFile(f, magic, 2, &read, nullptr);
    CloseHandle(f);
    return ok && read == 2 && magic[0] == 'P' && magic[1] == 'K';
}

std::vector<ApkEntry> scan() {
    std::vector<ApkEntry> apps;
    const std::wstring dir = appsFolder();

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.apk").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring file = fd.cFileName;
            if (!hasApkExtension(file)) continue;
            ApkEntry e;
            e.name = file.substr(0, file.size() - 4);
            e.path = dir + L"\\" + file;
            e.bytes = (static_cast<unsigned long long>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            apps.push_back(e);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    std::sort(apps.begin(), apps.end(), [](const ApkEntry& a, const ApkEntry& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return apps;
}

bool addApk(const std::wstring& source, std::wstring& error) {
    size_t slash = source.find_last_of(L"\\/");
    std::wstring file = (slash == std::wstring::npos) ? source : source.substr(slash + 1);

    if (!hasApkExtension(file)) {
        error = file + L" isn't an .apk file.";
        return false;
    }
    if (!looksLikeZip(source)) {
        error = file + L" doesn't look like a valid APK.";
        return false;
    }

    std::wstring dest = appsFolder() + L"\\" + file;
    if (GetFileAttributesW(dest.c_str()) != INVALID_FILE_ATTRIBUTES) {
        error = file + L" is already in your library.";
        return false;
    }
    if (!CopyFileW(source.c_str(), dest.c_str(), TRUE)) {
        error = L"Couldn't copy " + file + L" into the apps folder.";
        return false;
    }
    return true;
}

bool removeApk(const ApkEntry& entry) {
    if (!DeleteFileW(entry.path.c_str())) return false;
    // Games imported from a headset keep their extra files next to the APK.
    std::error_code ec;
    std::filesystem::remove_all(appsFolder() + L"\\" + entry.name + L"_data", ec);
    return true;
}

} // namespace library
