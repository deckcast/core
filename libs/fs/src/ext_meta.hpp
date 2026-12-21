// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The on-disk structures of ext2, ext3 and ext4 that the volume resize changes: the superblock, the group descriptors,
/// the inodes, the extent tree, the directory blocks, and their checksums (crc16 of GDT_CSUM, crc32c of
/// METADATA_CSUM). The offsets and the rules come from the ext4 disk layout of the Linux kernel documentation.

#include <deckcast/base/types.hpp>

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace dc::fs::detail::ext {

/// The offsets of the fields of the superblock.
namespace sb {
inline constexpr usize inodes_count = 0x00;        ///< u32
inline constexpr usize blocks_lo = 0x04;           ///< u32
inline constexpr usize r_blocks_lo = 0x08;         ///< u32
inline constexpr usize free_blocks_lo = 0x0C;      ///< u32
inline constexpr usize free_inodes = 0x10;         ///< u32
inline constexpr usize first_data_block = 0x14;    ///< u32
inline constexpr usize log_block_size = 0x18;      ///< u32
inline constexpr usize log_cluster_size = 0x1C;    ///< u32
inline constexpr usize blocks_per_group = 0x20;    ///< u32
inline constexpr usize clusters_per_group = 0x24;  ///< u32
inline constexpr usize inodes_per_group = 0x28;    ///< u32
inline constexpr usize magic = 0x38;               ///< u16, EF53h
inline constexpr usize state = 0x3A;               ///< u16: 1 clean, 2 errors
inline constexpr usize rev_level = 0x4C;           ///< u32
inline constexpr usize first_ino = 0x54;           ///< u32
inline constexpr usize inode_size = 0x58;          ///< u16
inline constexpr usize block_group_nr = 0x5A;      ///< u16
inline constexpr usize feature_compat = 0x5C;      ///< u32
inline constexpr usize feature_incompat = 0x60;    ///< u32
inline constexpr usize feature_ro_compat = 0x64;   ///< u32
inline constexpr usize uuid = 0x68;                ///< 16 bytes
inline constexpr usize volume_name = 0x78;         ///< 16 bytes
inline constexpr usize reserved_gdt = 0xCE;        ///< u16
inline constexpr usize journal_inum = 0xE0;        ///< u32
inline constexpr usize last_orphan = 0xE8;         ///< u32
inline constexpr usize hash_seed = 0xEC;           ///< 4 u32: the seed of the htree hash
inline constexpr usize def_hash_version = 0xFC;    ///< u8: the hash of new htree folders
inline constexpr usize desc_size = 0xFE;           ///< u16
inline constexpr usize jnl_blocks = 0x10C;         ///< 17 u32: the i_block of the journal, i_size_high, i_size
inline constexpr usize blocks_hi = 0x150;          ///< u32
inline constexpr usize flags = 0x160;              ///< u32: 1 signed htree hash, 2 unsigned htree hash
inline constexpr usize r_blocks_hi = 0x154;        ///< u32
inline constexpr usize free_blocks_hi = 0x158;     ///< u32
inline constexpr usize mmp_block = 0x168;          ///< u64
inline constexpr usize usr_quota_inum = 0x240;     ///< u32
inline constexpr usize grp_quota_inum = 0x244;     ///< u32
inline constexpr usize overhead_clusters = 0x248;  ///< u32
inline constexpr usize backup_bgs = 0x24C;         ///< 2 u32: the groups with backups (SPARSE_SUPER2)
inline constexpr usize lpf_ino = 0x268;            ///< u32
inline constexpr usize prj_quota_inum = 0x26C;     ///< u32
inline constexpr usize checksum_seed = 0x270;      ///< u32
inline constexpr usize orphan_file_inum = 0x280;   ///< u32
inline constexpr usize checksum = 0x3FC;           ///< u32
}  // namespace sb

/// The feature flags that the resize reads.
namespace feature {
inline constexpr u32 compat_dir_index = 0x20;
inline constexpr u32 compat_has_journal = 0x4;
inline constexpr u32 compat_resize_inode = 0x10;
inline constexpr u32 compat_sparse_super2 = 0x200;
inline constexpr u32 compat_orphan_file = 0x1000;
inline constexpr u32 incompat_compression = 0x1;
inline constexpr u32 incompat_filetype = 0x2;
inline constexpr u32 incompat_recover = 0x4;
inline constexpr u32 incompat_journal_dev = 0x8;
inline constexpr u32 incompat_meta_bg = 0x10;
inline constexpr u32 incompat_extents = 0x40;
inline constexpr u32 incompat_64bit = 0x80;
inline constexpr u32 incompat_mmp = 0x100;
inline constexpr u32 incompat_flex_bg = 0x200;
inline constexpr u32 incompat_ea_inode = 0x400;
inline constexpr u32 incompat_dirdata = 0x1000;
inline constexpr u32 incompat_csum_seed = 0x2000;
inline constexpr u32 incompat_largedir = 0x4000;
inline constexpr u32 incompat_inline_data = 0x8000;
inline constexpr u32 incompat_encrypt = 0x10000;
inline constexpr u32 incompat_casefold = 0x20000;
inline constexpr u32 ro_sparse_super = 0x1;
inline constexpr u32 ro_large_file = 0x2;
inline constexpr u32 ro_huge_file = 0x8;
inline constexpr u32 ro_dir_nlink = 0x20;
inline constexpr u32 ro_gdt_csum = 0x10;
inline constexpr u32 ro_bigalloc = 0x200;
inline constexpr u32 ro_metadata_csum = 0x400;
inline constexpr u32 ro_quota = 0x100;
}  // namespace feature

/// The offsets of the fields of a group descriptor (the high halves are in descriptors of 64 bytes).
namespace gd {
inline constexpr usize block_bitmap_lo = 0x00;
inline constexpr usize inode_bitmap_lo = 0x04;
inline constexpr usize inode_table_lo = 0x08;
inline constexpr usize free_blocks_lo = 0x0C;
inline constexpr usize free_inodes_lo = 0x0E;
inline constexpr usize used_dirs_lo = 0x10;
inline constexpr usize flags = 0x12;
inline constexpr usize block_bitmap_csum_lo = 0x18;
inline constexpr usize inode_bitmap_csum_lo = 0x1A;
inline constexpr usize itable_unused_lo = 0x1C;
inline constexpr usize checksum = 0x1E;
inline constexpr usize block_bitmap_hi = 0x20;
inline constexpr usize inode_bitmap_hi = 0x24;
inline constexpr usize inode_table_hi = 0x28;
inline constexpr usize free_blocks_hi = 0x2C;
inline constexpr usize free_inodes_hi = 0x2E;
inline constexpr usize used_dirs_hi = 0x30;
inline constexpr usize itable_unused_hi = 0x32;
inline constexpr usize block_bitmap_csum_hi = 0x38;
inline constexpr usize inode_bitmap_csum_hi = 0x3A;
inline constexpr u16 inode_uninit = 0x1;
inline constexpr u16 block_uninit = 0x2;
}  // namespace gd

/// The offsets of the fields of an inode.
namespace ino {
inline constexpr usize mode = 0x00;
inline constexpr usize size_lo = 0x04;
inline constexpr usize blocks_lo = 0x1C;
inline constexpr usize flags = 0x20;
inline constexpr usize block = 0x28;  ///< 60 bytes: the extent root or the block pointers
inline constexpr usize generation = 0x64;
inline constexpr usize file_acl_lo = 0x68;
inline constexpr usize size_high = 0x6C;
inline constexpr usize faddr = 0x70;
inline constexpr usize blocks_hi = 0x74;
inline constexpr usize file_acl_hi = 0x76;
inline constexpr usize checksum_lo = 0x7C;
inline constexpr usize extra_isize = 0x80;
inline constexpr usize checksum_hi = 0x82;
inline constexpr usize links_count = 0x1A;
inline constexpr usize dtime = 0x14;
inline constexpr u32 flag_encrypt = 0x800;
inline constexpr u32 flag_index = 0x1000;
inline constexpr u32 flag_huge_file = 0x40000;
inline constexpr u32 flag_extents = 0x80000;
inline constexpr u32 flag_inline_data = 0x10000000;
inline constexpr u32 flag_casefold = 0x40000000;
}  // namespace ino

/// The magic number of an extent header.
inline constexpr u16 kExtentMagic = 0xF30A;
/// The magic number of an extended attribute block.
inline constexpr u32 kXattrMagic = 0xEA020000U;

/// Tells if a group has a copy of the superblock and of the group descriptors: every group without SPARSE_SUPER;
/// groups 0, 1 and the powers of 3, 5 and 7 with it; group 0 and the two groups of s_backup_bgs with SPARSE_SUPER2.
[[nodiscard]] bool group_has_super(u32 group, std::span<const u8> super) noexcept;

/// Gives the raw crc32c (no first and last XOR) of bytes from a seed, as ext4 chains its checksums.
[[nodiscard]] u32 crc32c_raw(u32 seed, std::span<const u8> bytes) noexcept;

/// The checksums of one ext volume: which features it has and the seed of METADATA_CSUM.
class Checksums {
public:
    /// Reads the features, the UUID and the seed from the superblock.
    explicit Checksums(std::span<const u8> super);

    /// Tells if the volume has METADATA_CSUM.
    [[nodiscard]] bool metadata() const noexcept { return metadata_; }
    /// Tells if the group descriptors have a checksum (GDT_CSUM or METADATA_CSUM), which allows the uninit flags.
    [[nodiscard]] bool groups() const noexcept { return metadata_ || gdt_; }

    /// Sets the checksum of the superblock (1024 bytes).
    void set_super(std::span<u8> super) const noexcept;
    /// Sets the checksum of a group descriptor of desc.size() bytes.
    void set_group(std::span<u8> desc, u32 group) const noexcept;
    /// Gives the checksum of a block or inode bitmap of the bytes of one group.
    [[nodiscard]] u32 bitmap(std::span<const u8> bits) const noexcept;
    /// Gives the seed of the structures of one inode: the inode number and its generation.
    [[nodiscard]] u32 inode_seed(u32 number, u32 generation) const noexcept;
    /// Sets the checksum of an inode of inode.size() bytes.
    void set_inode(std::span<u8> inode, u32 number) const noexcept;
    /// Sets the checksum in the tail of an extent tree block.
    void set_extent_block(std::span<u8> block, u32 seed) const noexcept;
    /// Sets the checksum of a directory block: a leaf with a tail entry or an htree node. A block of another shape
    /// is left as it is.
    void set_dir_block(std::span<u8> block, u32 seed) const noexcept;
    /// Sets the checksum of an extended attribute block at a block number.
    void set_xattr_block(std::span<u8> block, u64 number) const noexcept;
    /// Sets the checksum of a block of the orphan file at a block number.
    void set_orphan_block(std::span<u8> block, u32 inode_seed, u64 number) const noexcept;

private:
    bool metadata_{false};
    bool gdt_{false};
    u32 seed_{0};
    std::array<u8, 16> uuid_{};
};

/// The hashes of the htree index of a folder (dx_root.hash_version). The unsigned kinds are the signed kinds + 3: the
/// superblock flags choose them for the folders that give the signed kind.
namespace dx {
inline constexpr u32 legacy = 0;
inline constexpr u32 half_md4 = 1;
inline constexpr u32 tea = 2;
inline constexpr u32 unsigned_offset = 3;
inline constexpr u32 siphash = 6;
}  // namespace dx

/// Gives the htree hash of a name: the hash of the kind (legacy, half MD4 or TEA, signed or unsigned, 0 to 5) from the
/// seed of the superblock, with the low bit clear, as the folder index keeps it. The algorithms come from the ext4
/// disk layout of the Linux kernel documentation. It gives nothing for another kind.
[[nodiscard]] std::optional<u32> dx_hash(std::span<const u8> name, u32 kind, std::span<const u32, 4> seed) noexcept;

/// One extent of a leaf of the extent tree.
struct Extent {
    u32 logical{0};         ///< The first block of the file.
    u16 count{0};           ///< The blocks.
    bool unwritten{false};  ///< The extent is allocated but reads as zeros.
    u64 start{0};           ///< The first block of the volume.
};

/// Reads the extents of a leaf node (the header and the entries).
[[nodiscard]] std::vector<Extent> read_leaf(std::span<const u8> node);
/// Writes the entries of a leaf node after its header. The node must have room for them.
void write_leaf(std::span<u8> node, const std::vector<Extent>& extents) noexcept;

}  // namespace dc::fs::detail::ext
