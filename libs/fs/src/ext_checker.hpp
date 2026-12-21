// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The read-only checker of ext2, ext3 and ext4 (check_ext()). Its passes follow e2fsck, in two files:
/// ext_check.cpp (the superblock, the group descriptors, the bitmaps, pass 1 over each inode with its extent tree or
/// block pointers, the journal, and pass 5 over the bitmaps and the counts) and ext_check_dirs.cpp (pass 2 over each
/// directory block and the htree index of each hashed folder, pass 3 over the folder tree from the root, and pass 4
/// over the link counts). ext_repair.cpp has the changes of the repair mode, as e2fsck makes them: it writes the
/// bitmaps, the counts and the checksums again, sets the link counts, removes the entries and the extents that are not
/// valid, copies the blocks that two files share, and connects the files that no folder names to lost+found.

#include "ext_meta.hpp"
#include "volume_checker.hpp"

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
    /// (the folder tree), pass 4 (link counts), then pass 5 (bitmaps and counts). In the repair mode it then writes
    /// the changed bitmaps, group descriptors and superblock.
    Result<void> check() override;

    /// Copies the blocks of the file that the repair can move (the second owner, or the first when the second is a
    /// structure of the volume), so that each file has its own blocks.
    void on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count) override;
    /// Clears the bits of blocks that no file uses.
    void on_lost(u64 first, u64 count) override;
    /// Sets the bits of blocks that a file uses.
    void on_free_in_use(u64 first, u64 count) override;

private:
    /// What holds a block number that the repair can change: an inode, an extent tree block or an indirect block.
    enum class Holder : u8 { inode, extent_block, indirect_block };
    /// The place of a block number in the volume.
    struct Slot {
        Holder holder{Holder::inode};  ///< What holds it.
        u64 id{0};                     ///< The inode number, or the block number of the holder.
        u32 seed{0};                   ///< The checksum seed of an extent tree block.
        u32 at{0};                     ///< The byte of the field in the holder.
    };
    /// The shape of the field of a block reference.
    enum class Shape : u8 { leaf, index, pointer };
    /// One reference of an inode to blocks, which the repair keeps to copy shared blocks.
    struct BlockRef {
        u64 start{0};              ///< The first block.
        u64 count{0};              ///< The blocks.
        u32 owner{0};              ///< The inode.
        Shape shape{Shape::leaf};  ///< An extent, an extent index or a block pointer.
        Slot slot;                 ///< Where the reference is.
    };
    /// The place of a directory entry: a block of a folder and the byte of the entry in it.
    struct EntryAt {
        u32 dir{0};    ///< The inode of the folder.
        u64 block{0};  ///< The block of the volume.
        u32 at{0};     ///< The byte of the entry in the block.
    };
    /// The kinds of block that the repair writes, for their checksum.
    enum class BlockKind : u8 { plain, extent, directory, xattr };
    /// The hash range of the names of each leaf block of a hashed folder (key: the logical block).
    using HashRanges = std::unordered_map<u64, std::pair<u64, u64>>;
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
        bool indexed{false};       ///< The folder has an htree index.
        bool casefold{false};      ///< The names compare without case: pass 2 does not check their hash.
        std::vector<DirRun> runs;  ///< Its blocks.
    };
    /// The facts of an inode that passes 2 to 5 need.
    struct InodeFacts {
        u16 mode{0};            ///< The mode (type and permissions).
        u16 links{0};           ///< The link count.
        bool in_bitmap{false};  ///< The inode bitmap marks it as used.
        u32 dtime{0};           ///< The time of the delete, or the next inode of the orphan list.
    };

    // ext_check.cpp

    /// Reads and checks the superblock; it fails with parse for a source without ext.
    Result<void> check_super();
    /// Reads the group descriptors, checks their checksums and places, and adds the structures of each group to the
    /// reserved runs.
    Result<void> check_groups();
    /// Reads the block and inode bitmaps of the groups and checks their checksums.
    Result<void> load_bitmaps();
    /// Checks that the bits of a bitmap block of a group after its bits (blocks or inodes) are set.
    void check_padding(u32 g, std::span<const u8> block, u64 bits, bool blocks);
    /// Reads the orphan list of the superblock.
    Result<void> load_orphans();
    /// Pass 1: reads the inode table of each group and checks each inode.
    Result<void> scan_inodes();
    /// Checks one inode of pass 1.
    void check_inode(u32 number, std::span<const u8> raw);
    /// Walks one node of an extent tree at a place: adds the blocks to the ledger and the runs of a directory to runs.
    /// It counts the blocks of the inode in blocks. It gives false when the header of the node is not valid.
    bool walk_extents(u32 number, u32 seed, std::span<const u8> node, const Slot& place, u32 depth, bool root,
                      u64& blocks, std::vector<DirRun>* runs, u64& next_logical);
    /// Walks an indirect block (level 1, 2 or 3) of the block pointers of an inode, which a slot names.
    void walk_pointers(u32 number, u64 block, const Slot& slot, u32 level, u64& logical, u64& blocks,
                       std::vector<DirRun>* runs);
    /// Adds a data run of an inode: it checks that the run is in the volume.
    bool add_data(u32 number, u64 start, u64 count, u64 logical, std::vector<DirRun>* runs);
    /// Checks the extended attribute block of an inode the first time that an inode names it. It gives false when
    /// the block is not an attribute block.
    bool check_xattr_block(u32 number, u64 block);
    /// One reserved GDT block: its place in the double indirect block of inode 7, its block, and its copies.
    struct ResizeBlock {
        u32 slot{0};               ///< The entry of the double indirect block.
        u64 primary{0};            ///< The block in group 0.
        std::vector<u64> backups;  ///< The copies in the groups with a superblock copy.
    };
    /// Gives the reserved GDT blocks that the resize inode lists.
    [[nodiscard]] std::vector<ResizeBlock> resize_layout() const;
    /// Checks the resize inode (inode 7) against the reserved GDT blocks.
    void check_resize_inode(std::span<const u8> raw, u64 offset);
    /// Checks the superblock of the journal (inode 8).
    void check_journal();
    /// Pass 5: compares the blocks of the files with the block bitmap, and the counts of the groups and of the
    /// superblock with the bitmaps.
    void check_counts();

    // ext_check_dirs.cpp

    /// Pass 2: reads each block of each directory and checks each entry.
    void check_directories();
    /// Checks the entries of one block of a directory. In the repair mode it changes the bytes and gives true when
    /// they must be written.
    bool check_dir_block(const Directory& dir, u64 logical, u64 block, std::span<u8> bytes,
                         std::unordered_set<std::string>& names, const HashRanges* ranges);
    /// Checks the htree index of a hashed folder: the root, the index nodes and the order of their hashes. It fills
    /// the hash range of each leaf block, and gives false when the index is not valid.
    bool check_htree(const Directory& dir, HashRanges& ranges);
    /// Gives the block of the volume of a logical block of a folder, or 0.
    [[nodiscard]] static u64 physical(const Directory& dir, u64 logical) noexcept;
    /// Pass 3: walks the folder tree from the root and finds the folders that it does not reach.
    void check_tree();
    /// Pass 4: compares the link count of each inode with the entries that name it.
    void check_links();

    // ext_repair.cpp

    /// Gives the byte offset of an inode in its table.
    [[nodiscard]] u64 inode_offset(u32 number) const noexcept;
    /// Reads an inode, changes it, sets its checksum and patches it.
    void edit_inode(u32 number, const std::function<void(std::span<u8>)>& change);
    /// Reads a block, changes it, sets the checksum of its kind and patches it.
    void edit_block(u64 block, BlockKind kind, u32 seed, const std::function<void(std::span<u8>)>& change);
    /// Changes the bytes of a holder from the byte of a slot.
    void edit_slot(const Slot& slot, const std::function<void(std::span<u8>)>& change);
    /// Removes the entries of an extent tree node at a place (sorted, each once) and moves the later entries down.
    void drop_extents(const Slot& node, const std::vector<usize>& entries);
    /// Frees an inode, as e2fsck clears it: the link count 0, the time of the delete, and the bit of the bitmap.
    void clear_inode(u32 number, std::string_view code, const std::string& why);
    /// Sets or clears the bit of an inode in the inode bitmap.
    void mark_inode(u32 number, bool used);
    /// Sets or clears the bits of blocks in the block bitmap.
    void mark_blocks(u64 first, u64 count, bool used);
    /// Gives the inode of lost+found in the root, or 0.
    [[nodiscard]] u32 find_lost_found();
    /// Adds an entry "#N" for an inode to lost+found. It gives false when the volume has no lost+found with room.
    bool reconnect(u32 number, std::string_view code);
    /// Removes the htree index of a folder: the folder becomes a list of entries that the system reads in order.
    void deindex(const Directory& dir, std::string_view code);
    /// Finds count free blocks in one run: free in the bitmap and in the ledger. It marks them as used.
    [[nodiscard]] std::optional<u64> allocate(u64 count);
    /// Copies the blocks of a reference to new blocks and points the reference to them.
    bool copy_blocks(const BlockRef& ref);
    /// Writes the resize inode again, as mke2fs makes it: a new double indirect block and the reserved GDT blocks.
    void rebuild_resize_inode();
    /// Writes the bitmaps of the changed groups, the changed group descriptors and the superblock.
    void write_metadata();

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
    u32 gdt_blocks_{0};                   ///< The blocks of the group descriptors.
    u64 last_written_{0};                 ///< The end of the written blocks of the inode that pass 1 reads.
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
    std::array<u32, 4> hash_seed_{};                              ///< The seed of the htree hash.
    u32 hash_unsigned_{0};                                        ///< 3 when the hashes are unsigned, else 0.

    // The state of the repair mode.
    std::vector<BlockRef> block_refs_;                           ///< The block references of the inodes.
    std::unordered_map<u32, std::vector<usize>> refs_by_owner_;  ///< The references of each inode, made when needed.
    std::vector<bool> block_bitmap_dirty_;                       ///< The block bitmap of each group changed.
    std::vector<bool> inode_bitmap_dirty_;                       ///< The inode bitmap of each group changed.
    std::vector<bool> group_dirty_;                              ///< The descriptor of each group changed.
    bool super_dirty_{false};                                    ///< The superblock changed.
    std::vector<LedgerExtent> allocated_;                        ///< The blocks that the repair took for copies.
    std::unordered_set<u64> copied_;              ///< The references that the repair copied (block, field).
    std::unordered_set<u64> bad_xattr_;           ///< The extended attribute blocks that are not valid.
    std::unordered_map<u32, usize> dir_index_;    ///< The place of each folder in dirs_.
    std::unordered_map<u32, EntryAt> dotdot_at_;  ///< The ".." entry of each folder.
    std::unordered_map<u32, EntryAt> parent_at_;  ///< The entry that names each folder in its parent.
    std::unordered_set<u32> deindexed_;           ///< The folders whose index the repair removed.
    u32 lost_found_{0};                           ///< The inode of lost+found, 0 for none.
    bool rebuild_resize_{false};                  ///< The resize inode must be written again.
    u32 dx_kind_{0};                              ///< The hash kind of the folder that pass 2 reads.
    bool need_deindex_{false};                    ///< Pass 2 changed a name of a hashed folder.
    bool rescan_{false};  ///< Pass 2 marked inodes that pass 1 did not read: the next pass reads their blocks.
};

}  // namespace dc::fs::detail
