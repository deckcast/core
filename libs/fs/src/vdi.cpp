// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// VDI of VirtualBox, from the public notes of its header: a text line of 64 bytes, the signature BEDA107Fh at byte
// 64, the version 1.1, and the header (its size, the image type, the offsets of the block map and of the data, the
// disk size, the block size, the block counts and four UUIDs). The block map has a 32-bit entry for each block: the
// index of the block in the data, FFFFFFFFh for a free block or FFFFFFFEh for a block of zeros. All values are
// little-endian.

#include "vdisk_internal.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace dc::fs::detail {

namespace {

constexpr u32 kSignature = 0xBEDA107FU;
constexpr u32 kFree = 0xFFFFFFFFU;
constexpr u32 kZeroBlock = 0xFFFFFFFEU;
constexpr u32 kTypeDynamic = 1;
constexpr u32 kTypeFixed = 2;
constexpr u32 kTypeDiff = 4;

/// A VDI disk: the block map.
class VdiSource final : public DiskSource {
public:
    /// Keeps the map and the layout.
    VdiSource(VirtualDiskInfo info, std::vector<std::unique_ptr<RandomFile>> files, std::vector<u32> map, u32 block,
              u32 extra, u64 data, bool differencing)
        : DiskSource(std::move(info), std::move(files)),
          map_(std::move(map)),
          block_(block),
          extra_(extra),
          data_(data),
          differencing_(differencing) {}

protected:
    /// The entry of the block of the offset.
    Result<DiskRun> locate(u64 offset) override {
        const u64 b = offset / block_;
        const u64 in_block = offset % block_;
        const u64 left = std::min<u64>(block_ - in_block, info_.size - offset);
        const u32 entry = b < map_.size() ? map_[static_cast<usize>(b)] : kFree;
        if (entry == kFree) {
            return DiskRun{differencing_ ? RunKind::parent : RunKind::zero, left, 0, 0};
        }
        if (entry == kZeroBlock) {
            return DiskRun{RunKind::zero, left, 0, 0};
        }
        return DiskRun{RunKind::data, left, 0, data_ + u64{entry} * (u64{block_} + extra_) + extra_ + in_block};
    }

private:
    std::vector<u32> map_;
    u32 block_;
    u32 extra_;
    u64 data_;
    bool differencing_;
};

/// Gives the UUID at byte 0x188 (the creation UUID) of a VDI file, or nothing.
std::optional<std::array<u8, 16>> vdi_uuid(const std::filesystem::path& file) {
    auto f = RandomFile::open(file);
    std::array<u8, 0x198> h{};
    if (!f.ok() || !f.value()->read(0, h).ok() || get_le(&h[64], 4) != kSignature) {
        return std::nullopt;
    }
    std::array<u8, 16> id{};
    std::memcpy(id.data(), &h[0x188], 16);
    return id;
}

}  // namespace

/// The header and the block map. A differencing disk finds its parent by the parent UUID in its folder.
Result<std::unique_ptr<DiskSource>> open_vdi(std::unique_ptr<RandomFile> f, int depth) {
    const std::string name = name_of(f->path());
    std::array<u8, 0x1D8> h{};
    if (auto r = f->read(0, std::span<u8>(h).first(0x50)); !r.ok()) {
        return r.error();
    }
    if (get_le(&h[64], 4) != kSignature) {
        return fail(ErrorCode::parse, name + " is not a VDI disk");
    }
    const u64 version = get_le(&h[68], 4);
    if ((version >> 16U) != 1) {
        return fail(ErrorCode::unsupported, name + " has a VDI version that Dub does not read");
    }
    if (auto r = f->read_padded(0, h); !r.ok()) {
        return r.error();
    }
    const auto type = static_cast<u32>(get_le(&h[0x4C], 4));
    const u64 blocks_at = get_le(&h[0x154], 4);
    const u64 data_at = get_le(&h[0x158], 4);
    const u64 size = get_le(&h[0x170], 8);
    const auto block = static_cast<u32>(get_le(&h[0x178], 4));
    const auto extra = static_cast<u32>(get_le(&h[0x17C], 4));
    const u64 count = get_le(&h[0x180], 4);
    if (block == 0 || block > (u32{1} << 28U) || block % 512 != 0 || extra > (u32{1} << 20U) ||
        count < (size + block - 1) / block || count > (u64{1} << 28U) || blocks_at + count * 4 > f->size()) {
        return fail(ErrorCode::parse, name + " has a damaged VDI header");
    }
    std::vector<u8> raw(static_cast<usize>(count * 4));
    if (auto r = f->read(blocks_at, raw); !r.ok()) {
        return r.error();
    }
    std::vector<u32> map(static_cast<usize>(count));
    for (usize i = 0; i < map.size(); ++i) {
        map[i] = static_cast<u32>(get_le(&raw[i * 4], 4));
    }
    VirtualDiskInfo info;
    info.format = VirtualDiskFormat::vdi;
    info.size = size / 512 * 512;
    info.block_bytes = type == kTypeFixed ? 0 : block;
    info.kind = type == kTypeFixed ? "fixed" : (type == kTypeDiff ? "differencing" : "dynamic");
    const bool differencing = type == kTypeDiff;
    std::array<u8, 16> parent_id{};
    std::memcpy(parent_id.data(), &h[0x1A8], 16);
    const std::filesystem::path path = f->path();
    std::vector<std::unique_ptr<RandomFile>> files;
    files.push_back(std::move(f));
    auto source = std::make_unique<VdiSource>(std::move(info), std::move(files), std::move(map), block, extra, data_at,
                                              differencing);
    if (differencing) {
        // VirtualBox keeps the parent in its media registry; Dub looks for a VDI file with that UUID next to the disk.
        std::vector<std::filesystem::path> candidates;
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(path.parent_path(), error)) {
            if (entry.path().extension() == ".vdi" || entry.path().extension() == ".VDI") {
                const auto id = vdi_uuid(entry.path());
                if (id && *id == parent_id) {
                    candidates.push_back(entry.path());
                }
            }
        }
        auto parent = open_parent(candidates, path, depth);
        if (!parent.ok()) {
            return parent.error();
        }
        source->set_parent(std::move(parent).value());
    }
    return std::unique_ptr<DiskSource>(std::move(source));
}

/// The header, the block map at 512 bytes, then the blocks from a multiple of 4 KiB. A fixed disk has every block;
/// a dynamic disk leaves out the blocks of zeros (free blocks).
Result<void> write_vdi(const DiskWrite& w) {
    const u32 block = w.options.block_bytes == 0 ? (u32{1} << 20U) : w.options.block_bytes;
    if (block < 4096 || block > (u32{1} << 28U) || (block & (block - 1)) != 0) {
        return fail(ErrorCode::invalid_argument, "The VDI block size must be a power of 2 from 4 KiB to 256 MiB");
    }
    const u64 count = (w.size + block - 1) / block;
    if (count > 0xFFFFFFF0U) {
        return fail(ErrorCode::invalid_argument, "The disk is too large for a VDI disk");
    }
    const u64 blocks_at = 512;
    const u64 data_at = (blocks_at + count * 4 + 4095) / 4096 * 4096;
    std::vector<u8> h(static_cast<usize>(blocks_at), 0);
    const std::string text = "<<< Oracle VM VirtualBox Disk Image >>>\n";
    std::memcpy(h.data(), text.data(), text.size());
    put_le(&h[64], kSignature, 4);
    put_le(&h[68], 0x00010001U, 4);
    put_le(&h[0x48], 0x190, 4);
    put_le(&h[0x4C], w.options.fixed ? kTypeFixed : kTypeDynamic, 4);
    put_le(&h[0x154], blocks_at, 4);
    put_le(&h[0x158], data_at, 4);
    put_le(&h[0x168], 512, 4);  // The sector size of the legacy geometry.
    put_le(&h[0x170], w.size, 8);
    put_le(&h[0x178], block, 4);
    put_le(&h[0x180], count, 4);
    const auto create = random_uuid();
    const auto modify = random_uuid();
    std::memcpy(&h[0x188], create.data(), 16);
    std::memcpy(&h[0x198], modify.data(), 16);
    put_le(&h[0x1D4], 512, 4);  // The sector size of the logical geometry.
    auto created = OutputFile::create(w.file);
    if (!created.ok()) {
        return created.error();
    }
    auto& out = *created.value();
    if (auto r = out.extend(data_at); !r.ok()) {
        return r;
    }
    std::vector<u8> map(static_cast<usize>(count * 4), 0);
    std::vector<u8> data(block);
    u32 allocated = 0;
    for (u64 b = 0; b < count; ++b) {
        if (is_cancelled(w.cancel)) {
            return cancelled();
        }
        std::fill(data.begin(), data.end(), u8{0});
        const u64 n = std::min<u64>(block, w.size - b * block);
        auto got = read_source_block(w, b * block, std::span<u8>(data).first(static_cast<usize>(n)));
        if (!got.ok()) {
            return got.error();
        }
        if (got.value() || w.options.fixed) {
            put_le(&map[static_cast<usize>(b * 4)], allocated, 4);
            ++allocated;
            if (auto r = out.append(data); !r.ok()) {
                return r;
            }
        } else {
            put_le(&map[static_cast<usize>(b * 4)], kFree, 4);
        }
        report(w.progress, b + 1, count);
    }
    put_le(&h[0x184], allocated, 4);
    if (auto r = out.write_at(0, h); !r.ok()) {
        return r;
    }
    if (auto r = out.write_at(blocks_at, map); !r.ok()) {
        return r;
    }
    return out.commit();
}

}  // namespace dc::fs::detail
