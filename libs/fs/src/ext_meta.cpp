// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ext_meta.hpp"

#include <deckcast/base/hash.hpp>

#include "le_bytes.hpp"

#include <algorithm>
#include <array>

namespace dc::fs::detail::ext {
namespace {

/// Makes the table of the reflected crc16 with polynomial A001h.
constexpr std::array<u16, 256> make_crc16_table() noexcept {
    std::array<u16, 256> t{};
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? (c >> 1U) ^ 0xA001U : c >> 1U;
        }
        t[i] = static_cast<u16>(c);
    }
    return t;
}

constexpr auto kCrc16 = make_crc16_table();

/// Gives the raw crc32c of a little-endian u32.
u32 crc32c_u32(u32 seed, u32 value) noexcept {
    std::array<u8, 4> b{};
    put_le32(b.data(), value);
    return crc32c_raw(seed, b);
}

/// Gives the raw crc32c of a little-endian u64.
u32 crc32c_u64(u32 seed, u64 value) noexcept {
    std::array<u8, 8> b{};
    put_le64(b.data(), value);
    return crc32c_raw(seed, b);
}

/// Finds the tail entry of a directory leaf: the entries must end 12 bytes before the end, where the tail is.
bool has_dir_tail(std::span<const u8> block) noexcept {
    const usize top = block.size() - 12;
    usize at = 0;
    while (at < top) {
        const u16 rec = le16(&block[at + 4]);
        if (rec < 8 || (rec & 3U) != 0) {
            return false;
        }
        at += rec;
    }
    return at == top && le32(&block[top]) == 0 && le16(&block[top + 4]) == 12 && block[top + 6] == 0 &&
           block[top + 7] == 0xDE;
}

/// Finds the count and limit of an htree node or root, as e2fsprogs does. It gives 0 when the block is not one.
usize dx_count_offset(std::span<const u8> block) noexcept {
    const u16 rec = le16(&block[4]);
    if (rec == block.size() && block[6] == 0 && block[7] == 0) {
        return 8;
    }
    if (rec == 12 && le16(&block[16]) == block.size() - 12 && le32(&block[24]) == 0 && block[29] == 8) {
        return 32;
    }
    return 0;
}

}  // namespace

namespace {

/// Tells if a value is a power of a base (1 counts).
bool power_of(u64 value, u64 base) noexcept {
    while (value > 1 && value % base == 0) {
        value /= base;
    }
    return value == 1;
}

}  // namespace

/// Reads the features of the superblock, then applies the rule of the feature.
bool group_has_super(u32 group, std::span<const u8> super) noexcept {
    if (group == 0) {
        return true;
    }
    if ((le32(&super[sb::feature_compat]) & feature::compat_sparse_super2) != 0) {
        return group == le32(&super[sb::backup_bgs]) || group == le32(&super[sb::backup_bgs + 4]);
    }
    if (group == 1 || (le32(&super[sb::feature_ro_compat]) & feature::ro_sparse_super) == 0) {
        return true;
    }
    return (group & 1U) != 0 && (power_of(group, 3) || power_of(group, 5) || power_of(group, 7));
}

/// Adds the bytes to the raw state with the Crc32c of the base library.
u32 crc32c_raw(u32 seed, std::span<const u8> bytes) noexcept {
    Crc32c c(seed);
    c.update(bytes);
    return c.state();
}

/// Adds the bytes one at a time with the table.
u16 crc16(u16 crc, std::span<const u8> bytes) noexcept {
    for (const u8 b : bytes) {
        crc = static_cast<u16>((crc >> 8U) ^ kCrc16[(crc ^ b) & 0xFFU]);
    }
    return crc;
}

/// Reads the features and makes the seed: s_checksum_seed with CSUM_SEED, else the raw crc32c of the UUID.
Checksums::Checksums(std::span<const u8> super) {
    const u32 incompat = le32(&super[sb::feature_incompat]);
    const u32 ro = le32(&super[sb::feature_ro_compat]);
    metadata_ = (ro & feature::ro_metadata_csum) != 0;
    gdt_ = (ro & feature::ro_gdt_csum) != 0;
    std::copy_n(&super[sb::uuid], 16, uuid_.begin());
    seed_ =
        (incompat & feature::incompat_csum_seed) != 0 ? le32(&super[sb::checksum_seed]) : crc32c_raw(~u32{0}, uuid_);
}

/// Sets s_checksum to the raw crc32c of the bytes before it.
void Checksums::set_super(std::span<u8> super) const noexcept {
    if (metadata_) {
        put_le32(&super[sb::checksum], crc32c_raw(~u32{0}, super.first(sb::checksum)));
    }
}

/// Uses crc32c with the seed (METADATA_CSUM), or crc16 of the UUID, the group and the descriptor (GDT_CSUM).
void Checksums::set_group(std::span<u8> desc, u32 group) const noexcept {
    put_le16(&desc[gd::checksum], 0);
    if (metadata_) {
        const u32 c = crc32c_raw(crc32c_u32(seed_, group), desc);
        put_le16(&desc[gd::checksum], static_cast<u16>(c & 0xFFFFU));
    } else if (gdt_) {
        std::array<u8, 4> g{};
        put_le32(g.data(), group);
        u16 c = crc16(0xFFFF, uuid_);
        c = crc16(c, g);
        c = crc16(c, desc.first(gd::checksum));
        c = crc16(c, desc.subspan(gd::checksum + 2));
        put_le16(&desc[gd::checksum], c);
    }
}

/// Gives the raw crc32c of the bitmap bytes from the seed.
u32 Checksums::bitmap(std::span<const u8> bits) const noexcept {
    return crc32c_raw(seed_, bits);
}

/// Chains the inode number and the generation onto the seed.
u32 Checksums::inode_seed(u32 number, u32 generation) const noexcept {
    return crc32c_u32(crc32c_u32(seed_, number), generation);
}

/// Clears both halves, checksums the whole inode, and stores the low half (and the high half when the inode has
/// room for it).
void Checksums::set_inode(std::span<u8> inode, u32 number) const noexcept {
    if (!metadata_) {
        return;
    }
    const bool hi = inode.size() > 128 && le16(&inode[ino::extra_isize]) >= 4;
    put_le16(&inode[ino::checksum_lo], 0);
    if (hi) {
        put_le16(&inode[ino::checksum_hi], 0);
    }
    const u32 c = crc32c_raw(inode_seed(number, le32(&inode[ino::generation])), inode);
    put_le16(&inode[ino::checksum_lo], static_cast<u16>(c & 0xFFFFU));
    if (hi) {
        put_le16(&inode[ino::checksum_hi], static_cast<u16>(c >> 16U));
    }
}

/// The tail is after eh_max entries of 12 bytes.
void Checksums::set_extent_block(std::span<u8> block, u32 seed) const noexcept {
    if (!metadata_) {
        return;
    }
    const usize tail = 12 + 12 * usize{le16(&block[4])};
    if (tail + 4 <= block.size()) {
        put_le32(&block[tail], crc32c_raw(seed, block.first(tail)));
    }
}

/// A leaf has the checksum in its tail entry; an htree node has it after limit entries, with 4 reserved bytes and 4
/// zero bytes in the sum.
void Checksums::set_dir_block(std::span<u8> block, u32 seed) const noexcept {
    if (!metadata_) {
        return;
    }
    if (has_dir_tail(block)) {
        const usize top = block.size() - 12;
        put_le32(&block[top + 8], crc32c_raw(seed, block.first(top)));
        return;
    }
    const usize at = dx_count_offset(block);
    if (at == 0) {
        return;
    }
    const usize limit = le16(&block[at]);
    const usize count = le16(&block[at + 2]);
    const usize tail = at + limit * 8;
    if (tail + 8 > block.size() || count > limit) {
        return;
    }
    const std::array<u8, 4> zero{};
    u32 c = crc32c_raw(seed, block.first(at + count * 8));
    c = crc32c_raw(c, block.subspan(tail, 4));
    c = crc32c_raw(c, zero);
    put_le32(&block[tail + 4], c);
}

/// Sums the block number and the block with h_checksum (at 16) as zeros.
void Checksums::set_xattr_block(std::span<u8> block, u64 number) const noexcept {
    if (!metadata_) {
        return;
    }
    put_le32(&block[16], 0);
    put_le32(&block[16], crc32c_raw(crc32c_u64(seed_, number), block));
}

/// Sums the inode seed, the block number and the inode slots before the tail (magic and checksum, 8 bytes).
void Checksums::set_orphan_block(std::span<u8> block, u32 seed, u64 number) const noexcept {
    if (!metadata_) {
        return;
    }
    const usize tail = block.size() - 8;
    put_le32(&block[tail + 4], crc32c_raw(crc32c_u64(seed, number), block.first(tail / 4 * 4)));
}

/// Reads eh_entries entries of 12 bytes after the header.
std::vector<Extent> read_leaf(std::span<const u8> node) {
    const usize n = std::min<usize>(le16(&node[2]), (node.size() - 12) / 12);
    std::vector<Extent> out;
    out.reserve(n);
    for (usize i = 0; i < n; ++i) {
        const u8* e = &node[12 + 12 * i];
        Extent x;
        x.logical = le32(e);
        const u16 len = le16(e + 4);
        x.unwritten = len > 32768;
        x.count = x.unwritten ? static_cast<u16>(len - 32768) : len;
        x.start = (static_cast<u64>(le16(e + 6)) << 32U) | le32(e + 8);
        out.push_back(x);
    }
    return out;
}

/// Writes the entries and the entry count; the rest of the node stays.
void write_leaf(std::span<u8> node, const std::vector<Extent>& extents) noexcept {
    put_le16(&node[2], static_cast<u16>(extents.size()));
    for (usize i = 0; i < extents.size(); ++i) {
        u8* e = &node[12 + 12 * i];
        const auto& x = extents[i];
        put_le32(e, x.logical);
        put_le16(e + 4, static_cast<u16>(x.unwritten ? x.count + 32768U : x.count));
        put_le16(e + 6, static_cast<u16>(x.start >> 32U));
        put_le32(e + 8, static_cast<u32>(x.start));
    }
}

}  // namespace dc::fs::detail::ext
