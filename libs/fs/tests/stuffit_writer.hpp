// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small StuffIt writer for the tests and the benchmarks, from the public format write-ups of the XADMaster wiki:
/// archives of the old format and of StuffIt 5, and compressors for method 1 (RLE90), method 3 (Huffman, with a tree
/// that the test gives) and method 13 (LZSS with the predefined codes). It is not a StuffIt writer of dc_fs: it writes
/// only what the reader needs.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::test {

namespace stuffit_tables {
#include "../src/stuffit_tables.inc"
}  // namespace stuffit_tables

/// Gives the CRC-16 that StuffIt uses (polynomial 0x8005, low bit first, start 0).
inline u16 sit_crc16(std::span<const u8> bytes) {
    u16 crc = 0;
    for (const u8 b : bytes) {
        crc ^= b;
        for (int k = 0; k < 8; ++k) {
            crc = static_cast<u16>((crc & 1) != 0 ? (crc >> 1) ^ 0xA001 : crc >> 1);
        }
    }
    return crc;
}

/// Writes a big-endian value of n bytes at a position.
inline void sit_put(std::vector<u8>& out, usize at, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        out[at + i] = static_cast<u8>(value >> (8 * (n - 1 - i)));
    }
}

/// Compresses bytes with method 1 (RLE90): a run of 3 to 255 bytes becomes the byte, 0x90 and the count, and the byte
/// 0x90 becomes 0x90 0x00.
inline std::vector<u8> sit_rle90(std::span<const u8> in) {
    std::vector<u8> out;
    for (usize i = 0; i < in.size();) {
        usize run = 1;
        while (i + run < in.size() && in[i + run] == in[i] && run < 255) {
            ++run;
        }
        out.push_back(in[i]);
        if (in[i] == 0x90) {
            out.push_back(0x00);
        }
        if (run >= 3) {
            out.push_back(0x90);
            out.push_back(static_cast<u8>(run));
        } else {
            run = 1;
        }
        i += run;
    }
    return out;
}

/// Writes bits most significant bit first (method 3).
class SitMsbWriter {
public:
    /// Writes the low n bits of a value, highest bit first.
    void put(u32 value, unsigned n) {
        for (unsigned k = n; k-- > 0;) {
            bit((value >> k) & 1U);
        }
    }
    /// Gives the bytes; the last byte is padded with zero bits.
    [[nodiscard]] std::vector<u8> bytes() const { return out_; }

private:
    /// Writes one bit.
    void bit(u32 b) {
        if (count_ % 8 == 0) {
            out_.push_back(0);
        }
        out_.back() = static_cast<u8>(out_.back() | (b << (7 - count_ % 8)));
        ++count_;
    }

    std::vector<u8> out_;
    usize count_{0};
};

/// Compresses bytes with method 3 and a tree of three leaves: branch, leaf a (code 0), branch, leaf b (code 10), leaf
/// c (code 11). The input must have only the bytes a, b and c.
inline std::vector<u8> sit_huffman_abc(std::span<const u8> in, u8 a, u8 b, u8 c) {
    SitMsbWriter w;
    w.put(0, 1);
    w.put(1, 1);
    w.put(a, 8);
    w.put(0, 1);
    w.put(1, 1);
    w.put(b, 8);
    w.put(1, 1);
    w.put(c, 8);
    for (const u8 x : in) {
        if (x == a) {
            w.put(0, 1);
        } else if (x == b) {
            w.put(2, 2);
        } else {
            w.put(3, 2);
        }
    }
    return w.bytes();
}

/// Writes bits least significant bit first (method 13).
class SitLsbWriter {
public:
    /// Writes the low n bits of a value, lowest bit first.
    void put(u32 value, unsigned n) {
        for (unsigned k = 0; k < n; ++k) {
            bit((value >> k) & 1U);
        }
    }
    /// Writes a code of a canonical prefix code: the highest bit of the 32-bit code first.
    void code(u32 code, int length) {
        for (int k = 0; k < length; ++k) {
            bit((code >> (31 - k)) & 1U);
        }
    }
    /// Gives the bytes; the last byte is padded with zero bits.
    [[nodiscard]] std::vector<u8> bytes() const { return out_; }

private:
    /// Writes one bit.
    void bit(u32 b) {
        if (count_ % 8 == 0) {
            out_.push_back(0);
        }
        out_.back() = static_cast<u8>(out_.back() | (b << (count_ % 8)));
        ++count_;
    }

    std::vector<u8> out_;
    usize count_{0};
};

/// The codes of a canonical prefix code, from code lengths: ascending length and value, 32-bit codes.
struct SitCode {
    std::vector<u32> codes;    ///< The 32-bit code of each value.
    std::vector<int> lengths;  ///< The length of each value; 0 is a value with no code.

    /// Builds the codes from lengths.
    explicit SitCode(std::span<const int> l) : codes(l.size(), 0), lengths(l.begin(), l.end()) {
        u64 next = 0;
        for (int length = 1; length <= 32; ++length) {
            for (usize i = 0; i < l.size(); ++i) {
                if (l[i] == length) {
                    codes[i] = static_cast<u32>(next);
                    next += u64{1} << (32 - length);
                }
            }
        }
    }
};

/// Compresses bytes with method 13 and a predefined code set (1 to 5): greedy LZSS with matches of 3 to 1088 bytes at
/// most window bytes back. The offset code of the set limits the window.
inline std::vector<u8> sit_method13(std::span<const u8> in, unsigned set = 1, usize window = 1024) {
    const auto& t = stuffit_tables::kPredefined13[set - 1];
    const SitCode first(t.first);
    const SitCode second(t.second);
    const SitCode offsets(t.offsets);
    const usize max_offset = (usize{1} << (offsets.lengths.size() - 1)) - 1;
    window = (std::min)(window, max_offset + 1);
    SitLsbWriter w;
    std::vector<usize> last(1U << 16, ~usize{0});
    const SitCode* literal = &first;
    for (usize i = 0; i < in.size();) {
        usize best = 0;
        usize from = 0;
        if (i + 3 <= in.size()) {
            const usize key = (usize{in[i]} << 8 ^ usize{in[i + 1]} << 4 ^ in[i + 2]) & 0xFFFF;
            const usize candidate = last[key];
            last[key] = i;
            if (candidate != ~usize{0} && i - candidate <= window) {
                while (best < 1088 && i + best < in.size() && in[candidate + best] == in[i + best]) {
                    ++best;
                }
                from = candidate;
            }
        }
        if (best < 3) {
            w.code(literal->codes[in[i]], literal->lengths[in[i]]);
            literal = &first;
            ++i;
            continue;
        }
        if (best <= 64) {
            const usize v = best + 253;
            w.code(literal->codes[v], literal->lengths[v]);
        } else {
            w.code(literal->codes[318], literal->lengths[318]);
            w.put(static_cast<u32>(best - 65), 10);
        }
        const usize offset = i - from - 1;
        unsigned n = 0;
        while ((offset >> n) != 0) {
            ++n;
        }
        w.code(offsets.codes[n], offsets.lengths[n]);
        if (n > 1) {
            w.put(static_cast<u32>(offset & ((usize{1} << (n - 1)) - 1)), n - 1);
        }
        literal = &second;
        i += best;
    }
    w.code(literal->codes[320], literal->lengths[320]);
    std::vector<u8> out{static_cast<u8>(set << 4)};
    const auto bits = w.bytes();
    out.insert(out.end(), bits.begin(), bits.end());
    return out;
}

/// One fork of an entry of a test archive.
struct SitFork {
    u8 method{0};            ///< The compression method; bit 4 is the encryption flag.
    std::vector<u8> plain;   ///< The bytes of the fork.
    std::vector<u8> packed;  ///< The compressed bytes (the plain bytes for method 0 when empty).
};

/// A file or a folder of a test archive.
struct SitItem {
    std::string name;             ///< The name (Mac Roman for the old format; the bytes are written as given).
    int kind{0};                  ///< 0 a file, 1 the start of a folder, 2 the end of a folder (old format).
    SitFork data;                 ///< The data fork.
    SitFork resource;             ///< The resource fork.
    std::string type{"TEXT"};     ///< The Finder type.
    std::string creator{"ttxt"};  ///< The Finder creator.
    u32 modified{0xE0000000};     ///< The modification time, in seconds since 1904.
};

/// Gives the compressed bytes of a fork.
inline const std::vector<u8>& sit_packed(const SitFork& f) {
    return f.packed.empty() && (f.method & 0x0F) == 0 ? f.plain : f.packed;
}

/// Writes an archive of the old format ("SIT!").
inline std::vector<u8> make_classic_sit(const std::vector<SitItem>& items) {
    std::vector<u8> out(22, 0);
    std::memcpy(out.data(), "SIT!", 4);
    std::memcpy(out.data() + 10, "rLau", 4);
    out[14] = 1;
    u16 count = 0;
    for (const SitItem& item : items) {
        std::vector<u8> h(112, 0);
        const auto& rp = sit_packed(item.resource);
        const auto& dp = sit_packed(item.data);
        h[0] = item.kind == 1 ? 32 : item.kind == 2 ? 33 : item.resource.method;
        h[1] = item.kind == 1 ? 32 : item.kind == 2 ? 33 : item.data.method;
        h[2] = static_cast<u8>(item.name.size());
        std::memcpy(&h[3], item.name.data(), item.name.size());
        std::memcpy(&h[66], item.type.data(), 4);
        std::memcpy(&h[70], item.creator.data(), 4);
        sit_put(h, 76, item.modified, 4);
        sit_put(h, 80, item.modified, 4);
        if (item.kind == 0) {
            sit_put(h, 84, item.resource.plain.size(), 4);
            sit_put(h, 88, item.data.plain.size(), 4);
            sit_put(h, 92, rp.size(), 4);
            sit_put(h, 96, dp.size(), 4);
            sit_put(h, 100, sit_crc16(item.resource.plain), 2);
            sit_put(h, 102, sit_crc16(item.data.plain), 2);
        }
        sit_put(h, 110, sit_crc16(std::span<const u8>(h).first(110)), 2);
        out.insert(out.end(), h.begin(), h.end());
        if (item.kind == 0) {
            out.insert(out.end(), rp.begin(), rp.end());
            out.insert(out.end(), dp.begin(), dp.end());
        }
        count = static_cast<u16>(count + (item.kind == 2 ? 0 : 1));
    }
    sit_put(out, 4, count, 2);
    sit_put(out, 6, out.size(), 4);
    return out;
}

/// A file or a folder of a StuffIt 5 test archive. Folders come before their files; parent is the index of the folder
/// in the list, or -1 for the top level.
struct Sit5Item {
    SitItem item;    ///< The name, the forks and the Finder facts (kind 1 for a folder).
    int parent{-1};  ///< The index of the parent folder, or -1.
};

/// Writes a StuffIt 5 archive with version 1 entries.
inline std::vector<u8> make_sit5(const std::vector<Sit5Item>& items) {
    std::vector<u8> out(100, 0);
    const char* magic = "StuffIt (c)1997-2001 Aladdin Systems, Inc., http://www.aladdinsys.com/StuffIt/\r\n";
    std::memcpy(out.data(), magic, (std::min<usize>)(std::strlen(magic), 80));
    out[82] = 5;
    std::vector<usize> offsets;
    u16 top = 0;
    for (const Sit5Item& entry : items) {
        const SitItem& item = entry.item;
        const bool folder = item.kind == 1;
        const usize at = out.size();
        offsets.push_back(at);
        top = static_cast<u16>(top + (entry.parent < 0 ? 1 : 0));
        std::vector<u8> h(48 + item.name.size(), 0);
        sit_put(h, 0, 0xA5A5A5A5, 4);
        h[4] = 1;
        sit_put(h, 6, h.size(), 2);
        h[9] = folder ? 0x40 : static_cast<u8>((item.data.method & 0x10) != 0 ? 0x20 : 0);
        sit_put(h, 10, item.modified, 4);
        sit_put(h, 14, item.modified, 4);
        sit_put(h, 26, entry.parent < 0 ? 0 : offsets[static_cast<usize>(entry.parent)], 4);
        sit_put(h, 30, item.name.size(), 2);
        const auto& dp = sit_packed(item.data);
        const auto& rp = sit_packed(item.resource);
        if (!folder) {
            sit_put(h, 34, item.data.plain.size(), 4);
            sit_put(h, 38, dp.size(), 4);
            sit_put(h, 42, item.data.method == 15 ? 0 : sit_crc16(item.data.plain), 2);
            h[46] = static_cast<u8>(item.data.method & 0x0F);
        }
        std::memcpy(&h[48], item.name.data(), item.name.size());
        sit_put(h, 32, sit_crc16(h), 2);
        out.insert(out.end(), h.begin(), h.end());
        const bool resource = !folder && !item.resource.plain.empty();
        std::vector<u8> s(36 + (resource ? 14 : 0), 0);
        sit_put(s, 0, resource ? 1 : 0, 2);
        std::memcpy(&s[4], item.type.data(), 4);
        std::memcpy(&s[8], item.creator.data(), 4);
        if (resource) {
            sit_put(s, 36, item.resource.plain.size(), 4);
            sit_put(s, 40, rp.size(), 4);
            sit_put(s, 44, sit_crc16(item.resource.plain), 2);
            s[48] = item.resource.method;
        }
        out.insert(out.end(), s.begin(), s.end());
        if (resource) {
            out.insert(out.end(), rp.begin(), rp.end());
        }
        if (!folder) {
            out.insert(out.end(), dp.begin(), dp.end());
        }
    }
    sit_put(out, 84, out.size(), 4);
    sit_put(out, 88, 100, 4);
    sit_put(out, 92, top, 2);
    return out;
}

}  // namespace dc::fs::test
