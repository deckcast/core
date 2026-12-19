// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/volume.hpp>

#include "erase_plan_util.hpp"

#include <set>

namespace dc::fs {

/// Releases the volume. The destructor is here, so that the vtable of Volume is in one object file.
Volume::~Volume() = default;

/// Splits the path at each "/", skips empty parts and ".", and finds each part in the folder before it with list() and
/// names_match().
Result<Entry> Volume::find(std::string_view path) {
    Entry at = root_;
    int depth = 0;
    while (!path.empty()) {
        if (path.front() == '/') {
            path.remove_prefix(1);
            continue;
        }
        const auto slash = path.find('/');
        const std::string_view part = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash);
        if (part == ".") {
            continue;
        }
        if (!at.folder) {
            return fail(ErrorCode::not_found, "Not a folder: " + at.name);
        }
        if (++depth > max_depth()) {
            return fail(ErrorCode::not_found, "The path is too deep");
        }
        auto items = list(at);
        if (!items.ok()) {
            return items.error();
        }
        const Entry* next = nullptr;
        for (const Entry& e : items.value()) {
            if (names_match(e.name, part)) {
                next = &e;
                break;
            }
        }
        if (next == nullptr) {
            return fail(ErrorCode::not_found, "No such entry: " + std::string(part));
        }
        at = *next;
    }
    return at;
}

/// Calls the walk of walk_order().
Result<void> Volume::walk(const Visitor& visit) {
    return walk_order() == WalkOrder::folder_first ? walk_folder_first(visit) : walk_depth_first(visit);
}

/// Compares the bytes of the two names.
bool Volume::names_match(std::string_view entry_name, std::string_view path_part) const {
    return entry_name == path_part;
}

/// Gives the default depth limit of ReadLimits.
int Volume::max_depth() const noexcept {
    return ReadLimits{}.max_depth;
}

/// Gives WalkOrder::depth_first.
WalkOrder Volume::walk_order() const noexcept {
    return WalkOrder::depth_first;
}

/// Gives true for a folder.
bool Volume::can_open(const Entry& entry) const noexcept {
    return entry.folder;
}

/// Gives the ID of the entry.
std::optional<u64> Volume::folder_key(const Entry& entry) const noexcept {
    return entry.id;
}

/// Skips the folder.
Result<void> Volume::too_deep(const Entry& /*folder*/) {
    return {};
}

/// Has no free space map.
Result<std::vector<Extent>> Volume::free_space() {
    return fail(ErrorCode::unsupported, "This file system gives no free space");
}

/// Checks the paths, lets the reader make the plan, and joins its data ranges.
Result<ErasePlan> Volume::erase_plan(const std::vector<std::string>& paths) {
    if (paths.empty()) {
        return fail(ErrorCode::invalid_argument, "No file to erase");
    }
    for (const auto& path : paths) {
        if (detail::split_path(path).second.empty()) {
            return fail(ErrorCode::invalid_argument, "The root folder cannot be erased");
        }
    }
    auto plan = plan_erase(paths);
    if (plan.ok()) {
        detail::join_extents(plan.value().data);
    }
    return plan;
}

/// Makes a list of one path.
Result<ErasePlan> Volume::erase_plan(std::string_view path) {
    return erase_plan(std::vector<std::string>{std::string(path)});
}

/// Has no erase plan.
Result<ErasePlan> Volume::plan_erase(const std::vector<std::string>& /*paths*/) {
    return fail(ErrorCode::unsupported, "This file system reader gives no erase plan");
}

/// Visits each entry, then the contents of the entry when it is a folder that walk() can open. The recursion depth
/// is at most max_depth().
Result<void> Volume::walk_depth_first(const Visitor& visit) {
    bool stop = false;
    std::set<u64> seen;
    std::function<Result<void>(const Entry&, const std::string&, int)> go =
        [&](const Entry& folder, const std::string& base, int depth) -> Result<void> {
        if (depth > max_depth()) {
            return too_deep(folder);
        }
        if (const auto key = folder_key(folder); key && !seen.insert(*key).second) {
            return {};
        }
        auto items = list(folder);
        if (!items.ok()) {
            return items.error();
        }
        for (const Entry& e : items.value()) {
            const std::string path = base + "/" + e.name;
            if (!visit(path, e)) {
                stop = true;
                return {};
            }
            if (can_open(e)) {
                if (auto r = go(e, path, depth + 1); !r.ok() || stop) {
                    return r;
                }
            }
        }
        return {};
    };
    return go(root_, "", 0);
}

/// Visits all entries of a folder, then goes into its subfolders in the order of the folder. A stack keeps the
/// folders that are not open yet, so a deep volume does not use deep recursion.
Result<void> Volume::walk_folder_first(const Visitor& visit) {
    struct Pending {
        std::string path;  ///< The path of the folder.
        Entry folder;      ///< The folder.
        int depth;         ///< The level of the folder. The root is level 0.
    };
    std::set<u64> seen;
    if (const auto key = folder_key(root_)) {
        seen.insert(*key);
    }
    std::vector<Pending> stack{{"", root_, 0}};
    while (!stack.empty()) {
        Pending p = std::move(stack.back());
        stack.pop_back();
        if (p.depth > max_depth()) {
            if (auto r = too_deep(p.folder); !r.ok()) {
                return r;
            }
            continue;
        }
        auto items = list(p.folder);
        if (!items.ok()) {
            return items.error();
        }
        std::vector<Pending> next;
        for (const Entry& e : items.value()) {
            const std::string path = p.path + "/" + e.name;
            if (!visit(path, e)) {
                return {};
            }
            if (!can_open(e)) {
                continue;
            }
            if (const auto key = folder_key(e); key && !seen.insert(*key).second) {
                continue;
            }
            next.push_back({path, e, p.depth + 1});
        }
        // Push the subfolders in reverse order, so that the walk opens them in the order of the folder.
        for (auto it = next.rbegin(); it != next.rend(); ++it) {
            stack.push_back(std::move(*it));
        }
    }
    return {};
}

}  // namespace dc::fs
