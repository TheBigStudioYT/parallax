#include "zipread.h"

#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

namespace zip {
namespace {

uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

FILE* openFile(const std::wstring& path) {
#ifdef _WIN32
    return _wfopen(path.c_str(), L"rb");
#else
    std::string narrow(path.begin(), path.end());
    return std::fopen(narrow.c_str(), "rb");
#endif
}

bool readAt(FILE* f, long long offset, void* buf, size_t n) {
#ifdef _WIN32
    if (_fseeki64(f, offset, SEEK_SET) != 0) return false;
#else
    if (fseeko(f, offset, SEEK_SET) != 0) return false;
#endif
    return std::fread(buf, 1, n, f) == n;
}

long long fileLength(FILE* f) {
#ifdef _WIN32
    _fseeki64(f, 0, SEEK_END);
    return _ftelli64(f);
#else
    fseeko(f, 0, SEEK_END);
    return ftello(f);
#endif
}

// --- inflate (RFC 1951), in the style of zlib's "puff" reference decoder ---

struct Bits {
    const uint8_t* in;
    size_t size, pos = 0;
    uint32_t buf = 0;
    int count = 0;
    bool error = false;

    int need(int n) {
        while (count < n) {
            if (pos >= size) { error = true; return 0; }
            buf |= uint32_t(in[pos++]) << count;
            count += 8;
        }
        int v = int(buf & ((1u << n) - 1));
        buf >>= n;
        count -= n;
        return v;
    }
};

constexpr int kMaxBits = 15;

struct Huffman {
    short count[kMaxBits + 1];
    short symbol[320];
};

// Builds a canonical Huffman decoder. Returns 0 if complete, >0 if incomplete, <0 if over-subscribed.
int build(Huffman& h, const short* lengths, int n) {
    std::memset(h.count, 0, sizeof(h.count));
    for (int s = 0; s < n; ++s) h.count[lengths[s]]++;
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
        left <<= 1;
        left -= h.count[len];
        if (left < 0) return left;
    }
    short offs[kMaxBits + 1];
    offs[1] = 0;
    for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = short(offs[len] + h.count[len]);
    for (int s = 0; s < n; ++s)
        if (lengths[s]) h.symbol[offs[lengths[s]]++] = short(s);
    return left;
}

int decode(Bits& b, const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
        code |= b.need(1);
        if (b.error) return -1;
        int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

const short kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                            35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const short kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const short kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                             257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool codes(Bits& b, std::vector<uint8_t>& out, const Huffman& lencode, const Huffman& distcode) {
    for (;;) {
        int sym = decode(b, lencode);
        if (sym < 0) return false;
        if (sym < 256) {
            out.push_back(uint8_t(sym));
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            int len = kLenBase[sym] + b.need(kLenExtra[sym]);
            int dsym = decode(b, distcode);
            if (dsym < 0 || dsym >= 30) return false;
            size_t dist = size_t(kDistBase[dsym]) + size_t(b.need(kDistExtra[dsym]));
            if (b.error || dist > out.size()) return false;
            size_t from = out.size() - dist;
            for (int i = 0; i < len; ++i) out.push_back(out[from + size_t(i)]);
        }
    }
}

bool fixedBlock(Bits& b, std::vector<uint8_t>& out) {
    static Huffman lencode, distcode;
    static bool ready = false;
    if (!ready) {
        short lengths[288];
        int s = 0;
        for (; s < 144; ++s) lengths[s] = 8;
        for (; s < 256; ++s) lengths[s] = 9;
        for (; s < 280; ++s) lengths[s] = 7;
        for (; s < 288; ++s) lengths[s] = 8;
        build(lencode, lengths, 288);
        for (s = 0; s < 30; ++s) lengths[s] = 5;
        build(distcode, lengths, 30);
        ready = true;
    }
    return codes(b, out, lencode, distcode);
}

bool dynamicBlock(Bits& b, std::vector<uint8_t>& out) {
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    int nlen = b.need(5) + 257, ndist = b.need(5) + 1, ncode = b.need(4) + 4;
    if (b.error || nlen > 286 || ndist > 30) return false;
    short lengths[320] = {};
    for (int i = 0; i < ncode; ++i) lengths[order[i]] = short(b.need(3));
    Huffman lencode, distcode;
    if (build(lencode, lengths, 19) != 0) return false;
    int index = 0;
    while (index < nlen + ndist) {
        int sym = decode(b, lencode);
        if (sym < 0) return false;
        if (sym < 16) {
            lengths[index++] = short(sym);
        } else {
            short len = 0;
            int repeat;
            if (sym == 16) {
                if (index == 0) return false;
                len = lengths[index - 1];
                repeat = 3 + b.need(2);
            } else if (sym == 17) {
                repeat = 3 + b.need(3);
            } else {
                repeat = 11 + b.need(7);
            }
            if (b.error || index + repeat > nlen + ndist) return false;
            while (repeat--) lengths[index++] = len;
        }
    }
    if (lengths[256] == 0) return false;
    int err = build(lencode, lengths, nlen);
    if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) return false;
    err = build(distcode, lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) return false;
    return codes(b, out, lencode, distcode);
}

} // namespace

bool inflate(const uint8_t* in, size_t inSize, std::vector<uint8_t>& out, size_t expected) {
    out.clear();
    out.reserve(expected);
    Bits b{in, inSize};
    int last;
    do {
        last = b.need(1);
        int type = b.need(2);
        if (b.error) return false;
        if (type == 0) {
            b.buf = 0;
            b.count = 0;
            if (b.pos + 4 > inSize) return false;
            unsigned len = u16(in + b.pos), nlen = u16(in + b.pos + 2);
            b.pos += 4;
            if (len != (~nlen & 0xffff) || b.pos + len > inSize) return false;
            out.insert(out.end(), in + b.pos, in + b.pos + len);
            b.pos += len;
        } else if (type == 1) {
            if (!fixedBlock(b, out)) return false;
        } else if (type == 2) {
            if (!dynamicBlock(b, out)) return false;
        } else {
            return false;
        }
    } while (!last);
    return true;
}

bool list(const std::wstring& path, std::vector<Entry>& entries) {
    entries.clear();
    FILE* f = openFile(path);
    if (!f) return false;
    bool ok = false;
    long long len = fileLength(f);
    // The end-of-central-directory record is in the last 64 KB + 22 bytes.
    long long tail = len < 65557 ? len : 65557;
    std::vector<uint8_t> end(size_t(tail > 0 ? tail : 0));
    if (tail >= 22 && readAt(f, len - tail, end.data(), end.size())) {
        for (long long i = tail - 22; i >= 0; --i) {
            const uint8_t* e = end.data() + i;
            if (u32(e) != 0x06054b50) continue;
            uint16_t count = u16(e + 10);
            uint32_t cdSize = u32(e + 12), cdOffset = u32(e + 16);
            if (cdOffset == 0xffffffffu || (long long)cdOffset + cdSize > len) break;
            std::vector<uint8_t> cd(cdSize);
            if (!readAt(f, cdOffset, cd.data(), cd.size())) break;
            size_t p = 0;
            ok = true;
            for (uint16_t n = 0; n < count; ++n) {
                if (p + 46 > cd.size() || u32(cd.data() + p) != 0x02014b50) { ok = false; break; }
                const uint8_t* h = cd.data() + p;
                Entry en;
                en.method = u16(h + 10);
                en.compressedSize = u32(h + 20);
                en.size = u32(h + 24);
                uint16_t nameLen = u16(h + 28), extraLen = u16(h + 30), commentLen = u16(h + 32);
                en.localHeader = u32(h + 42);
                if (p + 46 + nameLen > cd.size()) { ok = false; break; }
                en.name.assign(reinterpret_cast<const char*>(h + 46), nameLen);
                entries.push_back(en);
                p += 46 + size_t(nameLen) + extraLen + commentLen;
            }
            break;
        }
    }
    std::fclose(f);
    return ok;
}

bool read(const std::wstring& path, const std::string& name, std::vector<uint8_t>& data) {
    std::vector<Entry> entries;
    if (!list(path, entries)) return false;
    const Entry* found = nullptr;
    for (const auto& e : entries)
        if (e.name == name) { found = &e; break; }
    if (!found || found->size > 512u * 1024 * 1024) return false;

    FILE* f = openFile(path);
    if (!f) return false;
    uint8_t local[30];
    bool ok = readAt(f, found->localHeader, local, 30) && u32(local) == 0x04034b50;
    std::vector<uint8_t> raw;
    if (ok) {
        long long start = (long long)found->localHeader + 30 + u16(local + 26) + u16(local + 28);
        raw.resize(found->compressedSize);
        ok = raw.empty() || readAt(f, start, raw.data(), raw.size());
    }
    std::fclose(f);
    if (!ok) return false;

    if (found->method == 0) {
        data = std::move(raw);
        return data.size() == found->size;
    }
    if (found->method == 8) return inflate(raw.data(), raw.size(), data, found->size) && data.size() == found->size;
    return false;
}

} // namespace zip
