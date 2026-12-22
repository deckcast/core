// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ntfs_blocks.hpp"

#include "le_bytes.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace dc::fs::detail {
namespace {

/// The largest number of runs of one attribute.
constexpr usize kMaxRuns = usize{1} << 20U;

/// Gives the bytes that a signed value needs in a run list.
usize signed_bytes(s64 v) noexcept {
    usize n = 1;
    while (n < 8) {
        const s64 low = -(s64{1} << (8 * n - 1));
        const s64 high = (s64{1} << (8 * n - 1)) - 1;
        if (v >= low && v <= high) {
            break;
        }
        ++n;
    }
    return n;
}

}  // namespace

/// Moves the last two bytes of each stride to the array and puts the number in their place.
void protect_ntfs_block(std::span<u8> block, usize usa_offset, u16 usn) noexcept {
    put_le16(block.data() + usa_offset, usn);
    const usize strides = block.size() / kNtfsStride;
    for (usize i = 1; i <= strides; ++i) {
        u8* end = block.data() + i * kNtfsStride - 2;
        put_le16(block.data() + usa_offset + 2 * i, le16(end));
        put_le16(end, usn);
    }
}

/// Checks that each stride ends with the update sequence number, then puts the saved bytes back.
Result<void> apply_ntfs_fixups(std::span<u8> r, const char* magic) {
    if (std::memcmp(r.data(), magic, 4) != 0) {
        return fail(ErrorCode::parse, std::string("The block has no ") + magic + " signature");
    }
    const usize offset = le16(r.data() + 4);
    const usize count = le16(r.data() + 6);
    if (count < 2 || (count - 1) * kNtfsStride != r.size() || offset < 8 || offset + 2 * count > r.size() ||
        (offset & 1U) != 0) {
        return fail(ErrorCode::parse, std::string("The update sequence array of a ") + magic + " block is not valid");
    }
    const u16 usn = le16(r.data() + offset);
    for (usize i = 1; i < count; ++i) {
        u8* end = r.data() + i * kNtfsStride - 2;
        if (le16(end) != usn) {
            return fail(ErrorCode::parse, std::string("A ") + magic + " block was not written in full");
        }
        end[0] = r[offset + 2 * i];
        end[1] = r[offset + 2 * i + 1];
    }
    return {};
}

/// Accepts a page of FFh, or a restart area with no client in use or the clean flag.
bool ntfs_log_page_clean(std::span<u8> page) {
    constexpr u16 kRestartClean = 0x0002;
    constexpr u16 kNoClient = 0xFFFF;
    if (std::all_of(page.begin(), page.end(), [](u8 b) { return b == 0xFF; })) {
        return true;
    }
    if (page.size() < 512 || std::memcmp(page.data(), "RSTR", 4) != 0 || !apply_ntfs_fixups(page, "RSTR").ok()) {
        return false;
    }
    const usize area = le16(page.data() + 0x18);
    if (area + 0x10 > page.size()) {
        return false;
    }
    const u16 in_use = le16(page.data() + area + 0x0C);
    const u16 flags = le16(page.data() + area + 0x0E);
    return in_use == kNoClient || (flags & kRestartClean) != 0;
}

/// Writes each run with the fewest bytes for its length and its LCN change.
std::vector<u8> encode_ntfs_runs(std::span<const NtfsRunSpec> runs) {
    std::vector<u8> out;
    s64 previous = 0;
    for (const auto& run : runs) {
        const auto length = static_cast<s64>(run.length);
        const usize lb = signed_bytes(length);
        usize ob = 0;
        s64 delta = 0;
        if (run.lcn) {
            delta = static_cast<s64>(*run.lcn) - previous;
            ob = signed_bytes(delta);
            previous = static_cast<s64>(*run.lcn);
        }
        out.push_back(static_cast<u8>(lb | (ob << 4U)));
        for (usize i = 0; i < lb; ++i) {
            out.push_back(static_cast<u8>(static_cast<u64>(length) >> (8 * i)));
        }
        for (usize i = 0; i < ob; ++i) {
            out.push_back(static_cast<u8>(static_cast<u64>(delta) >> (8 * i)));
        }
    }
    out.push_back(0);
    return out;
}

/// Gives the run specs of runs, for a run list.
std::vector<NtfsRunSpec> specs_of(const std::vector<NtfsRun>& runs) {
    std::vector<NtfsRunSpec> out;
    out.reserve(runs.size());
    for (const auto& r : runs) {
        out.push_back({r.sparse ? std::nullopt : std::optional<u64>(r.lcn), r.length});
    }
    return out;
}

/// Gives the clusters of runs.
u64 clusters_of(const std::vector<NtfsRun>& runs) noexcept {
    u64 n = 0;
    for (const auto& r : runs) {
        n += r.length;
    }
    return n;
}

/// Adds runs after other runs, and joins the first new run with the last old run when they follow each other.
void append_runs(std::vector<NtfsRun>& runs, const std::vector<NtfsRun>& more) {
    for (const auto& r : more) {
        if (!runs.empty() && !runs.back().sparse && !r.sparse && runs.back().lcn + runs.back().length == r.lcn) {
            runs.back().length += r.length;
        } else {
            NtfsRun next = r;
            next.vcn = runs.empty() ? 0 : runs.back().vcn + runs.back().length;
            runs.push_back(next);
        }
    }
}

/// Reads the header byte of each run, then its length and its signed LCN change. A run without LCN bytes is sparse.
Result<std::vector<NtfsRun>> decode_ntfs_runs(std::span<const u8> bytes, u64 start_vcn, u64 clusters, u32 cluster_bytes,
                                              std::vector<NtfsRun>* valid_start) {
    std::vector<NtfsRun> runs;
    const auto damaged = [&](const char* text) -> Error {
        if (valid_start != nullptr) {
            *valid_start = std::move(runs);
        }
        return fail(ErrorCode::parse, text);
    };
    u64 vcn = start_vcn;
    s64 lcn = 0;
    const u64 max_vcn = (u64{1} << 62U) / cluster_bytes;
    usize p = 0;
    while (p < bytes.size()) {
        const u8 h = bytes[p++];
        if (h == 0) {
            break;
        }
        const usize length_bytes = h & 0x0FU;
        const usize offset_bytes = h >> 4U;
        if (length_bytes == 0 || length_bytes > 8 || offset_bytes > 8 ||
            p + length_bytes + offset_bytes > bytes.size()) {
            return damaged("A run list has a header that is not valid");
        }
        u64 length = 0;
        for (usize i = 0; i < length_bytes; ++i) {
            length |= static_cast<u64>(bytes[p + i]) << (8 * i);
        }
        p += length_bytes;
        if (length == 0 || length > max_vcn || vcn > max_vcn - length) {
            return damaged("A run list has a length that is not valid");
        }
        NtfsRun run;
        run.vcn = vcn;
        run.length = length;
        if (offset_bytes == 0) {
            run.sparse = true;
        } else {
            u64 delta = 0;
            for (usize i = 0; i < offset_bytes; ++i) {
                delta |= static_cast<u64>(bytes[p + i]) << (8 * i);
            }
            if (offset_bytes < 8 && (bytes[p + offset_bytes - 1] & 0x80U) != 0) {
                delta |= ~u64{0} << (8 * offset_bytes);  // The sign of the change.
            }
            lcn += static_cast<s64>(delta);
            if (lcn < 0 || static_cast<u64>(lcn) >= clusters || length > clusters - static_cast<u64>(lcn)) {
                return damaged("A run is outside the volume");
            }
            run.lcn = static_cast<u64>(lcn);
        }
        p += offset_bytes;
        if (runs.size() >= kMaxRuns) {
            return damaged("An attribute has too many runs");
        }
        runs.push_back(run);
        vcn += length;
    }
    return runs;
}

}  // namespace dc::fs::detail
