// What Parallax can tell about an APK without running it: its package name, whether
// it's a VR app, and which of Meta's libraries it uses.
#pragma once

#include <string>
#include <vector>

struct ApkInfo {
    std::wstring package;      // e.g. "com.example.game"
    std::wstring versionName;
    std::wstring label;        // only when the manifest has it as plain text
    std::vector<std::wstring> abis;  // e.g. "arm64-v8a"
    bool vr = false;           // a headset app (Quest VR category, head tracking, ...)
    bool openxr = false;       // draws with OpenXR (what Parallax will support)
    bool vrapi = false;        // draws with Meta's older VrApi
    bool platformSdk = false;  // uses Meta's Platform SDK (account and entitlement checks)
};

namespace apk {

// Reads `path`. Returns false (and sets error) if it isn't a readable APK.
bool inspect(const std::wstring& path, ApkInfo& info, std::wstring& error);

// Parses a binary AndroidManifest.xml (exposed for tests).
bool parseManifest(const std::vector<unsigned char>& axml, ApkInfo& info);

} // namespace apk
