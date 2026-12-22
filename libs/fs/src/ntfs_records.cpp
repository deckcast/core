// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The $MFT of an NTFS volume in memory, from the public descriptions of the NTFS on-disk format (the Linux-NTFS
/// project documentation).

#include "ntfs_records.hpp"

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"

#include <algorithm>
#include <cstring>

namespace dc::fs::detail {

namespace {

/// The flag of a record in use.
constexpr u16 kInUse = 0x0001;

/// Gives the bytes of a record or an index block from the signed size byte of the boot sector.
u64 size_of_field(u8 raw, u64 cluster_bytes) noexcept {
    const auto v = static_cast<s8>(raw);
    if (v > 0) {
        return static_cast<u64>(v) * cluster_bytes;
    }
    const int shift = -static_cast<int>(v);
    return shift >= 9 && shift <= 16 ? u64{1} << static_cast<unsigned>(shift) : 0;
}

}  // namespace

/// Checks the name, the signature and the fields of the boot sector.
bool read_ntfs_boot(std::span<const u8> boot, u32 drive_sector, u64 bytes, NtfsGeometry& out) noexcept {
    if (boot.size() < 512) {
        return false;
    }
    const u8* b = boot.data();
    if (std::memcmp(b + 3, "NTFS    ", 8) != 0 || b[510] != 0x55 || b[511] != 0xAA) {
        return false;
    }
    NtfsGeometry g;
    g.bps = le16(b + 11);
    const u8 spc = b[13];
    g.spc = spc <= 0x80 ? spc : (u32{1} << static_cast<unsigned>(256 - spc));
    if (g.bps != drive_sector || g.spc == 0 || (g.spc & (g.spc - 1)) != 0) {
        return false;
    }
    g.cluster_bytes = u64{g.spc} * g.bps;
    g.total = le64(b + 0x28);
    g.clusters = g.total / g.spc;
    g.record_bytes = size_of_field(b[0x40], g.cluster_bytes);
    g.index_bytes = size_of_field(b[0x44], g.cluster_bytes);
    g.mft_lcn = le64(b + 0x30);
    if (g.clusters == 0 || g.total * g.bps > bytes || g.record_bytes < kNtfsStride || g.record_bytes > 65536 ||
        g.mft_lcn >= g.clusters) {
        return false;
    }
    out = g;
    return true;
}

/// Reads record 0 for the runs, then the whole stream, and applies the fixups of each record in use.
Result<void> NtfsMft::load(u64 max_bytes) {
    std::vector<u8> first(static_cast<usize>(g_.record_bytes));
    if (auto r = drive_.read(offset_ + g_.mft_lcn * g_.cluster_bytes, first); !r.ok()) {
        return r.error();
    }
    if (auto r = apply_ntfs_fixups(first, "FILE"); !r.ok()) {
        return r.error();
    }
    if (find(first, kAttributeList, {}) != 0) {
        return fail(ErrorCode::unsupported, "The $MFT of this NTFS volume has an attribute list");
    }
    const usize data = find(first, kData, {});
    if (data == 0 || first[data + 8] == 0) {
        return fail(ErrorCode::parse, "The $MFT record has no non-resident data");
    }
    auto mft_runs = runs_of(first, data);
    if (!mft_runs.ok()) {
        return mft_runs.error();
    }
    runs_ = std::move(mft_runs.value());
    const u64 mft_bytes = le64(first.data() + data + 0x30);
    if (mft_bytes > max_bytes || mft_bytes < 16 * g_.record_bytes) {
        return fail(ErrorCode::unsupported, "The $MFT of this NTFS volume is too large or too small");
    }
    in_use_.assign(static_cast<usize>(mft_bytes / g_.record_bytes), false);
    mft_.assign(static_cast<usize>(in_use_.size() * g_.record_bytes), 0);
    if (auto r = stream_io(runs_, 0, mft_, false); !r.ok()) {
        return r.error();
    }
    for (u64 n = 0; n < in_use_.size(); ++n) {
        auto rec = record(n);
        if (std::memcmp(rec.data(), "FILE", 4) != 0 || (le16(rec.data() + 0x16) & kInUse) == 0) {
            continue;
        }
        if (auto r = apply_ntfs_fixups(rec, "FILE"); !r.ok()) {
            return fail(ErrorCode::parse, "MFT record " + std::to_string(n) + ": " + r.error().message);
        }
        in_use_[static_cast<usize>(n)] = true;
    }
    return {};
}

/// Gives a view of the record in the buffer.
std::span<u8> NtfsMft::record(u64 n) noexcept {
    return std::span<u8>(mft_).subspan(static_cast<usize>(n * g_.record_bytes), static_cast<usize>(g_.record_bytes));
}

/// Adds zeros to the buffer and false marks.
void NtfsMft::grow(u64 count) {
    mft_.resize(mft_.size() + static_cast<usize>(count * g_.record_bytes), 0);
    in_use_.resize(in_use_.size() + static_cast<usize>(count), false);
}

/// Walks the attributes up to the end marker or the bytes in use.
usize NtfsMft::find(std::span<const u8> r, u32 type, std::u16string_view name) {
    usize at = le16(r.data() + 0x14);
    const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
    while (at + 16 <= used) {
        const u32 t = le32(r.data() + at);
        const u32 length = le32(r.data() + at + 4);
        if (t == kEnd || length < 16 || at + length > used) {
            break;
        }
        if (t == type && name_of(r, at) == name) {
            return at;
        }
        at += length;
    }
    return 0;
}

/// Reads the UTF-16 units of the name.
std::u16string NtfsMft::name_of(std::span<const u8> r, usize at) {
    const usize count = r[at + 9];
    const usize offset = le16(r.data() + at + 10);
    std::u16string out;
    for (usize i = 0; i < count && at + offset + 2 * i + 1 < r.size(); ++i) {
        out.push_back(static_cast<char16_t>(le16(r.data() + at + offset + 2 * i)));
    }
    return out;
}

/// Decodes the run list from its offset to the end of the attribute.
Result<std::vector<NtfsRun>> NtfsMft::runs_of(std::span<const u8> r, usize at) const {
    const u32 length = le32(r.data() + at + 4);
    const usize runs = le16(r.data() + at + 0x20);
    if (runs >= length) {
        return fail(ErrorCode::parse, "An NTFS attribute has its runs outside it");
    }
    return decode_ntfs_runs(r.subspan(at + runs, length - runs), le64(r.data() + at + 0x10), g_.clusters,
                            static_cast<u32>(g_.cluster_bytes));
}

/// Finds the attribute and gives it the runs.
Result<void> NtfsMft::put_runs(u64 n, u32 type, std::u16string_view name, const std::vector<NtfsRun>& runs) {
    auto r = record(n);
    const usize at = find(r, type, name);
    if (at == 0 || r[at + 8] == 0) {
        return fail(ErrorCode::parse, "An NTFS attribute is not in its record");
    }
    if (!replace_runs(r, at, runs).ok()) {
        return fail(ErrorCode::invalid_argument, "MFT record " + std::to_string(n) + " has no room for the runs");
    }
    mark(n);
    return {};
}

/// Encodes the runs, moves the attributes after this one and corrects the lengths.
Result<void> NtfsMft::replace_runs(std::span<u8> r, usize at, const std::vector<NtfsRun>& runs) {
    const auto list = encode_ntfs_runs(specs_of(runs));
    const usize runs_at = le16(r.data() + at + 0x20);
    const usize old_length = le32(r.data() + at + 4);
    const usize new_length = (runs_at + list.size() + 7) / 8 * 8;
    const usize used = le32(r.data() + 0x18);
    const usize room = std::min<usize>(le32(r.data() + 0x1C), r.size());
    if (used - old_length + new_length > room) {
        return fail(ErrorCode::invalid_argument, "The MFT record has no room for the runs");
    }
    std::vector<u8> tail(r.begin() + static_cast<std::ptrdiff_t>(at + old_length),
                         r.begin() + static_cast<std::ptrdiff_t>(used));
    std::fill(r.begin() + static_cast<std::ptrdiff_t>(at + runs_at), r.begin() + static_cast<std::ptrdiff_t>(used),
              u8{0});
    std::copy(list.begin(), list.end(), r.begin() + static_cast<std::ptrdiff_t>(at + runs_at));
    std::copy(tail.begin(), tail.end(), r.begin() + static_cast<std::ptrdiff_t>(at + new_length));
    put_le32(r.data() + at + 4, static_cast<u32>(new_length));
    put_le32(r.data() + 0x18, static_cast<u32>(used - old_length + new_length));
    return {};
}

/// The last VCN is the end of the last run.
void NtfsMft::put_sizes(u64 n, u32 type, std::u16string_view name, const std::vector<NtfsRun>& runs, u64 allocated,
                        u64 size) {
    auto r = record(n);
    const usize at = find(r, type, name);
    if (at == 0) {
        return;
    }
    u64 last = 0;
    for (const auto& run : runs) {
        last = run.vcn + run.length;
    }
    put_le64(r.data() + at + 0x18, last == 0 ? 0 : last - 1);
    put_le64(r.data() + at + 0x28, allocated);
    put_le64(r.data() + at + 0x30, size);
    put_le64(r.data() + at + 0x38, size);
    mark(n);
}

/// Moves the bytes after the attribute back and clears the end.
void NtfsMft::remove_attribute(std::span<u8> r, usize at) {
    const usize length = le32(r.data() + at + 4);
    const usize used = le32(r.data() + 0x18);
    std::copy(r.begin() + static_cast<std::ptrdiff_t>(at + length), r.begin() + static_cast<std::ptrdiff_t>(used),
              r.begin() + static_cast<std::ptrdiff_t>(at));
    std::fill(r.begin() + static_cast<std::ptrdiff_t>(used - length), r.begin() + static_cast<std::ptrdiff_t>(used),
              u8{0});
    put_le32(r.data() + 0x18, static_cast<u32>(used - length));
}

/// Finds the first attribute of a larger type, moves it and the ones after it, and copies the new one there.
Result<void> NtfsMft::insert_attribute(std::span<u8> r, std::vector<u8> attribute) {
    const usize used = le32(r.data() + 0x18);
    const usize room = std::min<usize>(le32(r.data() + 0x1C), r.size());
    if (used + attribute.size() > room) {
        return fail(ErrorCode::io, "An NTFS file record has no room for a new attribute");
    }
    const u32 type = le32(attribute.data());
    usize at = le16(r.data() + 0x14);
    while (at + 16 <= used) {
        const u32 t = le32(r.data() + at);
        const u32 length = le32(r.data() + at + 4);
        if (t == kEnd || t > type || length < 16) {
            break;
        }
        at += length;
    }
    const u16 id = le16(r.data() + 0x28);
    put_le16(attribute.data() + 0x0E, id);
    put_le16(r.data() + 0x28, static_cast<u16>(id + 1));
    std::copy_backward(r.begin() + static_cast<std::ptrdiff_t>(at), r.begin() + static_cast<std::ptrdiff_t>(used),
                       r.begin() + static_cast<std::ptrdiff_t>(used + attribute.size()));
    std::copy(attribute.begin(), attribute.end(), r.begin() + static_cast<std::ptrdiff_t>(at));
    put_le32(r.data() + 0x18, static_cast<u32>(used + attribute.size()));
    return {};
}

/// Compares the first VCN only of an attribute with the type and the name.
usize NtfsMft::find_part(std::span<const u8> r, u32 type, std::u16string_view name, u64 start_vcn) {
    const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
    for (usize at = le16(r.data() + 0x14); at + 24 <= used;) {
        const u32 t = le32(r.data() + at);
        const usize length = le32(r.data() + at + 4);
        if (t == kEnd || length < 24 || length > used - at) {
            break;
        }
        if (t == type && name_of(r, at) == name && (r[at + 8] == 0 ? 0 : le64(r.data() + at + 16)) == start_vcn) {
            return at;
        }
        at += length;
    }
    return 0;
}

/// Protects a copy of each marked record with the next update sequence number and writes it.
Result<void> NtfsMft::write_records(const std::vector<NtfsRun>& mirror, bool force_mirror) {
    std::sort(dirty_.begin(), dirty_.end());
    dirty_.erase(std::unique(dirty_.begin(), dirty_.end()), dirty_.end());
    const bool mirrored = force_mirror || (!dirty_.empty() && dirty_.front() < 4);
    std::vector<u8> out(static_cast<usize>(g_.record_bytes));
    for (const u64 n : dirty_) {
        auto r = record(n);
        std::copy(r.begin(), r.end(), out.begin());
        const usize usa = le16(out.data() + 4);
        u16 usn = static_cast<u16>(le16(out.data() + usa) + 1);
        usn = usn == 0 || usn == 0xFFFF ? 1 : usn;
        protect_ntfs_block(out, usa, usn);
        put_le16(r.data() + usa, usn);
        if (auto w = stream_io(runs_, n * g_.record_bytes, out, true); !w.ok()) {
            return w.error();
        }
    }
    dirty_.clear();
    if (!mirrored || mirror.empty()) {
        return {};
    }
    // $MFTMirr holds the first records as they are in $MFT.
    u64 mirror_clusters = 0;
    for (const auto& run : mirror) {
        mirror_clusters += run.length;
    }
    const u64 count = std::min<u64>(mirror_clusters * g_.cluster_bytes / g_.record_bytes, in_use_.size());
    std::vector<u8> copy(static_cast<usize>(count * g_.record_bytes));
    if (auto r = stream_io(runs_, 0, copy, false); !r.ok()) {
        return r.error();
    }
    return stream_io(mirror, 0, copy, true);
}

/// Reads or writes whole sectors directly; a part of a sector goes through a copy of its sectors.
Result<void> NtfsMft::io_at(u64 disk, std::span<u8> data, bool write) {
    const u64 unit = drive_.sector_size();
    if (disk % unit == 0 && data.size() % unit == 0) {
        return write ? drive_.write(disk, data) : drive_.read(disk, data);
    }
    const u64 first = disk / unit * unit;
    const u64 end = (disk + data.size() + unit - 1) / unit * unit;
    std::vector<u8> sectors(static_cast<usize>(end - first));
    if (auto r = drive_.read(first, sectors); !r.ok()) {
        return r;
    }
    const auto at = static_cast<std::ptrdiff_t>(disk - first);
    if (!write) {
        std::copy_n(sectors.begin() + at, data.size(), data.begin());
        return {};
    }
    std::copy(data.begin(), data.end(), sectors.begin() + at);
    return drive_.write(first, sectors);
}

/// Finds the run of each part of the bytes and reads or writes it.
Result<void> NtfsMft::stream_io(const std::vector<NtfsRun>& runs, u64 at, std::span<u8> data, bool write) {
    usize done = 0;
    for (const auto& run : runs) {
        const u64 start = run.vcn * g_.cluster_bytes;
        const u64 end = start + run.length * g_.cluster_bytes;
        const u64 pos = at + done;
        if (done == data.size()) {
            break;
        }
        if (pos >= end || pos < start) {
            continue;
        }
        const u64 n = std::min<u64>(end - pos, data.size() - done);
        auto part = data.subspan(done, static_cast<usize>(n));
        if (run.sparse) {
            if (write) {
                return fail(ErrorCode::parse, "An NTFS system stream has a sparse run");
            }
            std::fill(part.begin(), part.end(), u8{0});
        } else {
            if (auto r = io_at(offset_ + run.lcn * g_.cluster_bytes + (pos - start), part, write); !r.ok()) {
                return r.error();
            }
        }
        done += static_cast<usize>(n);
    }
    if (done != data.size()) {
        return fail(ErrorCode::parse, "An NTFS stream is shorter than its size");
    }
    return {};
}

/// Writes FFh to each run of the $DATA stream of record 2, in parts of up to 1 MiB.
Result<void> NtfsMft::reset_log() {
    auto r = record(kRecordLog);
    const usize at = find(r, kData, {});
    if (at == 0 || r[at + 8] == 0) {
        return {};
    }
    auto runs = runs_of(r, at);
    if (!runs.ok()) {
        return runs.error();
    }
    std::vector<u8> ff(static_cast<usize>(std::min<u64>(u64{1} << 20U, 256 * g_.cluster_bytes)), 0xFF);
    for (const auto& run : runs.value()) {
        if (run.sparse) {
            continue;
        }
        const u64 bytes = run.length * g_.cluster_bytes;
        for (u64 pos = 0; pos < bytes; pos += ff.size()) {
            const u64 n = std::min<u64>(ff.size(), bytes - pos);
            if (auto w = drive_.write(offset_ + run.lcn * g_.cluster_bytes + pos,
                                      std::span<const u8>(ff).first(static_cast<usize>(n)));
                !w.ok()) {
                return w.error();
            }
        }
    }
    return {};
}

}  // namespace dc::fs::detail
