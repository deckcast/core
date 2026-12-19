// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers that the erase plans of the FAT, exFAT and NTFS readers share (Volume::erase_plan()): the split of a path,
/// the walk below an entry, the ranges of a list of clusters, and the place of a record in the ranges of its folder.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/volume.hpp>

#include <algorithm>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs::detail {

/// Splits a path into the path of its folder and its last name. "/a/b.txt" gives "/a" and "b.txt". The root gives
/// an empty name.
[[nodiscard]] inline std::pair<std::string, std::string> split_path(std::string_view path) {
    while (!path.empty() && path.back() == '/') {
        path.remove_suffix(1);
    }
    const auto cut = path.rfind('/');
    if (cut == std::string_view::npos) {
        return {"/", std::string(path)};
    }
    return {cut == 0 ? std::string("/") : std::string(path.substr(0, cut)), std::string(path.substr(cut + 1))};
}

/// Calls visit for an entry and for each entry below it when it is a folder, depth first. A folder with a key that
/// the walk saw before is not opened again. The walk stops at max_depth levels below the entry.
[[nodiscard]] inline Result<void> visit_tree(
    Volume& volume, const Entry& top, const std::string& path, int max_depth,
    const std::function<Result<void>(const std::string& path, const Entry& entry)>& visit) {
    struct Item {
        Entry entry;
        std::string path;
        int depth{0};
    };
    std::vector<Item> todo{{top, path, 0}};
    std::set<u64> seen;
    while (!todo.empty()) {
        Item item = std::move(todo.back());
        todo.pop_back();
        if (auto r = visit(item.path, item.entry); !r.ok()) {
            return r.error();
        }
        if (!item.entry.folder || item.depth >= max_depth ||
            (item.entry.id != 0 && !seen.insert(item.entry.id).second)) {
            continue;
        }
        auto children = volume.list(item.entry);
        if (!children.ok()) {
            return children.error();
        }
        for (auto& child : children.value()) {
            std::string child_path = item.path + (item.path.ends_with('/') ? "" : "/") + child.name;
            todo.push_back({std::move(child), std::move(child_path), item.depth + 1});
        }
    }
    return {};
}

/// Counts an entry in a plan: a folder, or a file with its size.
inline void count_entry(ErasePlan& plan, const Entry& entry) noexcept {
    if (entry.folder) {
        ++plan.folders;
    } else {
        ++plan.files;
        plan.bytes += entry.size;
    }
}

/// Sorts byte ranges and joins the ranges that touch or overlap.
inline void join_extents(std::vector<Extent>& ranges) {
    std::sort(ranges.begin(), ranges.end(), [](const Extent& a, const Extent& b) { return a.block < b.block; });
    std::vector<Extent> out;
    out.reserve(ranges.size());
    for (const auto& r : ranges) {
        if (r.length == 0) {
            continue;
        }
        if (!out.empty() && r.block <= out.back().block + out.back().length) {
            out.back().length = std::max(out.back().length, r.block + r.length - out.back().block);
        } else {
            out.push_back(r);
        }
    }
    ranges = std::move(out);
}

/// Gives the joined byte ranges of clusters, from the byte offset of each cluster.
[[nodiscard]] inline std::vector<Extent> cluster_extents(std::vector<u32> clusters, u32 cluster_bytes,
                                                         const std::function<u64(u32)>& offset) {
    std::sort(clusters.begin(), clusters.end());
    clusters.erase(std::unique(clusters.begin(), clusters.end()), clusters.end());
    std::vector<Extent> out;
    for (const u32 c : clusters) {
        const u64 at = offset(c);
        if (!out.empty() && out.back().block + out.back().length == at) {
            out.back().length += cluster_bytes;
        } else {
            out.push_back({at, cluster_bytes});
        }
    }
    return out;
}

/// Gives the byte offset in the source of byte index of a folder whose bytes are the ranges one after the other, or
/// nothing when the index is past the ranges.
[[nodiscard]] inline std::optional<u64> place_in(const std::vector<Extent>& ranges, u64 index) noexcept {
    for (const auto& r : ranges) {
        if (index < r.length) {
            return r.block + index;
        }
        index -= r.length;
    }
    return std::nullopt;
}

/// Gives the patches that write the changed sectors of a table (a FAT or an allocation bitmap) at each copy: sectors
/// holds the new bytes of each sector, by its index from the start of the table.
[[nodiscard]] inline std::vector<BytePatch> sector_patches(const std::vector<std::pair<u64, std::vector<u8>>>& sectors,
                                                           const std::vector<u64>& table_offsets, u32 sector_bytes) {
    std::vector<BytePatch> out;
    out.reserve(sectors.size() * table_offsets.size());
    for (const u64 base : table_offsets) {
        for (const auto& [index, bytes] : sectors) {
            out.push_back({base + index * sector_bytes, bytes});
        }
    }
    return out;
}

}  // namespace dc::fs::detail
