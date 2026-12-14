// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small CHM writer for the tests and the benchmarks, from Russotto's description of the CHM format and from the LZX
/// description of [MS-PATCH]. It writes an ITSF version 3 file with one directory level of PMGL chunks, an uncompressed
/// section and an "MSCompressed" section. Its LZX encoder writes each frame as one block: verbatim, aligned offset and
/// uncompressed blocks in turn, with matches that use the three repeated offsets, and with E8 translation when asked.
/// It is not a CHM writer of dc_fs: it writes only what the reader needs.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// A file or folder of a test CHM file.
struct ChmItem {
    std::string path;       ///< The path, with "/" between the parts, without "/" at the start.
    std::vector<u8> data;   ///< The data of a file.
    bool compressed{true};  ///< Put the file in the compressed section.
    bool folder{false};     ///< A folder entry.
};

/// The settings of the compressed section.
struct ChmSettings {
    unsigned window_bits{16};  ///< The LZX window: 2^15 to 2^21 bytes.
    u32 interval_frames{2};    ///< The frames of 32 KB from one reset point to the next.
    u32 e8_size{0};            ///< The E8 translation size, or 0 for no E8 translation.
};

/// Writes bits in 16-bit little-endian words, the first bit in the most significant bit of a word.
class LzxBitWriter {
public:
    /// Writes the low n bits of a value, the most significant bit first.
    void put(u32 value, unsigned n) {
        for (unsigned k = n; k > 0; --k) {
            word_ = static_cast<u16>((static_cast<u32>(word_) << 1U) | ((value >> (k - 1)) & 1U));
            if (++count_ == 16) {
                flush();
            }
        }
    }

    /// Writes zero bits up to the end of the word.
    void align() {
        if (count_ != 0) {
            put(0, 16 - count_);
        }
    }

    /// Tells the bits in the word that is not full.
    [[nodiscard]] unsigned pending() const noexcept { return count_; }

    /// Gives the bytes (call align() first for a whole word).
    std::vector<u8>& bytes() noexcept { return out_; }

private:
    /// Appends the word.
    void flush() {
        out_.push_back(static_cast<u8>(word_));
        out_.push_back(static_cast<u8>(word_ >> 8));
        word_ = 0;
        count_ = 0;
    }

    std::vector<u8> out_;
    u16 word_{0};
    unsigned count_{0};
};

/// Gives code lengths that fill the code space for n symbols: the first symbols get one bit less than the others.
inline std::vector<u8> lzx_full_lengths(usize n) {
    unsigned bits = 1;
    while ((usize{1} << bits) < n) {
        ++bits;
    }
    const usize shorter = (usize{1} << bits) - n;
    std::vector<u8> lengths(n, static_cast<u8>(bits));
    for (usize s = 0; s < shorter && s < n; ++s) {
        lengths[s] = static_cast<u8>(bits - 1);
    }
    return lengths;
}

/// Gives the canonical codes of code lengths.
inline std::vector<u32> lzx_codes(const std::vector<u8>& lengths) {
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

/// The LZX encoder of the writer.
class LzxTestEncoder {
public:
    /// Sets the window and the trees.
    explicit LzxTestEncoder(const ChmSettings& settings) : settings_(settings) {
        const usize slots = settings.window_bits == 15   ? 30
                            : settings.window_bits == 16 ? 32
                            : settings.window_bits == 17 ? 34
                            : settings.window_bits == 18 ? 36
                            : settings.window_bits == 19 ? 38
                            : settings.window_bits == 20 ? 42
                                                         : 50;
        slots_ = slots;
        u32 base = 0;
        for (usize s = 0; s < 52; ++s) {
            footer_[s] = static_cast<u8>(s < 4 ? 0 : std::min<usize>((s - 2) / 2, 17));
            base_[s] = base;
            base += u32{1} << footer_[s];
        }
        main_lengths_ = lzx_full_lengths(256 + 8 * slots);
        length_lengths_ = lzx_full_lengths(249);
        pre_lengths_ = lzx_full_lengths(20);
        aligned_lengths_ = lzx_full_lengths(8);
        main_codes_ = lzx_codes(main_lengths_);
        length_codes_ = lzx_codes(length_lengths_);
        pre_codes_ = lzx_codes(pre_lengths_);
        aligned_codes_ = lzx_codes(aligned_lengths_);
    }

    /// Compresses the section. Gives the compressed bytes and the compressed offset of each frame (and of the end).
    std::pair<std::vector<u8>, std::vector<u64>> encode(const std::vector<u8>& data) {
        std::vector<u64> resets;
        const usize frames = (data.size() + 32767) / 32768;
        for (usize f = 0; f < frames; f += settings_.interval_frames) {
            const usize first = f * 32768;
            const usize last = std::min(data.size(), (f + settings_.interval_frames) * 32768);
            std::vector<u8> span(data.begin() + static_cast<std::ptrdiff_t>(first),
                                 data.begin() + static_cast<std::ptrdiff_t>(last));
            // A reset point: new trees, new repeated offsets and a new E8 header.
            r_ = {1, 1, 1};
            std::fill(prev_main_.begin(), prev_main_.end(), u8{0});
            prev_main_.resize(main_lengths_.size(), 0);
            prev_length_.assign(249, 0);
            if (settings_.e8_size != 0) {
                for (usize at = 0; at < span.size(); at += 32768) {
                    e8_forward(span, at, std::min<usize>(32768, span.size() - at));
                }
            }
            resets.push_back(bits_.bytes().size());
            bits_.put(settings_.e8_size != 0 ? 1 : 0, 1);
            if (settings_.e8_size != 0) {
                bits_.put(settings_.e8_size >> 16, 16);
                bits_.put(settings_.e8_size & 0xFFFFU, 16);
            }
            for (usize at = 0; at < span.size(); at += 32768) {
                if (at != 0) {
                    resets.push_back(bits_.bytes().size());
                }
                const usize n = std::min<usize>(32768, span.size() - at);
                const int type = static_cast<int>((first + at) / 32768 % 3);
                if (type == 2) {
                    stored_block(span, at, n);
                } else {
                    coded_block(span, at, n, type == 1);
                }
                bits_.align();
            }
        }
        resets.push_back(bits_.bytes().size());
        return {std::move(bits_.bytes()), std::move(resets)};
    }

private:
    /// Changes the displacement after each E8 byte of a frame into an absolute target ([MS-PATCH] 2.2.2).
    void e8_forward(std::vector<u8>& span, usize at, usize n) const {
        if (n <= 10) {
            return;
        }
        for (usize i = 0; i < n - 10; ++i) {
            u8* p = &span[at + i];
            if (p[0] != 0xE8) {
                continue;
            }
            const s64 current = static_cast<s64>(at + i);
            const s64 displacement = static_cast<s32>(static_cast<u32>(p[1]) | (static_cast<u32>(p[2]) << 8) |
                                                      (static_cast<u32>(p[3]) << 16) | (static_cast<u32>(p[4]) << 24));
            s64 target = current + displacement;
            const s64 size = settings_.e8_size;
            if (target >= 0 && target < size + current) {
                if (target >= size) {
                    target = displacement - size;
                }
                const u32 t = static_cast<u32>(target);
                p[1] = static_cast<u8>(t);
                p[2] = static_cast<u8>(t >> 8);
                p[3] = static_cast<u8>(t >> 16);
                p[4] = static_cast<u8>(t >> 24);
            }
            i += 4;
        }
    }

    /// Writes the block type and the 24-bit size.
    void block_header(int type, usize n) {
        bits_.put(static_cast<u32>(type), 3);
        bits_.put(static_cast<u32>(n >> 16) & 0xFFU, 8);
        bits_.put(static_cast<u32>(n >> 8) & 0xFFU, 8);
        bits_.put(static_cast<u32>(n) & 0xFFU, 8);
    }

    /// Writes an uncompressed block: padding to a word (1 to 16 bits), R0 to R2, the bytes and a pad byte.
    void stored_block(const std::vector<u8>& span, usize at, usize n) {
        block_header(3, n);
        if (bits_.pending() == 0) {
            bits_.put(0, 16);
        } else {
            bits_.align();
        }
        auto& out = bits_.bytes();
        for (const u32 r : r_) {
            for (usize k = 0; k < 4; ++k) {
                out.push_back(static_cast<u8>(r >> (8 * k)));
            }
        }
        out.insert(out.end(), span.begin() + static_cast<std::ptrdiff_t>(at),
                   span.begin() + static_cast<std::ptrdiff_t>(at + n));
        if (n % 2 != 0) {
            out.push_back(0);
        }
    }

    /// Writes a pretree and the lengths of the elements first to last as changes from the previous lengths, with the
    /// run codes 17, 18 and 19.
    void put_lengths(const std::vector<u8>& lengths, std::vector<u8>& prev, usize first, usize last) {
        for (const u8 l : pre_lengths_) {
            bits_.put(l, 4);
        }
        const auto code = [&](u32 c) { bits_.put(pre_codes_[c], pre_lengths_[c]); };
        usize x = first;
        while (x < last) {
            usize run = 1;
            while (x + run < last && lengths[x + run] == lengths[x]) {
                ++run;
            }
            if (lengths[x] == 0 && run >= 20) {
                run = std::min<usize>(run, 51);
                code(18);
                bits_.put(static_cast<u32>(run - 20), 5);
            } else if (lengths[x] == 0 && run >= 4) {
                run = std::min<usize>(run, 19);
                code(17);
                bits_.put(static_cast<u32>(run - 4), 4);
            } else if (run >= 4) {
                run = std::min<usize>(run, 5);
                code(19);
                bits_.put(static_cast<u32>(run - 4), 1);
                code(static_cast<u32>((prev[x] + 17 - lengths[x]) % 17));
            } else {
                run = 1;
                code(static_cast<u32>((prev[x] + 17 - lengths[x]) % 17));
            }
            std::fill_n(prev.begin() + static_cast<std::ptrdiff_t>(x), run, lengths[x]);
            x += run;
        }
    }

    /// Gives the length of the match of the bytes at pos with the bytes offset bytes before it, up to max.
    static usize match_length(const std::vector<u8>& span, usize pos, usize offset, usize max) {
        usize n = 0;
        while (n < max && span[pos + n] == span[pos + n - offset]) {
            ++n;
        }
        return n;
    }

    /// Writes a verbatim or aligned offset block: the trees and the literals and matches of one frame.
    void coded_block(const std::vector<u8>& span, usize at, usize n, bool aligned) {
        block_header(aligned ? 2 : 1, n);
        if (aligned) {
            for (const u8 l : aligned_lengths_) {
                bits_.put(l, 3);
            }
        }
        put_lengths(main_lengths_, prev_main_, 0, 256);
        put_lengths(main_lengths_, prev_main_, 256, main_lengths_.size());
        put_lengths(length_lengths_, prev_length_, 0, 249);
        const usize window = (usize{1} << settings_.window_bits) - 3;
        std::vector<u32> head(1U << 15, 0xFFFFFFFF);
        const auto hash = [&](usize p) {
            return ((static_cast<u32>(span[p]) << 10) ^ (static_cast<u32>(span[p + 1]) << 5) ^ span[p + 2]) & 0x7FFFU;
        };
        // The earlier bytes of the interval are in the window.
        for (usize p = at >= 4096 ? at - 4096 : 0; p + 2 < at; ++p) {
            head[hash(p)] = static_cast<u32>(p);
        }
        usize pos = at;
        const usize end = at + n;
        while (pos < end) {
            const usize max = std::min<usize>(257, end - pos);
            usize best = 0;
            usize best_offset = 0;
            if (max >= 3) {
                for (const u32 r : r_) {
                    if (r <= pos && r <= window) {
                        const usize l = match_length(span, pos, r, max);
                        if (l > best) {
                            best = l;
                            best_offset = r;
                        }
                    }
                }
                const u32 h = hash(pos);
                const u32 cand = head[h];
                head[h] = static_cast<u32>(pos);
                if (cand != 0xFFFFFFFF && pos - cand <= window) {
                    const usize l = match_length(span, pos, pos - cand, max);
                    if (l > best + 1) {
                        best = l;
                        best_offset = pos - cand;
                    }
                }
            }
            if (best < 3) {
                bits_.put(main_codes_[span[pos]], main_lengths_[span[pos]]);
                ++pos;
                continue;
            }
            put_match(static_cast<u32>(best_offset), best, aligned);
            for (usize k = 1; k < best && pos + k + 2 < end; ++k) {
                head[hash(pos + k)] = static_cast<u32>(pos + k);
            }
            pos += best;
        }
    }

    /// Writes one match: the main element, the length footer, and the position footer.
    void put_match(u32 offset, usize length, bool aligned) {
        u32 slot = 0;
        u32 footer = 0;
        if (offset == r_[0]) {
            slot = 0;
        } else if (offset == r_[1]) {
            slot = 1;
            std::swap(r_[0], r_[1]);
        } else if (offset == r_[2]) {
            slot = 2;
            std::swap(r_[0], r_[2]);
        } else {
            const u32 formatted = offset + 2;
            slot = 3;
            while (slot + 1 < slots_ && base_[slot + 1] <= formatted) {
                ++slot;
            }
            footer = formatted - base_[slot];
            r_[2] = r_[1];
            r_[1] = r_[0];
            r_[0] = offset;
        }
        const u32 header = length <= 8 ? static_cast<u32>(length - 2) : 7;
        const u32 element = 256 + slot * 8 + header;
        bits_.put(main_codes_[element], main_lengths_[element]);
        if (header == 7) {
            const usize l = length - 9;
            bits_.put(length_codes_[l], length_lengths_[l]);
        }
        if (slot >= 3) {
            const unsigned bits = footer_[slot];
            if (aligned && bits >= 3) {
                bits_.put(footer >> 3, bits - 3);
                bits_.put(aligned_codes_[footer & 7U], aligned_lengths_[footer & 7U]);
            } else {
                bits_.put(footer, bits);
            }
        }
    }

    ChmSettings settings_;
    usize slots_{32};
    std::array<u32, 52> base_{};
    std::array<u8, 52> footer_{};
    std::vector<u8> main_lengths_, length_lengths_, pre_lengths_, aligned_lengths_;
    std::vector<u32> main_codes_, length_codes_, pre_codes_, aligned_codes_;
    std::vector<u8> prev_main_, prev_length_;
    std::array<u32, 3> r_{1, 1, 1};
    LzxBitWriter bits_;
};

/// Appends a little-endian value of n bytes.
inline void chm_put(std::vector<u8>& out, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}

/// Appends an ENCINT: 7 bits in each byte, the most significant group first.
inline void chm_encint(std::vector<u8>& out, u64 value) {
    std::vector<u8> groups;
    do {
        groups.push_back(static_cast<u8>(value & 0x7FU));
        value >>= 7;
    } while (value != 0);
    for (usize i = groups.size(); i > 0; --i) {
        out.push_back(static_cast<u8>(groups[i - 1] | (i > 1 ? 0x80U : 0U)));
    }
}

/// Makes a CHM file of the items.
inline std::vector<u8> make_chm(const std::vector<ChmItem>& items, const ChmSettings& settings = {}) {
    struct Entry {
        std::string name;
        u64 section;
        u64 offset;
        u64 length;
    };
    std::vector<Entry> entries;
    std::vector<u8> plain;
    std::vector<u8> section;
    for (const auto& item : items) {
        if (item.folder) {
            entries.push_back({"/" + item.path + "/", 0, 0, 0});
        } else if (item.compressed) {
            entries.push_back({"/" + item.path, 1, section.size(), item.data.size()});
            section.insert(section.end(), item.data.begin(), item.data.end());
        } else {
            entries.push_back({"/" + item.path, 0, plain.size(), item.data.size()});
            plain.insert(plain.end(), item.data.begin(), item.data.end());
        }
    }
    const auto add_plain = [&](const std::string& name, const std::vector<u8>& bytes) {
        entries.push_back({name, 0, plain.size(), bytes.size()});
        plain.insert(plain.end(), bytes.begin(), bytes.end());
    };
    std::vector<u8> names;
    chm_put(names, 0, 2);
    chm_put(names, 2, 2);
    for (const std::string n : {"Uncompressed", "MSCompressed"}) {
        chm_put(names, n.size(), 2);
        for (const char c : n) {
            chm_put(names, static_cast<u8>(c), 2);
        }
        chm_put(names, 0, 2);
    }
    names[0] = static_cast<u8>(names.size() / 2);
    add_plain("::DataSpace/NameList", names);
    if (!section.empty()) {
        auto [packed, resets] = LzxTestEncoder(settings).encode(section);
        std::vector<u8> control;
        chm_put(control, 6, 4);
        control.insert(control.end(), {'L', 'Z', 'X', 'C'});
        chm_put(control, 2, 4);
        chm_put(control, settings.interval_frames, 4);
        chm_put(control, (u64{1} << settings.window_bits) / 32768, 4);
        chm_put(control, 1, 4);
        chm_put(control, 0, 4);
        add_plain("::DataSpace/Storage/MSCompressed/ControlData", control);
        std::vector<u8> table;
        chm_put(table, 2, 4);
        chm_put(table, resets.size(), 4);
        chm_put(table, 8, 4);
        chm_put(table, 0x28, 4);
        chm_put(table, section.size(), 8);
        chm_put(table, packed.size(), 8);
        chm_put(table, 32768, 8);
        for (const u64 r : resets) {
            chm_put(table, r, 8);
        }
        add_plain(
            "::DataSpace/Storage/MSCompressed/Transform/{7FC28940-9D31-11D0-9B27-00A0C91E9C7C}/InstanceData/"
            "ResetTable",
            table);
        add_plain("::DataSpace/Storage/MSCompressed/Content", packed);
        std::vector<u8> span;
        chm_put(span, section.size(), 8);
        add_plain("::DataSpace/Storage/MSCompressed/SpanInfo", span);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    // The listing chunks of 4096 bytes.
    constexpr usize kChunk = 4096;
    std::vector<std::vector<u8>> chunks(1);
    for (const auto& e : entries) {
        std::vector<u8> bytes;
        chm_encint(bytes, e.name.size());
        bytes.insert(bytes.end(), e.name.begin(), e.name.end());
        chm_encint(bytes, e.section);
        chm_encint(bytes, e.offset);
        chm_encint(bytes, e.length);
        if (0x14 + chunks.back().size() + bytes.size() > kChunk) {
            chunks.emplace_back();
        }
        chunks.back().insert(chunks.back().end(), bytes.begin(), bytes.end());
    }
    std::vector<u8> dir;
    dir.insert(dir.end(), {'I', 'T', 'S', 'P'});
    chm_put(dir, 1, 4);
    chm_put(dir, 0x54, 4);
    chm_put(dir, 0x0A, 4);
    chm_put(dir, kChunk, 4);
    chm_put(dir, 2, 4);
    chm_put(dir, 1, 4);
    chm_put(dir, 0xFFFFFFFF, 4);
    chm_put(dir, 0, 4);
    chm_put(dir, chunks.size() - 1, 4);
    chm_put(dir, 0xFFFFFFFF, 4);
    chm_put(dir, chunks.size(), 4);
    chm_put(dir, 0x409, 4);
    dir.insert(dir.end(), 16, 0x6A);
    chm_put(dir, 0x54, 4);
    for (int i = 0; i < 3; ++i) {
        chm_put(dir, 0xFFFFFFFF, 4);
    }
    for (usize c = 0; c < chunks.size(); ++c) {
        dir.insert(dir.end(), {'P', 'M', 'G', 'L'});
        chm_put(dir, kChunk - 0x14 - chunks[c].size(), 4);
        chm_put(dir, 0, 4);
        chm_put(dir, c == 0 ? 0xFFFFFFFF : c - 1, 4);
        chm_put(dir, c + 1 == chunks.size() ? 0xFFFFFFFF : c + 1, 4);
        dir.insert(dir.end(), chunks[c].begin(), chunks[c].end());
        dir.resize(0x54 + (c + 1) * kChunk, 0);
    }
    std::vector<u8> out;
    out.insert(out.end(), {'I', 'T', 'S', 'F'});
    chm_put(out, 3, 4);
    chm_put(out, 0x60, 4);
    chm_put(out, 1, 4);
    chm_put(out, 0x12345678, 4);
    chm_put(out, 0x409, 4);
    out.insert(out.end(), 32, 0x5B);
    chm_put(out, 0x60, 8);
    chm_put(out, 0x18, 8);
    chm_put(out, 0x78, 8);
    chm_put(out, dir.size(), 8);
    const u64 content = 0x78 + dir.size();
    chm_put(out, content, 8);
    chm_put(out, 0x01FE, 4);
    chm_put(out, 0, 4);
    chm_put(out, content + plain.size(), 8);
    chm_put(out, 0, 8);
    out.insert(out.end(), dir.begin(), dir.end());
    out.insert(out.end(), plain.begin(), plain.end());
    return out;
}

}  // namespace dc::fs::test
