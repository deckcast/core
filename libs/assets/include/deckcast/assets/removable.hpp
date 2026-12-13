// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Removable drives as storages: a DJ connects and removes USB drives and memory cards during a set.
/// When a drive is connected, attach_drive() finds the storage markers on it, moves the mount of the
/// host to the new root (the drive letter or the mount point can change each time) and makes the mount
/// online. When a drive is removed, detach_drive() makes its mounts offline at once, without a wait
/// for the next check_mounts(). The replicas stay present: an offline mount never makes files missing
/// (spec asset-storage.md 5.2), so the tracks come back when the drive comes back.
///
/// The program gets the events from dc::fs::DriveWatcher (deckcast/fs/drives.hpp) and calls these
/// functions on its database thread. A drive with no marker is a guest drive: see
/// deckcast/library/guest_drive.hpp.

#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace dc::assets {

/// The settings of attach_drive().
struct AttachOptions {
    /// How deep below the root of the drive to look for markers. 0 is the root only. 1 (the default)
    /// also finds a storage in a folder of the drive, for example "E:\Music".
    int max_depth{1};
    /// The most folders to look in at one level. A drive with more folders is not searched further.
    int max_folders{256};
    /// When true, a marker of a storage that this database does not know (a drive that a different
    /// DeckCast computer prepared) adds a storage of kind removable with the UUID and the name of the
    /// marker, and a mount on this host.
    bool add_unknown{true};
    u32 purposes{purpose_library};  ///< The purposes of an added storage.
    int priority{50};               ///< The priority of an added storage.
};

/// One storage that attach_drive() found on a drive.
struct AttachedStorage {
    StorageId storage{0};  ///< The storage.
    std::string root;      ///< The root of the mount now, in UTF-8.
    std::string old_root;  ///< The root before, when the mount moved or was disabled, else empty.
    bool added{false};     ///< True when attach_drive() added the storage to the database.
    bool moved{false};     ///< True when the root of the mount changed.
    bool disabled{false};  ///< True when the host has the mount but it is disabled. Its state stays.
};

/// Finds the storage markers on a drive that is connected now, and makes their mounts on the host
/// online at the root where each marker is. Gives an empty list when the drive has no known marker
/// (a guest drive, or add_unknown false). A root that does not exist gives ErrorCode::not_found.
[[nodiscard]] Result<std::vector<AttachedStorage>> attach_drive(AssetStore& store, HostId host,
                                                                const std::filesystem::path& drive_root,
                                                                const AttachOptions& options = {});

/// Makes offline each enabled mount of the host whose root is the root of a drive that was removed,
/// or is below it. Gives the storages that became offline. The replicas do not change. Object
/// storages are not changed.
[[nodiscard]] Result<std::vector<StorageId>> detach_drive(AssetStore& store, HostId host,
                                                          const std::filesystem::path& drive_root);

/// Tells if a path is the root folder or is below it. Both are UTF-8. On Windows the compare ignores
/// the case of ASCII letters. Both separators "/" and "\" are accepted.
[[nodiscard]] bool root_contains(std::string_view root, std::string_view path) noexcept;

}  // namespace dc::assets
