// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// An HFS+ and HFSX reader (Mac OS Extended), from Apple Technical Note TN1150 "HFS Plus Volume Format": the volume
/// header, the catalog B-tree and the extents overflow B-tree. It reads HFS+ volumes at the start of a source, inside
/// an HFS wrapper, and in a partition (Apple partition map, GPT or MBR). It reads the data fork and the resource fork
/// of each file, hard links, folder hard links and symbolic links. It does not replay the journal, and it does not
/// read files that macOS compressed (decmpfs, which TN1150 does not describe): their reads fail with unsupported. The
/// reader gives the same Entry values as the ISO 9660 reader, so that the image browser can use it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume.hpp>

#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dc::fs {

/// The facts of an HFS+ volume, from its volume header.
struct HfsPlusInfo {
    std::string label;           ///< The volume name in UTF-8, for example "Macintosh HD".
    u64 offset{0};               ///< The byte offset of the volume in the source.
    u32 block_size{0};           ///< The allocation block size in bytes.
    u32 blocks{0};               ///< The allocation blocks of the volume.
    u32 free_blocks{0};          ///< The free allocation blocks.
    u32 files{0};                ///< The files of the volume.
    u32 folders{0};              ///< The folders of the volume, without the root folder.
    DateTime created;            ///< The creation date (local time).
    DateTime modified;           ///< The date of the last change (UTC).
    bool case_sensitive{false};  ///< The volume is HFSX with binary (case-sensitive) name order.
    bool hfsx{false};            ///< The signature is "HX" (HFSX), not "H+".
    bool journaled{false};       ///< The volume has a journal. The reader does not replay it.
    bool wrapped{false};         ///< The volume is inside an HFS wrapper.
};

/// The Mac facts of a file of an HFS+ volume.
struct HfsPlusFile {
    std::string type;        ///< The Finder file type, for example "TEXT" (4 Mac Roman characters).
    std::string creator;     ///< The Finder creator, for example "ttxt".
    u16 finder_flags{0};     ///< The Finder flags (0x4000 is invisible).
    u64 resource_size{0};    ///< The bytes of the resource fork.
    bool compressed{false};  ///< macOS compressed the file (decmpfs): the reader cannot read its data.
    bool hard_link{false};   ///< The entry is a hard link: it reads the data of its node in the private folder.
};

/// An open HFS+ volume. The source must live longer than the volume.
class HfsPlusVolume final : public Volume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const HfsPlusInfo& info() const noexcept { return info_; }
    /// Lists a folder in the order of the catalog. A "/" in a name becomes ":" (as the Finder shows it), so that each
    /// name is one part of a path. The private folders of hard links are not in the list.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of the data fork of a file from a byte offset. The read stops at the end of the fork; the result
    /// is the number of bytes read.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Reads bytes of the resource fork of a file, as read() does for the data fork.
    [[nodiscard]] Result<usize> read_resource(const Entry& file, u64 offset, std::span<u8> out);
    /// Gives the Mac facts of a file (an entry from list() or find()).
    [[nodiscard]] Result<HfsPlusFile> file_info(const Entry& file);

    /// A run of allocation blocks.
    struct Run {
        u32 start{0};  ///< The first allocation block.
        u32 count{0};  ///< The allocation blocks.
    };
    /// A fork: its size and its runs.
    struct Fork {
        u64 size{0};            ///< The logical size in bytes.
        u32 blocks{0};          ///< The allocation blocks of the fork.
        std::vector<Run> runs;  ///< The runs, in the order of the fork. The extents overflow file adds to them.
        u32 file_id{0};         ///< The catalog node ID of the file.
        bool resource{false};   ///< The fork is a resource fork.
        bool complete{false};   ///< The runs of the extents overflow file are in runs.
    };
    /// A B-tree file of the volume.
    struct Tree {
        Fork fork;                        ///< The fork of the B-tree file.
        u32 node_size{0};                 ///< The bytes of one node.
        u32 root{0};                      ///< The root node, or 0 for an empty tree.
        u32 depth{0};                     ///< The levels of the tree.
        u32 nodes{0};                     ///< The nodes of the tree.
        u16 max_key{0};                   ///< The largest key length.
        bool variable_index_keys{false};  ///< The index records have keys of their own length.
    };
    /// The facts of a file or a folder that list() saw.
    struct Node {
        Fork data;         ///< The data fork.
        Fork resource;     ///< The resource fork.
        HfsPlusFile mac;   ///< The Finder facts.
        u32 folder_id{0};  ///< A folder (or a folder hard link): the catalog node ID of the folder to list.
    };

protected:
    /// Gives the depth limit of the read limits.
    [[nodiscard]] int max_depth() const noexcept override;
    /// Gives WalkOrder::folder_first: all entries of a folder, then its subfolders.
    [[nodiscard]] WalkOrder walk_order() const noexcept override;
    /// Gives no key: a folder hard link opens its folder again at its own path.
    [[nodiscard]] std::optional<u64> folder_key(const Entry& entry) const noexcept override;
    /// Fails: a folder deeper than the limit is damage of the catalog.
    [[nodiscard]] Result<void> too_deep(const Entry& folder) override;

private:
    /// Lets open_hfsplus fill the volume.
    friend Result<HfsPlusVolume> open_hfsplus(BlockSource& source, const ReadLimits& limits);

    /// Keeps the source and the limits.
    HfsPlusVolume(BlockSource& source, ReadLimits limits) noexcept;

    /// Reads bytes of a fork from a byte offset, through its runs.
    [[nodiscard]] Result<usize> read_fork(Fork& fork, u64 offset, std::span<u8> out);
    /// Adds the runs of the extents overflow file to a fork, once.
    [[nodiscard]] Result<void> complete_fork(Fork& fork);
    /// Reads one node of a B-tree.
    [[nodiscard]] Result<std::shared_ptr<const std::vector<u8>>> read_node(Tree& tree, u32 node);
    /// Finds the leaf where the records of a search key start (not_after gives true for a key that is not after the
    /// search key), then visits the leaf records from there in order until visit gives false.
    [[nodiscard]] Result<void> scan(
        Tree& tree, const std::function<bool(std::span<const u8> key)>& not_after,
        const std::function<bool(std::span<const u8> key, std::span<const u8> data)>& visit);
    /// Lists the records of the children of a folder (catalog node ID).
    [[nodiscard]] Result<std::vector<Entry>> list_id(u32 folder);
    /// Gives the entry and the facts of a file or folder record of the catalog.
    [[nodiscard]] Result<std::pair<Entry, Node>> decode(std::span<const u8> key, std::span<const u8> data);
    /// Finds a child of a folder by its name (the private folders), and gives its catalog record.
    [[nodiscard]] Result<std::pair<Entry, Node>> child(u32 folder, const std::u16string& name);
    /// Gives the facts of an entry from list() or find().
    [[nodiscard]] Result<Node*> node_of(const Entry& entry);

    BlockSource* source_;
    ReadLimits limits_;
    HfsPlusInfo info_;
    Tree catalog_;
    Tree extents_;
    u32 private_files_{0};                 // The catalog node ID of the private folder of file hard links, or 0.
    u32 private_folders_{0};               // The catalog node ID of the private folder of folder hard links, or 0.
    std::unordered_map<u64, Node> nodes_;  // The facts of the entries that list() gave, by Entry::id.
    std::unordered_map<u64, std::shared_ptr<const std::vector<u8>>> node_cache_;  // B-tree nodes by tree and number.
};

/// Opens the HFS+ or HFSX volume of a source: at byte 1024, inside an HFS wrapper, or in the first partition of a
/// partition map that holds one. It fails with parse for a source without HFS+.
[[nodiscard]] Result<HfsPlusVolume> open_hfsplus(BlockSource& source, const ReadLimits& limits = {});

/// Tells if a source has an HFS+ or HFSX volume (see open_hfsplus()).
[[nodiscard]] bool has_hfsplus(BlockSource& source);

}  // namespace dc::fs
