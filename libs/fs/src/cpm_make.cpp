// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/cpm.hpp>

#include "cpm_layout.hpp"
#include "text_codec.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace dc::fs {

using detail::ascii_upper;
using detail::cpm_record_offset;
using detail::kCpmEntry;
using detail::kCpmRecord;

namespace {

/// The byte that fills the last record of a file (CTRL-Z, the end of a CP/M text file).
constexpr u8 kFill = 0x1A;
/// The byte of an empty directory entry and of a formatted sector.
constexpr u8 kEmpty = 0xE5;

/// Gives an invalid_argument error.
Error bad(std::string message) {
    return Error{ErrorCode::invalid_argument, std::move(message)};
}

/// Tells if a character can be in a CP/M name (the CCP refuses the others).
bool name_char_ok(char c) noexcept {
    constexpr std::string_view kRefused = "<>.,;:=?*[]/ ";
    return c > 0x20 && c < 0x7F && kRefused.find(c) == std::string_view::npos;
}

/// Writes a name of up to n characters as capitals with space padding. It fails for a bad character or a name that
/// is too long.
bool put_name(u8* out, std::string_view text, usize n) {
    if (text.size() > n) {
        return false;
    }
    for (usize i = 0; i < n; ++i) {
        if (i < text.size()) {
            if (!name_char_ok(text[i])) {
                return false;
            }
            out[i] = static_cast<u8>(ascii_upper(text[i]));
        } else {
            out[i] = ' ';
        }
    }
    return true;
}

/// Writes "NAME.TYP" into the 11 name bytes of an entry. It fails for a bad name.
bool put_file_name(u8* out, std::string_view name) {
    const auto dot = name.find('.');
    const auto base = name.substr(0, dot);
    const auto type = dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
    return !base.empty() && put_name(out, base, 8) && put_name(out + 8, type, 3);
}

/// Writes the entries of the directory into the records of the directory blocks.
class DirectoryWriter {
public:
    /// Keeps the format and the image.
    DirectoryWriter(const CpmFormat& f, std::vector<u8>& image) : f_(f), image_(image) {}

    /// Gives a new entry, or nullptr when the directory is full. The entry is all zeros.
    u8* next() {
        if (count_ == f_.directory_entries) {
            return nullptr;
        }
        const u64 at = u64{count_} * kCpmEntry;
        u8* e = image_.data() + cpm_record_offset(f_, at / kCpmRecord) + at % kCpmRecord;
        std::fill_n(e, kCpmEntry, u8{0});
        ++count_;
        return e;
    }

private:
    const CpmFormat& f_;
    std::vector<u8>& image_;
    u32 count_{0};
};

}  // namespace

/// Gives each file blocks after the directory in order, and an entry for each 8 or 16 blocks.
Result<std::vector<u8>> make_cpm_image(const CpmFormat& f, std::span<const CpmNewFile> files, std::string_view label) {
    if (f.blocks() == 0 || f.block_bytes < 1024 || f.sector_bytes < kCpmRecord || f.sector_bytes % kCpmRecord != 0 ||
        f.directory_entries == 0 || (f.wide_blocks() && f.block_bytes < 2048)) {
        return bad("The CP/M format " + std::string(f.name) + " is not valid");
    }
    std::vector<u8> image(static_cast<usize>(f.bytes()), kEmpty);
    DirectoryWriter dir(f, image);
    if (!label.empty()) {
        u8* e = dir.next();
        if (e == nullptr || label.size() > 11) {
            return bad("The disk label " + std::string(label) + " is not valid");
        }
        const auto dot = label.find('.');
        const bool ok =
            dot == std::string_view::npos
                ? (label.size() <= 8 ? put_name(e + 1, label, 8) && put_name(e + 9, {}, 3)
                                     : put_name(e + 1, label.substr(0, 8), 8) && put_name(e + 9, label.substr(8), 3))
                : put_file_name(e + 1, label);
        if (!ok) {
            return bad("The disk label " + std::string(label) + " is not valid");
        }
        e[0] = 0x20;
        e[12] = 0x01;  // The label exists.
    }
    const bool wide = f.wide_blocks();
    const u32 slots = wide ? 8U : 16U;
    const u32 per_block = f.block_bytes / kCpmRecord;
    const u32 exm = f.extent_mask();
    const u32 per_entry = slots * per_block;
    u32 next_block = detail::cpm_directory_blocks(f);
    std::set<std::pair<u32, std::string>> seen;
    for (const auto& file : files) {
        std::array<u8, 11> name{};
        if (file.user > 15 || !put_file_name(name.data(), file.name)) {
            return bad("The CP/M file " + file.name + " has a bad name or user number");
        }
        if (!seen.emplace(file.user, std::string(name.begin(), name.end())).second) {
            return bad("Two files have the name " + file.name);
        }
        const auto records = static_cast<u32>((file.data.size() + kCpmRecord - 1) / kCpmRecord);
        const u32 blocks = (records + per_block - 1) / per_block;
        if (file.data.size() > u64{f.blocks()} * f.block_bytes || next_block + blocks > f.blocks()) {
            return bad("The files do not fit on the CP/M disk");
        }
        const u32 entries = std::max<u32>(1, (records + per_entry - 1) / per_entry);
        for (u32 n = 0; n < entries; ++n) {
            u8* e = dir.next();
            if (e == nullptr) {
                return bad("The CP/M directory is full");
            }
            e[0] = static_cast<u8>(file.user);
            std::copy(name.begin(), name.end(), e + 1);
            if (file.read_only) {
                e[9] |= 0x80U;
            }
            if (file.system) {
                e[10] |= 0x80U;
            }
            const u32 first = n * per_entry;
            const u32 here = std::min(records - std::min(records, first), per_entry);
            // The logical extents of 16 KiB in this entry, and the records of the last one.
            const u32 logical = here == 0 ? 0 : (here - 1) / 128;
            const u32 extent = n * (exm + 1) + logical;
            e[12] = static_cast<u8>(extent & 0x1FU);
            e[14] = static_cast<u8>(extent >> 5U);
            e[15] = static_cast<u8>(here - logical * 128);
            for (u32 i = 0; i * per_block < here; ++i) {
                const u32 b = next_block++;
                if (wide) {
                    e[16 + 2 * i] = static_cast<u8>(b);
                    e[17 + 2 * i] = static_cast<u8>(b >> 8U);
                } else {
                    e[16 + i] = static_cast<u8>(b);
                }
                for (u32 k = 0; k < per_block && i * per_block + k < here; ++k) {
                    const usize from = (usize{first} + usize{i} * per_block + k) * kCpmRecord;
                    u8* out = image.data() + cpm_record_offset(f, u64{b} * per_block + k);
                    const usize take = std::min<usize>(kCpmRecord, file.data.size() - from);
                    std::copy_n(file.data.begin() + static_cast<std::ptrdiff_t>(from), take, out);
                    std::fill(out + take, out + kCpmRecord, kFill);
                }
            }
        }
    }
    return image;
}

}  // namespace dc::fs
