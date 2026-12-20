// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The read-only checker of ext2, ext3 and ext4 (check_ext()). Its passes follow e2fsck, in two files:
/// ext_check.cpp (the superblock, the group descriptors, the bitmaps, pass 1 over each inode with its extent tree or
/// block pointers, the journal, and pass 5 over the bitmaps and the counts) and ext_check_dirs.cpp (pass 2 over each
/// directory block, pass 3 over the folder tree from the root, and pass 4 over the link counts).

#include "ext_meta.hpp"
#include "volume_checker.hpp"

#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dc::fs::detail {

/// The checker of ext2, ext3 and ext4. The ledger uses block numbers. Owners are inode numbers; an extended attribute
/// block that inodes share has the owner kXattrOwner + its block.
class ExtChecker final : public VolumeChecker {
public:
    /// Keeps the source and the options.
    ExtChecker(BlockSource& source, const CheckOptions& options) : VolumeChecker(source, options, "ext") {}

protected:
    /// Runs the passes: the superblock and the groups, pass 1 (inodes), the journal, pass 2 (directories), pass 3
    /// (the folder tree), pass 4 (link counts), then pass 5 (bitmaps and counts).
    Result<void> check() override;

private:
    /// One run of blocks of a directory: logical blocks from logical, at blocks from start.
    struct DirRun {
        u64 logical{0};  ///< The first block of the directory.
        u64 start{0};    ///< The first block of the volume.
        u64 count{0};    ///< The blocks.
    };
    /// A directory that pass 2 reads.
    struct Directory {
        u32 number{0};             ///< The inode number.
        u32 seed{0};               ///< The checksum seed of its blocks (inode number and generation).
        bool encrypted{false};     ///< The names are encrypted: pass 2 does not check their characters.
        std::vector<DirRun> runs;  ///< Its blocks.
    };
    /// The facts of an inode that passes 2 to 5 need.
    struct InodeFacts {
        u16 mode{0};            ///< The mode (type and permissions).
        u16 links{0};           ///< The link count.
        bool in_bitmap{false};  ///< The inode bitmap marks it as used.
    };

    // ext_check.cpp

    /// Reads and checks the superblock; it fails with parse for a source without ext.
    Result<void> check_super();
    /// Reads the group descriptors, checks their checksums and places, and adds the structures of each group to the
    /// reserved runs.
    Result<void> check_groups();
    /// Reads the block and inode bitmaps of the groups and checks their checksums.
    Result<void> load_bitmaps();
    /// Reads the orphan list of the superblock.
    Result<void> load_orphans();
    /// Pass 1: reads the inode table of each group and checks each inode.
    Result<void> scan_inodes();
    /// Checks one inode of pass 1.
    void check_inode(u32 number, std::span<const u8> raw);
    /// Walks one node of an extent tree: adds the blocks to the ledger and the runs of a directory to runs. It counts
    /// the blocks of the inode in blocks.
    void walk_extents(u32 number, u32 seed, std::span<const u8> node, u32 depth, bool root, u64& blocks,
                      std::vector<DirRun>* runs, u64& next_logical);
    /// Walks an indirect block (level 1, 2 or 3) of the block pointers of an inode.
    void walk_pointers(u32 number, u64 block, u32 level, u64& logical, u64& blocks, std::vector<DirRun>* runs);
    /// Adds a data run of an inode: it checks that the run is in the volume.
    bool add_data(u32 number, u64 start, u64 count, u64 logical, std::vector<DirRun>* runs);
    /// Checks the extended attribute block of an inode the first time that an inode names it.
    void check_xattr_block(u32 number, u64 block);
    /// Checks the superblock of the journal (inode 8).
    void check_journal();
    /// Pass 5: compares the blocks of the files with the block bitmap, and the counts of the groups and of the
    /// superblock with the bitmaps.
    void check_counts();

    // ext_check_dirs.cpp

    /// Pass 2: reads each block of each directory and checks each entry.
    void check_directories();
    /// Checks the entries of one block of a directory.
    void check_dir_block(const Directory& dir, u64 logical, u64 block, std::span<u8> bytes,
                         std::unordered_set<std::string>& names);
    /// Pass 3: walks the folder tree from the root and finds the folders that it does not reach.
    void check_tree();
    /// Pass 4: compares the link count of each inode with the entries that name it.
    void check_links();

    // Helpers.

    /// Gives the byte offset of a block.
    [[nodiscard]] u64 block_offset(u64 block) const noexcept { return block * bs_; }
    /// Tells if a block is a block of the volume after the boot block.
    [[nodiscard]] bool block_valid(u64 block) const noexcept { return block >= first_data_ && block < blocks_; }
    /// Gives the first block of a group.
    [[nodiscard]] u64 group_first(u32 g) const noexcept { return first_data_ + u64{g} * bpg_; }
    /// Gives the blocks of a group.
    [[nodiscard]] u64 group_len(u32 g) const noexcept { return std::min<u64>(bpg_, blocks_ - group_first(g)); }
    /// Reads a block number of a descriptor (the low half at lo, the high half 32 bytes later).
    [[nodiscard]] u64 desc_block(u32 g, usize lo) const noexcept;
    /// Reads a count of a descriptor (the low half at lo, the high half at hi).
    [[nodiscard]] u32 desc_count(u32 g, usize lo, usize hi) const noexcept;
    /// Gives the flags of a group.
    [[nodiscard]] u16 group_flags(u32 g) const noexcept;
    /// Gives the inodes of a group that are initialized in its table.
    [[nodiscard]] u32 initialized_inodes(u32 g) const noexcept;
    /// Tells if the inode bitmap marks an inode.
    [[nodiscard]] bool inode_marked(u32 number) const noexcept;
    /// Gives the type of a mode (the high 4 bits).
    [[nodiscard]] static u16 type_of(u16 mode) noexcept { return static_cast<u16>(mode & 0xF000U); }
    /// Gives the path of an inode from the names that pass 2 found, or "inode N".
    [[nodiscard]] std::string describe(u64 owner) const;

    /// The owner of a shared extended attribute block: this value plus the block number.
    static constexpr u64 kXattrOwner = u64{1} << 62U;

    std::vector<u8> super_;               ///< The superblock (1024 bytes).
    std::optional<ext::Checksums> csum_;  ///< The checksums of the volume.
    u32 bs_{0};                           ///< The bytes of one block.
    u32 bpg_{0};                          ///< The blocks of one group.
    u32 ipg_{0};                          ///< The inodes of one group.
    u32 first_data_{0};                   ///< The first block of group 0 (1 for blocks of 1024 bytes).
    u32 isz_{0};                          ///< The bytes of one inode.
    u32 incompat_{0};                     ///< The incompatible features.
    u32 compat_{0};                       ///< The compatible features.
    u32 ro_{0};                           ///< The read-only compatible features.
    u32 desc_size_{32};                   ///< The bytes of one group descriptor.
    u64 blocks_{0};                       ///< The blocks of the volume.
    u32 inodes_{0};                       ///< The inodes of the volume.
    u32 groups_{0};                       ///< The groups.
    u32 first_ino_{11};                   ///< The first inode that is not reserved.
    u32 itb_{0};                          ///< The blocks of the inode table of one group.
    std::vector<u8> gdt_;                 ///< The group descriptors.
    std::vector<bool> group_ok_;          ///< The structures of the group are in the volume.
    std::vector<u8> block_bitmap_;        ///< One bit for each block of the volume.
    std::vector<u8> inode_bitmap_;        ///< One bit for each inode (bit 0 for inode 1).
    std::vector<LedgerExtent> reserved_;  ///< The blocks of the superblock copies, descriptors, bitmaps and tables.
    ExtentLedger ledger_;                 ///< The blocks of each inode.
    std::vector<InodeFacts> facts_;       ///< The facts of each inode (index: inode number).
    std::vector<u32> refs_;               ///< The directory entries that name each inode.
    std::vector<Directory> dirs_;         ///< The directories for pass 2.
    std::unordered_map<u64, u32> xattr_refs_;  ///< The inodes that name each extended attribute block.
    std::unordered_map<u32, u32> parent_;      ///< The folder whose entry names each folder (not "." or "..").
    std::unordered_map<u32, u32> dotdot_;      ///< The ".." entry of each folder.
    std::unordered_map<u32, std::vector<u32>> children_;          ///< The folders that each folder names.
    std::unordered_map<u32, std::pair<u32, std::string>> names_;  ///< One parent folder and name of each inode.
    std::unordered_set<u32> orphans_;                             ///< The inodes of the orphan list.
    u64 journal_block_{0};                                        ///< The first block of the journal, 0 for none.
};

}  // namespace dc::fs::detail
