// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The read-only checkers of HFS (check_hfs()) and HFS+ and HFSX (check_hfsplus()). Their phases follow fsck_hfs: the
/// volume header (HFS: the master directory block), the extents overflow file, the catalog file, the multi-linked
/// files (HFS+), the catalog hierarchy, the extended attributes file (HFS+), the volume bitmap and the volume
/// information. Both file systems keep their metadata in B-trees with the same node layout, so the base class
/// HfsTreeChecker checks the B-trees, the forks, the catalog hierarchy and the bitmap; the subclasses give the key
/// order and decode the records (hfs_check.cpp and hfsplus_check.cpp).
///
/// The repair mode of HFS+ (hfs_repair.cpp and hfsplus_repair.cpp) follows fsck_hfs. A record change edits the copy
/// of the record that the walk keeps; a change of the records of a tree (a record to add or remove), or a tree with
/// damage, makes the repair write the whole tree again from its leaf records at the end of the pass.

#include "le_bytes.hpp"
#include "volume_checker.hpp"

#include <array>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dc::fs::detail {

/// The values of the B-trees of HFS and HFS+ that the checker and its repair share.
namespace btree {
/// The node kinds of a node descriptor.
inline constexpr s8 kLeafNode = -1;
inline constexpr s8 kIndexNode = 0;
inline constexpr s8 kHeaderNode = 1;
inline constexpr s8 kMapNode = 2;
/// The bytes of a node descriptor.
inline constexpr usize kDescriptorBytes = 14;
/// The bytes of the user data record of the header node, and the offset of its map record.
inline constexpr usize kUserDataBytes = 128;
inline constexpr usize kHeaderMapAt = 248;
/// The attribute of a B-tree with index keys of their own length (kBTVariableIndexKeysMask).
inline constexpr u32 kVariableIndexKeys = 0x4;

/// Tells if bit i of a bitmap with the high bit first is set.
[[nodiscard]] inline bool msb_bit(std::span<const u8> bitmap, u64 i) noexcept {
    return i / 8 < bitmap.size() &&
           ((u32{bitmap[static_cast<usize>(i / 8)]} >> static_cast<u32>(7U - i % 8U)) & 1U) != 0;
}
}  // namespace btree

/// The base class of the HFS and HFS+ checkers. The ledger uses allocation blocks; owners are catalog node IDs.
class HfsTreeChecker : public VolumeChecker {
public:
    /// The runs of a fork: the first allocation block and the blocks of each.
    using BlockRuns = std::vector<std::pair<u32, u32>>;
    /// compare_keys() gives this when it cannot tell the order of two keys (a name with characters that the check
    /// does not fold).
    static constexpr int kOrderUnknown = 2;

    /// Compares two values: -1, 0 or 1.
    template <typename T>
    [[nodiscard]] static int order(T a, T b) noexcept {
        return a < b ? -1 : (a > b ? 1 : 0);
    }

    /// Compares two catalog keys: the parent ID at byte 2, then the names. name(key) gives the name of a key, or no
    /// value for a key that is not valid. names(a, b) compares two names.
    template <class Name, class Names>
    [[nodiscard]] static int compare_catalog_keys(std::span<const u8> a, std::span<const u8> b, Name name,
                                                  Names names) {
        const auto na = name(a);
        const auto nb = name(b);
        if (!na || !nb) {
            return kOrderUnknown;
        }
        if (const int c = order(be32(a.data() + 2), be32(b.data() + 2)); c != 0) {
            return c;
        }
        return names(*na, *nb);
    }

protected:
    /// Keeps the source, the options and the name of the file system.
    HfsTreeChecker(BlockSource& source, const CheckOptions& options, std::string file_system)
        : VolumeChecker(source, options, std::move(file_system)) {
        report_own_overlaps();
    }

    /// The B-trees of a volume.
    enum class TreeKind : u8 { extents, catalog, attributes };

    /// The index of no leaf record.
    static constexpr usize kNoRecord = ~usize{0};

    /// A leaf record that the repair mode keeps.
    struct LeafRecord {
        std::vector<u8> key;   ///< The key, with its length.
        std::vector<u8> data;  ///< The data.
        u64 at{0};             ///< The byte offset of the data in the B-tree file.
        bool dropped{false};   ///< The repair removes the record.
    };

    /// The fork types of the extent keys.
    static constexpr u8 kDataFork = 0x00;
    static constexpr u8 kResourceFork = 0xFF;
    /// The catalog node IDs of the parent of the root folder, of the root folder and of the first user file.
    static constexpr u32 kRootParent = 1;
    static constexpr u32 kRootFolder = 2;
    static constexpr u32 kFirstUserId = 16;

    /// A B-tree file in memory, with the facts of its header node.
    struct BTree {
        TreeKind kind{TreeKind::catalog};         ///< The tree.
        const char* name{""};                     ///< Its name in the findings, for example "catalog".
        std::vector<u8> bytes;                    ///< The bytes of the B-tree file.
        std::vector<std::pair<u64, u64>> places;  ///< The volume byte offset and the bytes of each run of the file.
        u32 node_size{0};                         ///< The bytes of one node.
        u32 root{0};                              ///< The root node, or 0 for an empty tree.
        u32 depth{0};                             ///< The levels of the tree.
        u32 first_leaf{0};                        ///< The first leaf node.
        u32 last_leaf{0};                         ///< The last leaf node.
        u32 leaf_records{0};                      ///< The leaf records.
        u32 total_nodes{0};                       ///< The nodes of the tree.
        u32 free_nodes{0};                        ///< The free nodes.
        u16 max_key{0};                           ///< The largest key length.
        u32 clump{0};                             ///< The clump size of the header node.
        u16 expected_max_key{0};                  ///< The largest key length of the kind of tree, or 0.
        u32 attributes{0};                        ///< The attributes of the tree (big keys, variable index keys).
        u8 compare_type{0};                       ///< The key compare type (HFSX: 0xBC binary, 0xCF case folding).
        // The repair mode.
        bool loaded{false};               ///< The header node is valid.
        bool damaged{false};              ///< The walk did not reach all records: the repair scans the leaves.
        bool unsorted{false};             ///< Two leaf keys are not in order or are the same.
        bool rebuild{false};              ///< The repair writes the tree again.
        const char* cause{nullptr};       ///< The code of the first finding that needs the rebuild.
        std::vector<LeafRecord> records;  ///< The leaf records in the order of the walk.
        std::vector<LeafRecord> added;    ///< The records that the repair adds.
        std::vector<u8> visited;          ///< The nodes that the walk reached.
        std::vector<u32> map_nodes;       ///< The map nodes in the chain of the header node.
        std::vector<std::pair<u64, u64>> map_places;  ///< The byte offset in the file and the bytes of each map record.
    };

    /// A file or folder record of the catalog.
    struct CatalogItem {
        u32 parent{0};                 ///< The catalog node ID of its folder.
        std::string name;              ///< The name bytes of its key (UTF-16BE for HFS+, Mac Roman for HFS).
        u32 valence{0};                ///< A folder: the items in it that its record gives.
        u32 children{0};               ///< A folder: the items in it that the catalog has.
        u32 subfolders{0};             ///< A folder: the folders in it that the catalog has.
        u32 folder_count{0};           ///< An HFSX folder with a folder count: the count that its record gives.
        u64 offset{0};                 ///< The byte offset of the record.
        bool folder{false};            ///< The item is a folder.
        bool needs_thread{true};       ///< The item must have a thread record (HFS: folders, and files with the flag).
        bool has_folder_count{false};  ///< The record has a folder count.
        usize record{kNoRecord};       ///< The repair mode: the index of the leaf record.
    };

    /// A thread record of the catalog: the key of the record of its item.
    struct ThreadRecord {
        u32 parent{0};            ///< The catalog node ID of the folder of the item.
        std::string name;         ///< The name bytes of the item.
        u64 offset{0};            ///< The byte offset of the record.
        bool folder{false};       ///< A folder thread.
        usize record{kNoRecord};  ///< The repair mode: the index of the leaf record.
    };

    /// The facts of a fork for its repair (add_fork()).
    struct ForkState {
        u32 cnid{0};      ///< The catalog node ID.
        u8 fork{0};       ///< The fork type.
        u64 size{0};      ///< The logical size.
        u32 blocks{0};    ///< The allocation blocks that the record gives.
        u64 counted{0};   ///< The blocks of all extents.
        u64 valid{0};     ///< The blocks before the first extent that is not in the volume or not in its place.
        bool gap{false};  ///< An empty extent has a start block or comes before a used extent.
    };

    // Hooks of the subclasses.

    /// Tells if the keys have a 16-bit length (HFS+) or an 8-bit length (HFS).
    [[nodiscard]] virtual bool big_keys() const noexcept = 0;
    /// Compares two keys of a tree: less than 0, 0 or more than 0, or kOrderUnknown.
    [[nodiscard]] virtual int compare_keys(const BTree& tree, std::span<const u8> a, std::span<const u8> b) const = 0;
    /// Decodes a leaf record of a tree. offset is its byte offset in the volume.
    virtual void leaf_record(BTree& tree, std::span<const u8> key, std::span<const u8> data, u64 offset) = 0;
    /// Gives the text of a name of the catalog.
    [[nodiscard]] virtual std::string name_text(const std::string& name) const = 0;
    /// In the repair mode, add_fork() calls this for a fork with a finding. The base does nothing.
    virtual void repair_fork(const ForkState& state);
    /// The changes of the catalog hierarchy that check_hierarchy() asks of the repair mode.
    enum class ItemFix : u8 {
        valence,         ///< Set the valence of a folder to value.
        folder_count,    ///< Set the folder count of a folder to value.
        thread_missing,  ///< Add the thread record of an item.
        thread_invalid,  ///< Write the thread record of an item again.
        thread_orphan,   ///< Remove a thread record that has no item.
        reconnect,       ///< Move an item that the root does not reach to lost+found.
    };
    /// In the repair mode, check_hierarchy() calls this for each change of an item. The base does nothing.
    virtual void repair_item(u32 cnid, ItemFix fix, u32 value);
    /// In the repair mode, check_hierarchy() calls this when a count of the volume header is wrong: the files, the
    /// folders and the next free catalog node ID. The base does nothing.
    virtual void repair_counts(u64 files, u64 folders, u32 next_id);

    // Services of the base class.

    /// Gives the byte offset of an allocation block.
    [[nodiscard]] u64 block_offset(u64 block) const noexcept { return first_block_ + block * block_size_; }
    /// Adds the runs of the extents overflow file of a fork to its first runs, and checks them against the blocks of
    /// the fork. It gives the runs, in valid the blocks before the first run that is not in the volume or not in its
    /// place, and in gap whether an empty extent has a start block or comes before a used extent.
    BlockRuns full_runs(u32 cnid, u8 fork, const BlockRuns& first, u32 blocks, u64& valid, bool& gap);
    /// Checks a fork (the size against its blocks, the runs in the volume) and adds its runs to the ledger. It gives
    /// the runs.
    BlockRuns add_fork(u32 cnid, u8 fork, u64 size, u32 blocks, const BlockRuns& first);
    /// Gives the text of a fork for a finding: a special file, or the data or resource fork of a catalog record. The
    /// check makes it only for a finding, because a path costs more than the check of a fork.
    [[nodiscard]] std::string fork_text(u32 cnid, u8 fork) const;
    /// Reads a B-tree file into memory. It adds a finding and gives false when it cannot.
    bool load_tree(BTree& tree, const BlockRuns& runs, u64 size);
    /// Checks a B-tree: the header node, each node from the root (descriptor, record offsets, key order, index keys,
    /// heights), the sibling links of each level, the leaf count and the node map. It gives each leaf record to
    /// leaf_record() in the order of the keys.
    void check_tree(BTree& tree);
    /// Adds a file or folder record of the catalog.
    void add_item(u32 cnid, CatalogItem item);
    /// Adds a thread record of the catalog.
    void add_thread(u32 cnid, ThreadRecord thread, u64 offset);
    /// Checks the catalog hierarchy: the root, the thread of each record and the record of each thread, the parent
    /// of each item, the valence of each folder, the folder tree, the catalog node IDs and the counts of the volume
    /// header.
    void check_hierarchy(u64 header_files, u64 header_folders, u32 next_id, bool ids_reused);
    /// Gives the overflow extents of forks that no catalog record or special file uses.
    void check_overflow_orphans();
    /// Compares the volume bitmap (bit 0 is the high bit of byte 0) with the ledger, and the free blocks of the
    /// volume header with the bitmap.
    void check_bitmap(std::span<const u8> bitmap, const std::vector<LedgerExtent>& reserved, u64 header_free);
    /// Gives the path of a catalog node ID, or its number when the catalog cannot give it.
    [[nodiscard]] std::string describe(u64 cnid) const;
    /// Gives the volume byte offset of a byte of a B-tree file.
    [[nodiscard]] static u64 tree_offset(const BTree& tree, u64 at) noexcept;

    // Services of the repair mode (hfs_repair.cpp).

    /// Tells if the repair may change more than the trees in this pass: no tree has damage that hides records.
    [[nodiscard]] bool may_fix() const noexcept { return repairing() && !tree_damaged_; }
    /// Writes bytes at a byte offset of a B-tree file, across the runs of the file.
    void write_tree(const BTree& tree, u64 at, std::span<const u8> bytes);
    /// Changes bytes of the data of a leaf record, in its copy and on the volume.
    void edit_record(BTree& tree, usize record, usize at, std::span<const u8> bytes);
    /// Changes a big-endian value of 4 bytes of the data of a leaf record.
    void edit_record32(BTree& tree, usize record, usize at, u32 value);
    /// Writes a 16-bit value in big-endian order at a byte offset of the data of a leaf record.
    void edit_record16(BTree& tree, usize record, usize at, u16 value);
    /// Cuts the data of a leaf record to a length, and asks for the rebuild of the tree.
    void trim_record(BTree& tree, usize record, usize bytes, const char* code);
    /// Removes a leaf record: the tree is written again at the end of the pass.
    void drop_record(BTree& tree, usize record);
    /// Removes the leaf record that leaf_record() decodes, because it is not valid, and adds the action.
    void drop_bad_record(BTree& tree, const char* code, u64 offset);
    /// Adds a leaf record: the tree is written again at the end of the pass.
    void add_record(BTree& tree, std::vector<u8> key, std::vector<u8> data);
    /// Writes a tree again from its leaf records when the repair changed its records or found damage. It gives
    /// false when the records do not fit in the nodes of the file or their order is not known.
    bool rebuild_tree(BTree& tree);
    /// Gives a free run of allocation blocks that no fork uses, and marks it as used in the repaired bitmap.
    [[nodiscard]] std::optional<u32> allocate(u32 count);
    /// Copies allocation blocks to other blocks.
    bool copy_blocks(u32 from, u32 to, u32 count);
    /// Writes the bytes of the repaired bitmap that changed.
    void write_bitmap();
    /// Frees a run of blocks in the repaired bitmap.
    void on_lost(u64 first, u64 count) override;
    /// Marks a run of blocks as used in the repaired bitmap.
    void on_free_in_use(u64 first, u64 count) override;

    u64 first_block_{0};  ///< The byte offset of allocation block 0.
    u32 block_size_{0};   ///< The bytes of an allocation block.
    u32 blocks_{0};       ///< The allocation blocks of the volume.
    ExtentLedger ledger_;
    /// The extents overflow records: (catalog node ID, fork type) to the first file block of each record to its runs.
    std::map<std::pair<u32, u8>, std::map<u32, BlockRuns>> overflow_;
    std::set<std::pair<u32, u8>> overflow_used_;  ///< The forks of overflow_ that a fork used.
    /// The repair mode: the leaf record of each record of overflow_, by the same keys.
    std::map<std::pair<u32, u8>, std::map<u32, usize>> overflow_records_;
    BTree* extents_tree_{nullptr};                ///< The extents overflow tree of the subclass, for the repair mode.
    std::unordered_map<u32, CatalogItem> items_;  ///< The file and folder records by catalog node ID.
    std::unordered_map<u32, ThreadRecord> threads_;  ///< The thread records by catalog node ID.
    // The repair mode.
    usize current_record_{kNoRecord};                 ///< The leaf record that leaf_record() decodes.
    bool tree_damaged_{false};                        ///< A tree has damage that hides records: only the trees change.
    bool rescan_{false};                              ///< The records change: the counts and the free blocks wait.
    std::vector<u8> bitmap_;                          ///< The volume bitmap as read (bit 0 is the high bit of byte 0).
    std::vector<u8> bitmap_fixed_;                    ///< The repaired volume bitmap.
    std::vector<LedgerExtent> reserved_;              ///< The blocks that the file system uses without an owner.
    std::vector<std::pair<u64, u64>> bitmap_places_;  ///< The volume byte offset and the bytes of each run.

private:
    /// Walks one node and its subtree. It gives false to stop the walk of the parent.
    void walk_node(BTree& tree, u32 node, u32 height, std::span<const u8> parent_key, std::vector<u8>& visited,
                   std::vector<std::vector<u32>>& levels, std::vector<u8>& last_key, u32& leaf_count);
    /// Gives the key and the data of record i of a node, or false when its offsets or its key length are not valid.
    bool record_of(const BTree& tree, std::span<const u8> node, u16 count, u16 i, bool index, std::span<const u8>& key,
                   std::span<const u8>& data) const;
    /// Gives the node map: one bit for each node (bit 0 is the high bit of byte 0).
    std::vector<u8> node_map(BTree& tree);
    /// Marks a tree as damaged (the walk did not reach all records).
    void damage(BTree& tree, const char* code) noexcept;
    /// Asks for a rebuild of a tree whose walk reached all records (repair mode).
    void need_rebuild(BTree& tree, const char* code) noexcept;
    /// Collects the records of the leaf nodes that the walk or the chain of leaves reaches, for a tree with damage.
    void scan_leaves(BTree& tree);
    /// Gives the leaf records of a tree in key order for a rebuild, or nothing when the order is not known.
    std::optional<std::vector<const LeafRecord*>> sorted_records(BTree& tree);
};

/// The values of HFS+ that the checker and its repair share.
namespace hfsplus {
/// The byte offset of the volume header.
inline constexpr u64 kHeaderOffset = 1024;
/// The bits of the volume attributes.
inline constexpr u32 kUnmounted = 1U << 8U;
inline constexpr u32 kInconsistent = 1U << 11U;
/// The catalog record types.
inline constexpr u16 kFolderRecord = 1;
inline constexpr u16 kFileRecord = 2;
inline constexpr u16 kFolderThread = 3;
inline constexpr u16 kFileThread = 4;
/// The folder flag of an HFSX folder record with a folder count (kHFSHasFolderCountMask).
inline constexpr u16 kHasFolderCount = 0x0010;
/// The largest key length of the catalog B-tree.
inline constexpr u16 kCatalogKeyBytes = 516;
/// The largest key length of the extents overflow B-tree.
inline constexpr u16 kExtentKeyBytes = 10;
/// The largest key length of the attributes B-tree.
inline constexpr u16 kAttributeKeyBytes = 266;
/// The default clump size that mkfs.hfsplus writes in the volume header.
inline constexpr u32 kDefaultClump = 65536;
}  // namespace hfsplus

/// The checker of HFS+ and HFSX (hfsplus_check.cpp).
class HfsPlusChecker final : public HfsTreeChecker {
public:
    /// Keeps the source and the options.
    HfsPlusChecker(BlockSource& source, const CheckOptions& options) : HfsTreeChecker(source, options, "HFS+") {}

    /// Gives the case-insensitive order of HFS+ names (FastUnicodeCompare of TN1150) or the binary order of HFSX,
    /// for two names of UTF-16BE bytes.
    [[nodiscard]] static int compare_names(std::span<const u8> a, std::span<const u8> b, bool binary);

protected:
    /// Runs the phases of fsck_hfs.
    Result<void> check() override;
    /// Gives true: HFS+ keys have a 16-bit length.
    [[nodiscard]] bool big_keys() const noexcept override { return true; }
    /// Compares two keys of the extents, catalog or attributes tree.
    [[nodiscard]] int compare_keys(const BTree& tree, std::span<const u8> a, std::span<const u8> b) const override;
    /// Decodes a leaf record of a tree.
    void leaf_record(BTree& tree, std::span<const u8> key, std::span<const u8> data, u64 offset) override;
    /// Turns UTF-16BE name bytes into UTF-8.
    [[nodiscard]] std::string name_text(const std::string& name) const override;

private:
    /// An attribute fork whose extent records can follow.
    struct PendingFork {
        u32 file{0};       ///< The catalog node ID of the file.
        std::string name;  ///< The name of the attribute (UTF-16BE bytes).
        u64 size{0};       ///< The logical size.
        u32 blocks{0};     ///< The allocation blocks that the fork record gives.
        BlockRuns runs;    ///< The runs so far.
        u32 counted{0};    ///< The blocks of the runs so far.
        bool open{false};  ///< A fork record started it.
    };

    /// Compares the fields of the backup volume header that do not change.
    void check_backup_header(std::span<u8> vh, u64 volume_bytes);
    /// Reads the journal info block and the journal header.
    void check_journal(u32 info_block);
    /// Keeps the extents of an overflow record.
    void extent_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset);
    /// Decodes a folder, file or thread record.
    void catalog_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset);
    /// Decodes an attribute record.
    void attribute_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset);
    /// Checks the attribute fork of the records before and adds its runs to the ledger.
    void finish_attribute_fork();
    /// Checks the hard links against the inodes of the private folders.
    void check_hard_links();
    /// Checks the attribute flags of the catalog records against the attributes file.
    void check_xattr_flags();
    /// Checks the clump sizes of the B-tree files and the next allocation block in the volume header.
    void check_tree_clumps(std::span<const u8> vh);

    // The repair mode (hfsplus_repair.cpp).

    /// Where the fork data of a fork of a catalog file record is.
    struct ForkRef {
        usize record{kNoRecord};  ///< The leaf record of the catalog.
        u32 at{0};                ///< The byte offset of the fork data in the data of the record.
    };
    /// One extent descriptor of a fork, in a catalog record or in an extents overflow record.
    struct ExtentSlot {
        BTree* tree{nullptr};     ///< The tree of the record.
        usize record{kNoRecord};  ///< The leaf record.
        u32 at{0};                ///< The byte offset of the descriptor in the data of the record.
        u32 start{0};             ///< The first allocation block.
        u32 count{0};             ///< The allocation blocks.
        u64 file_block{0};        ///< The first file block of the extent.
    };

    /// Cuts or corrects the block count and the size of a fork of a catalog file record.
    void repair_fork(const ForkState& state) override;
    /// Changes a folder record or a thread record, or moves an item to lost+found.
    void repair_item(u32 cnid, ItemFix fix, u32 value) override;
    /// Sets the file count, the folder count and the next free catalog node ID of the volume header.
    void repair_counts(u64 files, u64 folders, u32 next_id) override;
    /// Copies the extent of a file that holds shared blocks to new blocks, or cuts the file when the volume has no
    /// room.
    void on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count) override;
    /// Gives the extent descriptors of a fork of a catalog file record, in the order of the file blocks.
    [[nodiscard]] std::vector<ExtentSlot> extent_slots(u32 cnid, u8 fork) const;
    /// Cuts a fork to its first blocks: the extents after them go, and the size and the block count fit.
    void truncate_fork(u32 cnid, u8 fork, u64 keep, u64 size);
    /// Gives the catalog node ID of lost+found in the root, and makes the folder when it is not there. It gives 0
    /// when it cannot.
    u32 lost_found();
    /// Moves an item to lost+found: a new key, and a new thread record.
    void reconnect(u32 cnid);
    /// Adds the thread record of an item, in place of a thread that the repair adds in this pass.
    void put_thread(u32 cnid, bool folder, u32 parent, const std::string& name);
    /// Gives a new catalog node ID.
    u32 new_id();
    /// Writes the repaired volume header and its backup.
    void write_header(u64 volume_bytes);

    BTree extents_;
    BTree catalog_;
    BTree attributes_;
    bool hfsx_{false};    ///< The signature is "HX".
    bool binary_{false};  ///< The catalog uses binary name order.
    u64 encodings_{0};    ///< The bits of the text encodings of the names of the catalog.
    PendingFork pending_;
    std::unordered_map<std::string, u32> links_;             ///< "iNode12" or "dir_34" to the hard links that name it.
    std::vector<std::pair<u32, std::string>> link_records_;  ///< Each hard link and the inode that it names.
    std::unordered_map<u32, u32> link_counts_;               ///< The BSD special field of each record.
    std::map<u32, u16> file_modes_;                          ///< The BSD file mode of each file record.
    std::map<u32, u16> item_flags_;                          ///< The flags of each file and folder record.
    std::set<u32> xattr_files_;                              ///< The IDs with an extended attribute.
    std::set<u32> security_files_;                           ///< The IDs with an access control list.
    // The repair mode.
    std::array<u8, 512> vh_{};       ///< The repaired volume header.
    std::array<u8, 512> vh_read_{};  ///< The volume header as read.
    bool backup_differs_{false};     ///< The backup volume header is not the same as the main one.
    u32 next_id_{0};                 ///< The next free catalog node ID after the IDs that the repair gave.
    std::map<std::pair<u32, u8>, ForkRef> fork_refs_;  ///< The fork data of each fork of a file record.
    std::vector<usize> pending_records_;               ///< The leaf records of the attribute fork in pending_.
    u32 lost_found_{0};                                ///< The catalog node ID of lost+found, once known.
    std::set<std::string> lost_found_names_;           ///< The names in lost+found.
    std::set<std::pair<u64, u32>> moved_;              ///< The extent descriptors that the repair moved or cut.
    std::set<u32> reconnected_;                        ///< The items that the repair moved to lost+found.
    bool journal_pending_{false};                      ///< The journal may have transactions to replay.
};

/// The checker of HFS, the Mac OS Standard format (hfs_check.cpp).
class HfsChecker final : public HfsTreeChecker {
public:
    /// Keeps the source and the options.
    HfsChecker(BlockSource& source, const CheckOptions& options) : HfsTreeChecker(source, options, "HFS") {}

protected:
    /// Runs the phases of fsck_hfs for HFS.
    Result<void> check() override;
    /// Gives false: HFS keys have an 8-bit length.
    [[nodiscard]] bool big_keys() const noexcept override { return false; }
    /// Compares two keys of the extents or catalog tree.
    [[nodiscard]] int compare_keys(const BTree& tree, std::span<const u8> a, std::span<const u8> b) const override;
    /// Decodes a leaf record of a tree.
    void leaf_record(BTree& tree, std::span<const u8> key, std::span<const u8> data, u64 offset) override;
    /// Turns Mac Roman name bytes into UTF-8.
    [[nodiscard]] std::string name_text(const std::string& name) const override;

private:
    /// Decodes a folder, file or thread record.
    void catalog_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset);

    BTree extents_;
    BTree catalog_;
};

}  // namespace dc::fs::detail
