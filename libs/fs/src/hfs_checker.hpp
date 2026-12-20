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

#include "le_bytes.hpp"
#include "volume_checker.hpp"

#include <map>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dc::fs::detail {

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
        : VolumeChecker(source, options, std::move(file_system)) {}

    /// The B-trees of a volume.
    enum class TreeKind : u8 { extents, catalog, attributes };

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
        u32 attributes{0};                        ///< The attributes of the tree (big keys, variable index keys).
        u8 compare_type{0};                       ///< The key compare type (HFSX: 0xBC binary, 0xCF case folding).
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
    };

    /// A thread record of the catalog: the key of the record of its item.
    struct ThreadRecord {
        u32 parent{0};       ///< The catalog node ID of the folder of the item.
        std::string name;    ///< The name bytes of the item.
        u64 offset{0};       ///< The byte offset of the record.
        bool folder{false};  ///< A folder thread.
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

    // Services of the base class.

    /// Gives the byte offset of an allocation block.
    [[nodiscard]] u64 block_offset(u64 block) const noexcept { return first_block_ + block * block_size_; }
    /// Adds the runs of the extents overflow file of a fork to its first runs, and checks them against the blocks of
    /// the fork. It gives the runs.
    BlockRuns full_runs(u32 cnid, u8 fork, const BlockRuns& first, u32 blocks);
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

    u64 first_block_{0};  ///< The byte offset of allocation block 0.
    u32 block_size_{0};   ///< The bytes of an allocation block.
    u32 blocks_{0};       ///< The allocation blocks of the volume.
    ExtentLedger ledger_;
    /// The extents overflow records: (catalog node ID, fork type) to the first file block of each record to its runs.
    std::map<std::pair<u32, u8>, std::map<u32, BlockRuns>> overflow_;
    std::set<std::pair<u32, u8>> overflow_used_;     ///< The forks of overflow_ that a fork used.
    std::unordered_map<u32, CatalogItem> items_;     ///< The file and folder records by catalog node ID.
    std::unordered_map<u32, ThreadRecord> threads_;  ///< The thread records by catalog node ID.

private:
    /// Walks one node and its subtree. It gives false to stop the walk of the parent.
    void walk_node(BTree& tree, u32 node, u32 height, std::span<const u8> parent_key, std::vector<u8>& visited,
                   std::vector<std::vector<u32>>& levels, std::vector<u8>& last_key, u32& leaf_count);
    /// Gives the key and the data of record i of a node, or false when its offsets or its key length are not valid.
    bool record_of(const BTree& tree, std::span<const u8> node, u16 count, u16 i, bool index, std::span<const u8>& key,
                   std::span<const u8>& data) const;
    /// Gives the node map: one bit for each node (bit 0 is the high bit of byte 0).
    std::vector<u8> node_map(BTree& tree);
};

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
    void check_backup_header(std::span<const u8> vh, u64 volume_bytes);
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
