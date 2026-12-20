// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// VHD, from the Virtual Hard Disk Image Format Specification (Microsoft, version 1.0): a 512-byte footer ("conectix")
// at the end of the file and, for a dynamic or differencing disk, a copy at byte 0, a dynamic disk header
// ("cxsparse"), a block allocation table of 32-bit sector numbers, and blocks of a sector bitmap and data. All values
// are big-endian.

#include "le_bytes.hpp"
#include "text_codec.hpp"
#include "vdisk_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

namespace dc::fs::detail {

namespace {

constexpr u32 kSector = 512;
constexpr u32 kFixed = 2;
constexpr u32 kDynamic = 3;
constexpr u32 kDifferencing = 4;
constexpr u32 kUnused = 0xFFFFFFFFU;

/// Gives the checksum of a footer or a header: the ones' complement of the sum of its bytes, without the checksum
/// field at byte at.
u32 vhd_checksum(std::span<const u8> bytes, usize at) noexcept {
    u32 sum = 0;
    for (usize i = 0; i < bytes.size(); ++i) {
        if (i < at || i >= at + 4) {
            sum += bytes[i];
        }
    }
    return ~sum;
}

/// A dynamic or differencing VHD: the BAT, and the bitmap of each block for a differencing disk.
class VhdSource final : public DiskSource {
public:
    /// Keeps the table and the layout of the blocks.
    VhdSource(VirtualDiskInfo info, std::vector<std::unique_ptr<RandomFile>> files, std::vector<u32> bat, u32 block,
              bool differencing)
        : DiskSource(std::move(info), std::move(files)),
          bat_(std::move(bat)),
          block_(block),
          bitmap_bytes_((block / kSector / 8 + kSector - 1) / kSector * kSector),
          differencing_(differencing) {}

protected:
    /// A block that is not in the table is zeros (or the parent); a sector of a differencing disk whose bitmap bit is
    /// 0 is in the parent.
    Result<DiskRun> locate(u64 offset) override {
        const u64 index = offset / block_;
        const u64 in_block = offset % block_;
        const u64 block_left = std::min<u64>(block_ - in_block, info_.size - offset);
        const RunKind absent = differencing_ ? RunKind::parent : RunKind::zero;
        if (index >= bat_.size() || bat_[static_cast<usize>(index)] == kUnused) {
            return DiskRun{absent, block_left, 0, 0};
        }
        const u64 start = u64{bat_[static_cast<usize>(index)]} * kSector;
        const u64 data = start + bitmap_bytes_;
        if (!differencing_) {
            return DiskRun{RunKind::data, block_left, 0, data + in_block};
        }
        if (cached_ != index) {
            bitmap_.resize(bitmap_bytes_);
            if (auto r = file(0).read_padded(start, bitmap_); !r.ok()) {
                return r.error();
            }
            cached_ = index;
        }
        // The run of sectors with the same bit, from the sector of the offset.
        const u64 first = in_block / kSector;
        const u64 last = (in_block + block_left + kSector - 1) / kSector;
        const auto bit = [&](u64 s) { return (bitmap_[static_cast<usize>(s / 8)] >> (7 - s % 8)) & 1U; };
        const u32 b = bit(first);
        u64 s = first + 1;
        while (s < last && bit(s) == b) {
            ++s;
        }
        const u64 length = std::min<u64>(s * kSector - in_block, block_left);
        if (b != 0) {
            return DiskRun{RunKind::data, length, 0, data + in_block};
        }
        return DiskRun{RunKind::parent, length, 0, 0};
    }

private:
    std::vector<u32> bat_;
    u32 block_;
    u32 bitmap_bytes_;
    bool differencing_;
    std::vector<u8> bitmap_;
    u64 cached_{~u64{0}};
};

/// A fixed VHD: the data from byte 0.
class FixedVhdSource final : public DiskSource {
public:
    /// Keeps the file.
    using DiskSource::DiskSource;

protected:
    /// All of the disk is in the file.
    Result<DiskRun> locate(u64 offset) override { return DiskRun{RunKind::data, info_.size - offset, 0, offset}; }
};

/// Gives the CHS geometry of the specification for a number of sectors: cylinders, heads and sectors per track.
std::array<u32, 3> vhd_geometry(u64 total) noexcept {
    total = std::min<u64>(total, u64{65535} * 16 * 255);
    u64 spt = 0;
    u64 heads = 0;
    u64 cth = 0;
    if (total >= u64{65535} * 16 * 63) {
        spt = 255;
        heads = 16;
        cth = total / spt;
    } else {
        spt = 17;
        cth = total / spt;
        heads = (cth + 1023) / 1024;
        heads = std::max<u64>(heads, 4);
        if (cth >= heads * 1024 || heads > 16) {
            spt = 31;
            heads = 16;
            cth = total / spt;
        }
        if (cth >= heads * 1024) {
            spt = 63;
            heads = 16;
            cth = total / spt;
        }
    }
    return {static_cast<u32>(cth / heads), static_cast<u32>(heads), static_cast<u32>(spt)};
}

/// Gives the seconds since 1 January 2000 (UTC), the time field of VHD.
u32 vhd_now() noexcept {
    const auto now = std::chrono::system_clock::now();
    const auto unix = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    return static_cast<u32>(std::max<s64>(unix - 946684800, 0));
}

/// Makes a footer of a disk type.
std::array<u8, kSector> vhd_footer(u64 size, u32 type, u64 data_offset, const std::array<u32, 3>& chs) {
    std::array<u8, kSector> f{};
    std::memcpy(f.data(), "conectix", 8);
    put_be(&f[8], 2, 4);
    put_be(&f[12], 0x00010000, 4);
    put_be(&f[16], data_offset, 8);
    put_be(&f[24], vhd_now(), 4);
    std::memcpy(&f[28], "dcst", 4);
    put_be(&f[32], 0x00010000, 4);
    std::memcpy(&f[36], "Wi2k", 4);
    put_be(&f[40], size, 8);
    put_be(&f[48], size, 8);
    put_be(&f[56], chs[0], 2);
    f[58] = static_cast<u8>(chs[1]);
    f[59] = static_cast<u8>(chs[2]);
    put_be(&f[60], type, 4);
    const auto id = random_uuid();
    std::memcpy(&f[68], id.data(), 16);
    put_be(&f[64], vhd_checksum(f, 64), 4);
    return f;
}

}  // namespace

/// The footer at the end (or the copy at byte 0), then the dynamic header and the BAT.
Result<std::unique_ptr<DiskSource>> open_vhd(std::unique_ptr<RandomFile> f, int depth) {
    const std::string name = name_of(f->path());
    std::array<u8, kSector> footer{};
    bool found = false;
    for (u64 back : {u64{512}, u64{511}}) {
        if (f->size() >= back && f->read_padded(f->size() - back, footer).ok() &&
            std::memcmp(footer.data(), "conectix", 8) == 0) {
            found = true;
            break;
        }
    }
    if (!found && (!f->read_padded(0, footer).ok() || std::memcmp(footer.data(), "conectix", 8) != 0)) {
        return fail(ErrorCode::parse, name + " has no VHD footer");
    }
    const u32 type = static_cast<u32>(get_be(&footer[60], 4));
    VirtualDiskInfo info;
    info.format = VirtualDiskFormat::vhd;
    info.size = get_be(&footer[48], 8) / kSector * kSector;
    if (type == kFixed) {
        info.kind = "fixed";
        info.size = std::min<u64>(info.size, f->size() >= kSector ? (f->size() - kSector) / kSector * kSector : 0);
        std::vector<std::unique_ptr<RandomFile>> files;
        files.push_back(std::move(f));
        return std::unique_ptr<DiskSource>(std::make_unique<FixedVhdSource>(std::move(info), std::move(files)));
    }
    if (type != kDynamic && type != kDifferencing) {
        return fail(ErrorCode::unsupported, name + " is a VHD of an unknown type " + std::to_string(type));
    }
    const u64 header_at = get_be(&footer[16], 8);
    std::array<u8, 1024> h{};
    if (auto r = f->read(header_at, h); !r.ok() || std::memcmp(h.data(), "cxsparse", 8) != 0) {
        return fail(ErrorCode::parse, name + " has no VHD dynamic disk header");
    }
    const u64 table = get_be(&h[16], 8);
    const auto entries = static_cast<u32>(get_be(&h[28], 4));
    const auto block = static_cast<u32>(get_be(&h[32], 4));
    if (block < kSector || block > (u32{1} << 28U) || (block & (block - 1)) != 0 ||
        table + u64{entries} * 4 > f->size()) {
        return fail(ErrorCode::parse, name + " has a damaged VHD dynamic disk header");
    }
    std::vector<u8> raw(usize{entries} * 4);
    if (auto r = f->read(table, raw); !r.ok()) {
        return r.error();
    }
    std::vector<u32> bat(entries);
    for (usize i = 0; i < bat.size(); ++i) {
        bat[i] = static_cast<u32>(get_be(&raw[i * 4], 4));
    }
    info.block_bytes = block;
    info.kind = type == kDynamic ? "dynamic" : "differencing";
    std::vector<std::filesystem::path> candidates;
    if (type == kDifferencing) {
        // The parent locators: W2ru (relative) and W2ku (absolute) in UTF-16LE, Mac and MacX in UTF-8; then the
        // parent name (UTF-16BE) in the folder of the disk.
        for (const char* wanted : {"W2ru", "W2ku", "MacX", "Mac "}) {
            for (usize e = 0; e < 8; ++e) {
                const u8* loc = &h[576 + e * 24];
                if (std::memcmp(loc, wanted, 4) != 0) {
                    continue;
                }
                const u64 length = get_be(loc + 8, 4);
                const u64 at = get_be(loc + 16, 8);
                if (length == 0 || length > 65536) {
                    continue;
                }
                std::vector<u8> text(static_cast<usize>(length));
                if (!f->read(at, text).ok()) {
                    continue;
                }
                const bool utf16 = wanted[0] == 'W';
                const std::string s = utf16 ? utf16_bytes_to_utf8(text, false, true)
                                            : std::string(text.begin(), std::find(text.begin(), text.end(), u8{0}));
                candidates.push_back(foreign_path(s, f->path()));
            }
        }
        const std::string parent_name = utf16_bytes_to_utf8(std::span<const u8>(&h[64], 512), true, true);
        if (!parent_name.empty()) {
            candidates.push_back(f->path().parent_path() / foreign_path(parent_name, f->path()).filename());
        }
    }
    const std::filesystem::path path = f->path();
    std::vector<std::unique_ptr<RandomFile>> files;
    files.push_back(std::move(f));
    auto source =
        std::make_unique<VhdSource>(std::move(info), std::move(files), std::move(bat), block, type == kDifferencing);
    if (type == kDifferencing) {
        auto parent = open_parent(candidates, path, depth);
        if (!parent.ok()) {
            return parent.error();
        }
        source->set_parent(std::move(parent).value());
    }
    return std::unique_ptr<DiskSource>(std::move(source));
}

/// A fixed disk is the data and the footer. A dynamic disk is the footer copy, the header, the BAT, the blocks that
/// are not zeros (a full bitmap and the data), and the footer.
Result<void> write_vhd(const DiskWrite& w) {
    const u32 block = w.options.block_bytes == 0 ? (u32{2} << 20U) : w.options.block_bytes;
    if (block < (u32{1} << 16U) || block > (u32{1} << 28U) || (block & (block - 1)) != 0) {
        return fail(ErrorCode::invalid_argument, "The VHD block size must be a power of 2 from 64 KiB to 256 MiB");
    }
    // The size is rounded up to the CHS geometry, so that each program gives the same size.
    const u64 sectors = w.size / kSector;
    auto chs = vhd_geometry(sectors);
    if (u64{chs[0]} * chs[1] * chs[2] < sectors && chs[0] < 65535) {
        ++chs[0];
    }
    const u64 size = std::max<u64>(u64{chs[0]} * chs[1] * chs[2], sectors) * kSector;
    if (size > (u64{2040} << 30U)) {
        return fail(ErrorCode::invalid_argument, "A VHD disk can have at most 2040 GiB");
    }
    auto created = OutputFile::create(w.file);
    if (!created.ok()) {
        return created.error();
    }
    auto& out = *created.value();
    std::vector<u8> data(block);
    const u64 blocks = (size + block - 1) / block;
    if (w.options.fixed) {
        for (u64 b = 0; b < blocks; ++b) {
            if (is_cancelled(w.cancel)) {
                return cancelled();
            }
            const u64 n = std::min<u64>(block, size - b * block);
            auto got = read_source_block(w, b * block, std::span<u8>(data).first(static_cast<usize>(n)));
            if (!got.ok()) {
                return got.error();
            }
            if (auto r = out.append(std::span<const u8>(data).first(static_cast<usize>(n))); !r.ok()) {
                return r;
            }
            report(w.progress, b + 1, blocks);
        }
        const auto footer = vhd_footer(size, kFixed, ~u64{0}, chs);
        if (auto r = out.append(footer); !r.ok()) {
            return r;
        }
        return out.commit();
    }
    const auto footer = vhd_footer(size, kDynamic, kSector, chs);
    const u64 table = kSector * 3;
    const u64 table_bytes = (blocks * 4 + kSector - 1) / kSector * kSector;
    std::vector<u8> bat(static_cast<usize>(table_bytes), 0xFF);
    std::array<u8, 1024> h{};
    std::memcpy(h.data(), "cxsparse", 8);
    put_be(&h[8], ~u64{0}, 8);
    put_be(&h[16], table, 8);
    put_be(&h[24], 0x00010000, 4);
    put_be(&h[28], blocks, 4);
    put_be(&h[32], block, 4);
    put_be(&h[36], vhd_checksum(h, 36), 4);
    if (auto r = out.append(footer); !r.ok()) {
        return r;
    }
    if (auto r = out.append(h); !r.ok()) {
        return r;
    }
    if (auto r = out.append(bat); !r.ok()) {
        return r;
    }
    const std::vector<u8> bitmap((block / kSector / 8 + kSector - 1) / kSector * kSector, 0xFF);
    for (u64 b = 0; b < blocks; ++b) {
        if (is_cancelled(w.cancel)) {
            return cancelled();
        }
        const u64 n = std::min<u64>(block, size - b * block);
        std::fill(data.begin(), data.end(), u8{0});
        auto got = read_source_block(w, b * block, std::span<u8>(data).first(static_cast<usize>(n)));
        if (!got.ok()) {
            return got.error();
        }
        if (got.value()) {
            put_be(&bat[static_cast<usize>(b * 4)], out.size() / kSector, 4);
            if (auto r = out.append(bitmap); !r.ok()) {
                return r;
            }
            if (auto r = out.append(data); !r.ok()) {
                return r;
            }
        }
        report(w.progress, b + 1, blocks);
    }
    if (auto r = out.write_at(table, bat); !r.ok()) {
        return r;
    }
    if (auto r = out.append(footer); !r.ok()) {
        return r;
    }
    return out.commit();
}

}  // namespace dc::fs::detail
