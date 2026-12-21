// Reads files out of a .zip (an APK is a zip). Supports stored and deflated entries,
// which is all APKs use. No ZIP64 (APKs over 4 GB aren't a thing on Quest).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace zip {

struct Entry {
    std::string name;
    uint32_t compressedSize = 0, size = 0;
    uint16_t method = 0;  // 0 = stored, 8 = deflate
    uint32_t localHeader = 0;
};

// Lists the entries of the zip at `path`. Returns false if it isn't a readable zip.
bool list(const std::wstring& path, std::vector<Entry>& entries);

// Reads one entry's contents. Returns false if missing or damaged.
bool read(const std::wstring& path, const std::string& name, std::vector<uint8_t>& data);

// Decompresses a raw deflate stream (exposed for tests).
bool inflate(const uint8_t* in, size_t inSize, std::vector<uint8_t>& out, size_t expected);

} // namespace zip
