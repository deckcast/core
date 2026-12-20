// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Builds the folder tree of a new volume from a list of paths. The FAT32 and NTFS writers use it.
/// Each writer has its own item type and its own name rules, so the builder is a template.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat32.hpp>

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs::detail {

/// Builds the tree of the nodes. Item 0 is the root folder, which the caller gives. A folder of a
/// path that is not in the list is made. A folder that is in the list after one of its files gets the
/// node and the date of the list.
///
/// The Item type has the fields folder, size, modified, node (s64, -1 for a made folder) and children.
/// make_key(name, parent, node) checks one name of a path and gives its compare key, or an error.
/// make_item(name, key, parent) gives a new item with its name fields set.
template <class Item, class Key, class MakeKey, class MakeItem>
[[nodiscard]] Result<std::vector<Item>> build_node_tree(const std::vector<FatNode>& nodes, Item root, MakeKey make_key,
                                                        MakeItem make_item) {
    std::vector<Item> items;
    items.push_back(std::move(root));
    items[0].folder = true;
    std::vector<std::map<Key, usize>> names(1);
    for (usize n = 0; n < nodes.size(); ++n) {
        const FatNode& node = nodes[n];
        usize parent = 0;
        std::string_view rest = node.path;
        for (;;) {
            const auto slash = rest.find('/');
            const std::string_view name = rest.substr(0, slash);
            const bool last = slash == std::string_view::npos;
            Result<Key> key = make_key(name, parent, node);
            if (!key) {
                return key.error();
            }
            const auto found = names[parent].find(key.value());
            if (found != names[parent].end()) {
                Item& old = items[found->second];
                if (!last) {
                    if (!old.folder) {
                        return Error{ErrorCode::invalid_argument, "The path \"" + node.path + "\" goes through a file"};
                    }
                    parent = found->second;
                    rest = rest.substr(slash + 1);
                    continue;
                }
                if (!node.folder || !old.folder || old.node >= 0) {
                    return Error{ErrorCode::invalid_argument, "Two entries have the name \"" + node.path + "\""};
                }
                old.node = static_cast<s64>(n);
                old.modified = node.modified;
                break;
            }
            Item item = make_item(name, key.value(), parent);
            item.folder = !last || node.folder;
            if (last) {
                item.node = static_cast<s64>(n);
                item.size = node.folder ? 0 : node.size;
                item.modified = node.modified;
            }
            const usize index = items.size();
            names[parent].emplace(std::move(key).value(), index);
            items.push_back(std::move(item));
            names.emplace_back();
            items[parent].children.push_back(index);
            if (last) {
                break;
            }
            parent = index;
            rest = rest.substr(slash + 1);
        }
    }
    return items;
}

}  // namespace dc::fs::detail
