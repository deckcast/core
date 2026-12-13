// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/removable.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <system_error>
#include <utility>

namespace dc::assets {

namespace {

/// Tells if a character is a path separator.
constexpr bool is_separator(char c) noexcept {
    return c == '/' || c == '\\';
}

/// Gives an ASCII letter in lower case.
constexpr char fold(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Removes the separators at the end of a path, but keeps a root such as "/" or "E:\".
std::string_view trim_end(std::string_view path) noexcept {
    while (path.size() > 1 && is_separator(path.back()) && !(path.size() == 3 && path[1] == ':')) {
        path.remove_suffix(1);
    }
    return path;
}

/// Tells if a folder of a drive is a system folder that never holds a storage.
bool skip_folder(const std::string& name) {
    return name.empty() || name.front() == '.' || name.front() == '$' || name == "System Volume Information" ||
           name == "RECYCLER" || name == "LOST.DIR" || name == "lost+found";
}

/// One marker on a drive: its folder and its content.
struct FoundMarker {
    std::filesystem::path folder;  ///< The folder that holds the marker.
    Marker marker;                 ///< The content.
};

/// Reads the markers in a folder and its subfolders, to a depth.
void find_markers(const std::filesystem::path& folder, int depth, const AttachOptions& options,
                  std::vector<FoundMarker>& found) {
    if (auto marker = read_marker(folder); marker) {
        found.push_back({folder, std::move(marker).value()});
    }
    if (depth <= 0) {
        return;
    }
    std::error_code ec;
    std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, ec);
    int folders = 0;
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::error_code type_ec;
        if (!it->is_directory(type_ec) || it->is_symlink(type_ec) || skip_folder(path_to_utf8(it->path().filename()))) {
            continue;
        }
        if (++folders > options.max_folders) {
            return;
        }
        find_markers(it->path(), depth - 1, options, found);
    }
}

}  // namespace

/// Tells if a path is the root folder or is below it.
bool root_contains(std::string_view root, std::string_view path) noexcept {
#ifdef _WIN32
    constexpr bool fold_case = true;
#else
    constexpr bool fold_case = false;
#endif
    root = trim_end(root);
    path = trim_end(path);
    if (root.empty() || path.size() < root.size()) {
        return false;
    }
    for (usize i = 0; i < root.size(); ++i) {
        const char r = root[i];
        const char p = path[i];
        if (is_separator(r) && is_separator(p)) {
            continue;
        }
        if (fold_case ? fold(r) != fold(p) : r != p) {
            return false;
        }
    }
    return path.size() == root.size() || is_separator(root.back()) || is_separator(path[root.size()]);
}

/// Finds the storage markers on a drive and makes their mounts on the host online.
Result<std::vector<AttachedStorage>> attach_drive(AssetStore& store, HostId host,
                                                  const std::filesystem::path& drive_root,
                                                  const AttachOptions& options) {
    std::error_code ec;
    if (!std::filesystem::is_directory(drive_root, ec)) {
        return fail(ErrorCode::not_found, "The drive root does not exist: " + path_to_utf8(drive_root));
    }
    std::vector<FoundMarker> found;
    find_markers(drive_root, std::max(options.max_depth, 0), options, found);

    auto mounts = store.mounts(host);
    if (!mounts) {
        return mounts.error();
    }
    std::vector<AttachedStorage> attached;
    std::vector<MountCheck> checks;
    for (const auto& item : found) {
        auto storage = store.find_storage_by_uuid(item.marker.storage_uuid);
        if (!storage) {
            return storage.error();
        }
        AttachedStorage result;
        result.root = path_to_utf8(item.folder);
        if (!storage.value()) {
            if (!options.add_unknown) {
                continue;
            }
            Storage added;
            added.uuid = item.marker.storage_uuid;
            added.name = item.marker.name.empty() ? path_to_utf8(item.folder.filename()) : item.marker.name;
            added.kind = StorageKind::removable;
            added.purposes = options.purposes;
            added.priority = options.priority;
            auto id = store.add_storage(added);
            if (!id) {
                return id.error();
            }
            result.storage = id.value();
            result.added = true;
        } else {
            result.storage = storage.value()->id;
            if (storage.value()->kind == StorageKind::object) {
                continue;
            }
        }
        const auto existing = std::find_if(mounts.value().begin(), mounts.value().end(),
                                           [&](const Mount& m) { return m.storage == result.storage; });
        if (existing != mounts.value().end() && !existing->enabled) {
            result.disabled = true;
            result.old_root = existing->root;
            attached.push_back(std::move(result));
            continue;
        }
        if (existing == mounts.value().end() || existing->root != result.root) {
            if (existing != mounts.value().end()) {
                result.old_root = existing->root;
                result.moved = true;
            }
            if (auto set = store.set_mount({host, result.storage, result.root}); !set) {
                return set.error();
            }
        }
        checks.push_back({result.storage, MountState::online, {}});
        attached.push_back(std::move(result));
    }
    if (!checks.empty()) {
        if (auto recorded = store.record_mount_checks(host, checks); !recorded) {
            return recorded.error();
        }
    }
    return attached;
}

/// Makes offline each enabled mount of the host whose root is on a removed drive.
Result<std::vector<StorageId>> detach_drive(AssetStore& store, HostId host, const std::filesystem::path& drive_root) {
    const std::string root = path_to_utf8(drive_root);
    auto mounts = store.mounts(host);
    if (!mounts) {
        return mounts.error();
    }
    std::vector<MountCheck> checks;
    std::vector<StorageId> offline;
    for (const auto& mount : mounts.value()) {
        if (!mount.enabled || !root_contains(root, mount.root)) {
            continue;
        }
        auto storage = store.find_storage(mount.storage);
        if (!storage) {
            return storage.error();
        }
        if (!storage.value() || storage.value()->kind == StorageKind::object) {
            continue;
        }
        checks.push_back({mount.storage, MountState::offline, "The drive " + root + " was removed."});
        offline.push_back(mount.storage);
    }
    if (!checks.empty()) {
        if (auto recorded = store.record_mount_checks(host, checks); !recorded) {
            return recorded.error();
        }
    }
    return offline;
}

}  // namespace dc::assets
