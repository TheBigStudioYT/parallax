#include "apkinfo.h"

#include <cstdint>
#include <cstring>

#include "zipread.h"

namespace apk {
namespace {

uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

std::wstring fromUtf8(const std::string& s) {
    std::wstring w;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp;
        int extra;
        if (c < 0x80) { cp = c; extra = 0; }
        else if ((c >> 5) == 6) { cp = c & 0x1f; extra = 1; }
        else if ((c >> 4) == 14) { cp = c & 0x0f; extra = 2; }
        else { cp = c & 0x07; extra = 3; }
        ++i;
        for (int k = 0; k < extra && i < s.size(); ++k, ++i) cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3f);
        if (cp >= 0x10000 && sizeof(wchar_t) == 2) {
            cp -= 0x10000;
            w += wchar_t(0xD800 + (cp >> 10));
            w += wchar_t(0xDC00 + (cp & 0x3ff));
        } else {
            w += wchar_t(cp);
        }
    }
    return w;
}

// Android's binary XML: a string pool, a resource-id map, then element chunks.
struct Axml {
    const uint8_t* d;
    size_t n;
    std::vector<std::wstring> strings;
    std::vector<uint32_t> resIds;  // resource id of attribute-name strings

    bool parsePool(size_t at) {
        if (at + 28 > n) return false;
        const uint8_t* c = d + at;
        uint32_t size = u32(c + 4), count = u32(c + 8), flags = u32(c + 16), start = u32(c + 20);
        if (at + size > n || 28 + size_t(count) * 4 > size) return false;
        const bool utf8 = (flags & (1u << 8)) != 0;
        strings.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            size_t p = at + start + u32(c + 28 + i * 4);
            if (p >= at + size) continue;
            if (utf8) {
                // UTF-16 length then UTF-8 length, each 1 or 2 bytes.
                p += (d[p] & 0x80) ? 2 : 1;
                if (p + 2 > n) continue;
                size_t len = d[p];
                if (len & 0x80) { len = ((len & 0x7f) << 8) | d[p + 1]; p += 2; } else p += 1;
                if (p + len > n) continue;
                strings[i] = fromUtf8(std::string(reinterpret_cast<const char*>(d + p), len));
            } else {
                if (p + 2 > n) continue;
                size_t len = u16(d + p);
                p += 2;
                if (len & 0x8000) { len = ((len & 0x7fff) << 16) | u16(d + p); p += 2; }
                if (p + len * 2 > n) continue;
                std::wstring s;
                for (size_t k = 0; k < len; ++k) s += wchar_t(u16(d + p + k * 2));
                strings[i] = s;
            }
        }
        return true;
    }

    std::wstring str(uint32_t i) const { return i < strings.size() ? strings[i] : std::wstring(); }
};

constexpr uint32_t kAttrName = 0x01010003;         // android:name
constexpr uint32_t kAttrLabel = 0x01010001;        // android:label
constexpr uint32_t kAttrVersionName = 0x0101021c;  // android:versionName

} // namespace

bool parseManifest(const std::vector<unsigned char>& bytes, ApkInfo& info) {
    Axml x{bytes.data(), bytes.size(), {}, {}};
    if (x.n < 8 || u16(x.d) != 0x0003) return false;
    size_t at = u16(x.d + 2);
    bool sawManifest = false;
    while (at + 8 <= x.n) {
        const uint8_t* c = x.d + at;
        uint16_t type = u16(c), headerSize = u16(c + 2);
        uint32_t size = u32(c + 4);
        if (size < 8 || at + size > x.n) break;

        if (type == 0x0001) {
            if (!x.parsePool(at)) return false;
        } else if (type == 0x0180) {
            for (size_t p = 8; p + 4 <= size; p += 4) x.resIds.push_back(u32(c + p));
        } else if (type == 0x0102 && size >= 36) {
            std::wstring element = x.str(u32(c + 20));
            uint16_t attrStart = u16(c + 24), attrSize = u16(c + 26), attrCount = u16(c + 28);
            if (attrSize < 20) attrSize = 20;
            std::wstring nameValue;
            for (uint16_t a = 0; a < attrCount; ++a) {
                size_t p = at + headerSize + attrStart + size_t(a) * attrSize;
                if (p + 20 > at + size) break;
                const uint8_t* ap = x.d + p;
                uint32_t nameIdx = u32(ap + 4), raw = u32(ap + 8), data = u32(ap + 16);
                uint8_t dataType = ap[15];
                uint32_t resId = nameIdx < x.resIds.size() ? x.resIds[nameIdx] : 0;
                std::wstring attr = x.str(nameIdx);
                std::wstring value = raw != 0xffffffffu ? x.str(raw) : (dataType == 0x03 ? x.str(data) : L"");

                if (element == L"manifest" && attr == L"package") info.package = value;
                if (element == L"manifest" && (resId == kAttrVersionName || attr == L"versionName"))
                    info.versionName = value;
                if (element == L"application" && (resId == kAttrLabel || attr == L"label") && !value.empty())
                    info.label = value;
                if (resId == kAttrName || attr == L"name") nameValue = value;
            }
            if (element == L"manifest") sawManifest = true;
            if (nameValue == L"com.oculus.intent.category.VR" || nameValue == L"android.hardware.vr.headtracking" ||
                nameValue == L"com.oculus.supportedDevices" || nameValue == L"com.oculus.vr.focusaware" ||
                nameValue == L"org.khronos.openxr.intent.category.IMMERSIVE_HMD")
                info.vr = true;
            if (nameValue == L"com.oculus.platform" || nameValue.rfind(L"com.oculus.platform.", 0) == 0)
                info.platformSdk = true;
        }
        at += size;
    }
    return sawManifest && !info.package.empty();
}

bool inspect(const std::wstring& path, ApkInfo& info, std::wstring& error) {
    info = ApkInfo();
    std::vector<zip::Entry> entries;
    if (!zip::list(path, entries)) {
        error = L"This file isn't a readable APK.";
        return false;
    }
    for (const auto& e : entries) {
        if (e.name.rfind("lib/", 0) == 0) {
            size_t slash = e.name.find('/', 4);
            if (slash != std::string::npos) {
                std::wstring abi = fromUtf8(e.name.substr(4, slash - 4));
                bool have = false;
                for (const auto& x : info.abis) have = have || x == abi;
                if (!have) info.abis.push_back(abi);
            }
            std::string file = e.name.substr(e.name.find_last_of('/') + 1);
            if (file == "libopenxr_loader.so") info.openxr = true;
            if (file == "libvrapi.so") info.vrapi = true;
            if (file == "libovrplatformloader.so" || file == "libovrplatform.so") info.platformSdk = true;
        }
    }
    std::vector<unsigned char> manifest;
    if (!zip::read(path, "AndroidManifest.xml", manifest) || !parseManifest(manifest, info)) {
        error = L"Couldn't read this APK's manifest.";
        return false;
    }
    if (info.openxr || info.vrapi) info.vr = true;
    return true;
}

} // namespace apk
