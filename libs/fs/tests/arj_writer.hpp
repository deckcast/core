// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small ARJ writer for the tests and the benchmarks: the headers of TECHNOTE.TXT, stored files, method 1 (the LZH
/// block format of the UEFI specification, with fixed code lengths) and method 4. It is not an ARJ writer of dc_fs: it
/// writes only what the reader needs.

#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace dc::fs::test {

/// A file or folder of a test archive.
struct ArjItem {
    std::string name;       ///< The stored name (bytes as given; "\" for a DOS host).
    std::vector<u8> data;   ///< The data of a file.
    u8 method{1};           ///< 0 stored, 1 LZH, 4 fast.
    u8 type{0};             ///< 0 binary, 1 text, 3 folder.
    u8 host{2};             ///< The host OS: 0 MS-DOS, 2 UNIX.
    u8 flags{0x10};         ///< The arj flags.
    u32 stamp{1700000000};  ///< The time: POSIX seconds for UNIX, an MS-DOS date and time for the other hosts.
};

/// Writes bits, the highest bit of each byte first.
class ArjBitWriter {
public:
    /// Writes the low n bits of a value, the highest first.
    void put(u32 value, unsigned n) {
        for (unsigned k = n; k > 0; --k) {
            byte_ = static_cast<u8>((static_cast<u32>(byte_) << 1U) | ((value >> (k - 1)) & 1U));
            if (++count_ == 8) {
                out_.push_back(byte_);
                byte_ = 0;
                count_ = 0;
            }
        }
    }

    /// Fills the last byte with zeros and gives the bytes.
    std::vector<u8> finish() {
        if (count_ != 0) {
            put(0, 8 - count_);
        }
        return out_;
    }

private:
    std::vector<u8> out_;
    u8 byte_{0};
    unsigned count_{0};
};

/// One literal (distance 0) or string of the test encoders.
struct ArjToken {
    u32 value{0};     ///< The literal byte, or the string length.
    u32 distance{0};  ///< 0 for a literal, else the distance (1 or more).
};

/// Finds literals and strings (3 to max_length bytes, distance up to window) with a hash of 3 bytes.
inline std::vector<ArjToken> arj_tokens(const std::vector<u8>& data, usize max_length, usize window) {
    std::vector<ArjToken> out;
    std::vector<u32> head(1U << 15, 0xFFFFFFFF);
    const auto hash = [&](usize p) {
        return ((static_cast<u32>(data[p]) << 10) ^ (static_cast<u32>(data[p + 1]) << 5) ^ data[p + 2]) & 0x7FFFU;
    };
    usize pos = 0;
    while (pos < data.size()) {
        usize best = 0;
        usize dist = 0;
        if (pos + 3 <= data.size()) {
            const u32 h = hash(pos);
            const u32 cand = head[h];
            head[h] = static_cast<u32>(pos);
            if (cand != 0xFFFFFFFF && pos - cand <= window) {
                const usize max = std::min(max_length, data.size() - pos);
                while (best < max && data[cand + best] == data[pos + best]) {
                    ++best;
                }
                dist = pos - cand;
            }
        }
        if (best < 3) {
            out.push_back({data[pos], 0});
            ++pos;
            continue;
        }
        out.push_back({static_cast<u32>(best), static_cast<u32>(dist)});
        for (usize k = 1; k < best && pos + k + 3 <= data.size(); ++k) {
            head[hash(pos + k)] = static_cast<u32>(pos + k);
        }
        pos += best;
    }
    return out;
}

/// Gives code lengths that fill the code space for n symbols: the first symbols get one bit less than the others.
inline std::vector<u8> arj_full_lengths(usize n) {
    unsigned bits = 1;
    while ((usize{1} << bits) < n) {
        ++bits;
    }
    std::vector<u8> lengths(n, static_cast<u8>(bits));
    for (usize s = 0; s < (usize{1} << bits) - n; ++s) {
        lengths[s] = static_cast<u8>(bits - 1);
    }
    return lengths;
}

/// Gives the canonical codes of code lengths: shorter codes first, and by symbol within a length.
inline std::vector<u32> arj_codes(const std::vector<u8>& lengths) {
    std::array<u32, 18> count{};
    for (const u8 l : lengths) {
        ++count[l];
    }
    count[0] = 0;
    std::array<u32, 18> next{};
    u32 code = 0;
    for (usize l = 1; l <= 17; ++l) {
        code = (code + count[l - 1]) << 1;
        next[l] = code;
    }
    std::vector<u32> codes(lengths.size(), 0);
    for (usize s = 0; s < lengths.size(); ++s) {
        if (lengths[s] != 0) {
            codes[s] = next[lengths[s]]++;
        }
    }
    return codes;
}

/// Writes a code length of the Extra Set or the Position Set: 3 bits, or for 7 and more "111", "1"s and a "0".
inline void arj_small_length(ArjBitWriter& bits, u8 length) {
    if (length < 7) {
        bits.put(length, 3);
        return;
    }
    bits.put(7, 3);
    for (u8 k = 7; k < length; ++k) {
        bits.put(1, 1);
    }
    bits.put(0, 1);
}

/// Compresses data with method 1: blocks of up to 4000 symbols with fixed code lengths. The char code lengths use
/// the zero run codes for symbols that the block does not use.
inline std::vector<u8> arj_method1(const std::vector<u8>& data) {
    const auto tokens = arj_tokens(data, 256, 26624);
    const auto extra_lengths = arj_full_lengths(19);
    const auto extra_codes = arj_codes(extra_lengths);
    const auto position_lengths = arj_full_lengths(17);
    const auto position_codes = arj_codes(position_lengths);
    ArjBitWriter bits;
    for (usize first = 0; first < tokens.size(); first += 4000) {
        const usize last = std::min(tokens.size(), first + 4000);
        // The char code: the symbols that the block uses get full codes; the others get no code.
        std::vector<bool> used(510, false);
        for (usize t = first; t < last; ++t) {
            used[tokens[t].distance == 0 ? tokens[t].value : tokens[t].value - 3 + 256] = true;
        }
        std::vector<usize> symbols;
        for (usize s = 0; s < 510; ++s) {
            if (used[s]) {
                symbols.push_back(s);
            }
        }
        for (usize s = 509; symbols.size() < 2; --s) {
            if (!used[s]) {
                symbols.push_back(s);
            }
        }
        std::sort(symbols.begin(), symbols.end());
        const auto shape = arj_full_lengths(symbols.size());
        std::vector<u8> char_lengths(510, 0);
        for (usize i = 0; i < symbols.size(); ++i) {
            char_lengths[symbols[i]] = shape[i];
        }
        const auto char_codes = arj_codes(char_lengths);
        usize size = 510;
        while (size > 0 && char_lengths[size - 1] == 0) {
            --size;
        }
        bits.put(static_cast<u32>(last - first), 16);
        bits.put(19, 5);
        for (usize i = 0; i < 19; ++i) {
            arj_small_length(bits, extra_lengths[i]);
            if (i == 2) {
                bits.put(0, 2);
            }
        }
        bits.put(static_cast<u32>(size), 9);
        const auto extra = [&](u32 c) { bits.put(extra_codes[c], extra_lengths[c]); };
        for (usize i = 0; i < size;) {
            if (char_lengths[i] != 0) {
                extra(char_lengths[i] + 2U);
                ++i;
                continue;
            }
            usize run = 0;
            while (i + run < size && char_lengths[i + run] == 0) {
                ++run;
            }
            if (run <= 2) {
                extra(0);
                ++i;
            } else if (run == 19) {
                extra(0);  // 19 zeros are "0" and a run of 18 ("1 + 18" in the UEFI specification).
                ++i;
            } else if (run < 20) {
                extra(1);
                bits.put(static_cast<u32>(run - 3), 4);
                i += run;
            } else {
                extra(2);
                bits.put(static_cast<u32>(run - 20), 9);
                i += run;
            }
        }
        bits.put(17, 5);
        for (usize i = 0; i < 17; ++i) {
            arj_small_length(bits, position_lengths[i]);
        }
        for (usize t = first; t < last; ++t) {
            const ArjToken& tok = tokens[t];
            if (tok.distance == 0) {
                bits.put(char_codes[tok.value], char_lengths[tok.value]);
                continue;
            }
            const u32 c = tok.value - 3 + 256;
            bits.put(char_codes[c], char_lengths[c]);
            const u32 v = tok.distance - 1;
            u32 p = 0;
            while ((v >> p) != 0) {
                ++p;
            }
            bits.put(position_codes[p], position_lengths[p]);
            if (p > 1) {
                bits.put(v & ((1U << (p - 1)) - 1), p - 1);
            }
        }
    }
    return bits.finish();
}

/// Compresses data with method 4: a "0" and 8 bits for a literal; unary-coded lengths and distances for strings.
inline std::vector<u8> arj_method4(const std::vector<u8>& data) {
    const auto tokens = arj_tokens(data, 256, 15872);
    ArjBitWriter bits;
    for (const ArjToken& t : tokens) {
        if (t.distance == 0) {
            bits.put(0, 1);
            bits.put(t.value, 8);
            continue;
        }
        unsigned k = 1;
        while (k < 7 && t.value - 2 >= (1U << (k + 1)) - 1) {
            ++k;
        }
        for (unsigned i = 0; i < k; ++i) {
            bits.put(1, 1);
        }
        if (k < 7) {
            bits.put(0, 1);
        }
        bits.put(t.value - 2 - ((1U << k) - 1), k);
        const u32 v = t.distance - 1;
        unsigned j = 0;
        while (j < 4 && v >= (1U << (10 + j)) - 512) {
            ++j;
        }
        for (unsigned i = 0; i < j; ++i) {
            bits.put(1, 1);
        }
        if (j < 4) {
            bits.put(0, 1);
        }
        bits.put(v - ((1U << (9 + j)) - 512), 9 + j);
    }
    return bits.finish();
}

/// Appends a little-endian value of n bytes.
inline void arj_put(std::vector<u8>& out, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}

/// Appends a header: the id, the size, the basic header, its CRC-32 and an empty extended header.
inline void arj_header(std::vector<u8>& out, const std::vector<u8>& basic) {
    out.push_back(0x60);
    out.push_back(0xEA);
    arj_put(out, basic.size(), 2);
    out.insert(out.end(), basic.begin(), basic.end());
    cd::Crc32 crc;
    crc.update(basic);
    arj_put(out, crc.value(), 4);
    arj_put(out, 0, 2);
}

/// Makes an ARJ archive of the items. main_flags are the arj flags of the main header.
inline std::vector<u8> make_arj(const std::vector<ArjItem>& items, u8 main_flags = 0x10) {
    std::vector<u8> out;
    std::vector<u8> main{30, 11, 1, 2, main_flags, 0, 2, 0};
    arj_put(main, 1700000000, 4);
    arj_put(main, 1700000000, 4);
    arj_put(main, 0, 4);
    arj_put(main, 0, 4);
    arj_put(main, 0, 2);
    arj_put(main, 0, 2);
    main.push_back(0);
    main.push_back(0);
    for (const char c : std::string("test.arj")) {
        main.push_back(static_cast<u8>(c));
    }
    main.push_back(0);
    main.push_back(0);
    arj_header(out, main);
    for (const auto& item : items) {
        std::vector<u8> packed = item.method == 0   ? item.data
                                 : item.method == 4 ? arj_method4(item.data)
                                                    : arj_method1(item.data);
        if (item.type == 3) {
            packed.clear();
        }
        cd::Crc32 crc;
        crc.update(item.data);
        std::vector<u8> basic{30, 11, 1, item.host, item.flags, item.method, item.type, 0};
        arj_put(basic, item.stamp, 4);
        arj_put(basic, packed.size(), 4);
        arj_put(basic, item.type == 3 ? 0 : item.data.size(), 4);
        arj_put(basic, item.type == 3 ? 0 : crc.value(), 4);
        arj_put(basic, 0, 2);
        arj_put(basic, item.type == 3 ? 040755 : 0644, 2);
        basic.push_back(0);
        basic.push_back(0);
        for (const char c : item.name) {
            basic.push_back(static_cast<u8>(c));
        }
        basic.push_back(0);
        basic.push_back(0);
        arj_header(out, basic);
        out.insert(out.end(), packed.begin(), packed.end());
    }
    out.push_back(0x60);
    out.push_back(0xEA);
    arj_put(out, 0, 2);
    return out;
}

}  // namespace dc::fs::test
