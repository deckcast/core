// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The asset backup (asset storage spec, section 17.4): copies of the selected files to a backup
/// storage, the weekly check of a sample of the backup replicas, and the clean-up of the backup
/// replicas of deleted assets.

#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/backup/retention.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dc::assets {
class ObjectAccess;
}  // namespace dc::assets

namespace dc::backup {

/// The assets that a backup plan selects (the `selection` JSON of a plan).
struct BackupSelection {
    std::vector<assets::AssetKind> kinds;  ///< Only these kinds. Empty: all kinds.
    bool archived{false};                  ///< Also the archived assets. Active assets are always selected.
    /// Only the files that have a present replica on one of these storages, by UUID. Empty: all files.
    std::vector<std::string> storages;
};

/// Reads the selection JSON of a plan, for example {"kinds": ["audio", "video"], "archived": true,
/// "storages": ["<storage uuid>"]}. A missing field keeps its default. Empty text selects all
/// active assets. An unknown kind gives ErrorCode::invalid_argument.
[[nodiscard]] Result<BackupSelection> parse_selection(std::string_view json);

/// Gives the selection as JSON text, with all fields.
[[nodiscard]] std::string selection_json(const BackupSelection& selection);

/// Gives the files of the selected assets, in the order of their IDs. A storage UUID that the store
/// does not have gives ErrorCode::not_found.
[[nodiscard]] Result<std::vector<assets::FileId>> select_backup_files(assets::AssetStore& store,
                                                                      const BackupSelection& selection);

/// The settings of run_asset_backup().
struct AssetBackupOptions {
    assets::CopyOptions copy;               ///< The settings of each copy, with progress and cancel.
    assets::ObjectAccess* object{nullptr};  ///< The object access of the host. Needed for a target of kind object.
};

/// The result of run_asset_backup().
struct AssetBackupReport {
    s64 selected{0};                        ///< Files that the selection gave.
    s64 already{0};                         ///< Files that had a present backup replica.
    s64 copied{0};                          ///< Files that were copied.
    s64 failed{0};                          ///< Files whose copy failed. The next run tries again.
    s64 bytes{0};                           ///< The bytes that were copied.
    std::vector<assets::FileId> no_source;  ///< Files with no present replica to copy from.
    std::vector<std::string> errors;        ///< One message for each failed copy.
    bool cancelled{false};                  ///< True when the cancel flag stopped the run.
};

/// Makes sure that each selected file has a present replica on the backup storage (spec 17.4). It
/// copies only the files that have no present replica there: a new file, or a backup replica that
/// is missing, changed or corrupt. The key of a backup replica is the relative path of its
/// source; when that path is in use, the asset form "<asset uuid>/..." (CopyPath::source). Each copy
/// checks the hash. A target without the purpose backup gives ErrorCode::invalid_argument.
[[nodiscard]] Result<AssetBackupReport> run_asset_backup(assets::AssetStore& store, assets::StorageId target,
                                                         const BackupSelection& selection, assets::HostId host,
                                                         const AssetBackupOptions& options = {});

/// The settings of verify_backup_sample().
struct SampleOptions {
    f64 fraction{0.01};                     ///< The part of the backup replicas to read. The default is 1 %.
    s64 minimum{100};                       ///< Read at least this number of replicas (or all, when fewer).
    assets::ObjectAccess* object{nullptr};  ///< The object access of the host. Needed for a target of kind object.
};

/// The result of verify_backup_sample().
struct SampleReport {
    s64 total{0};                     ///< Present backup replicas on the storage.
    s64 checked{0};                   ///< Replicas that were read.
    s64 ok{0};                        ///< Replicas with the hash of their file.
    s64 corrupt{0};                   ///< Replicas with a different hash. They became corrupt.
    s64 missing{0};                   ///< Replicas that were not there. They became missing.
    std::vector<std::string> errors;  ///< Replicas that could not be read, with the reason.
};

/// Reads a sample of the present replicas of a backup storage and compares their hashes (spec 17.4,
/// item 5). The sample is the replicas that were verified longest ago, so that over time each
/// replica is read. A replica with a different hash becomes corrupt, and the next backup run copies
/// it again. A replica on an object storage is read in ranges.
[[nodiscard]] Result<SampleReport> verify_backup_sample(assets::AssetStore& store, assets::StorageId target,
                                                        assets::HostId host, const SampleOptions& options = {});

/// The settings of clean_backup().
struct CleanOptions {
    /// Delete the files and objects. When false, only the rows go: use it for a bucket with object
    /// lock, where the lifecycle rules of the bucket remove the objects (spec 17.2).
    bool remove_files{true};
    assets::ObjectAccess* object{nullptr};  ///< The object access of the host. Needed for a target of kind object.
};

/// The result of clean_backup().
struct CleanReport {
    s64 removed{0};                   ///< Backup replicas that were removed.
    s64 kept{0};                      ///< Backup replicas of deleted assets that stay for now.
    std::vector<std::string> errors;  ///< Replicas that could not be removed, with the reason.
};

/// Removes the backup replicas of the assets that were deleted longer ago than the retention of the
/// plan (spec 17.4, item 4). The time of the deletion is the last update of the asset. The file is
/// removed first, then the row, so that a failed removal is tried again by the next clean-up.
[[nodiscard]] Result<CleanReport> clean_backup(assets::AssetStore& store, assets::StorageId target, assets::HostId host,
                                               const RetentionPolicy& policy, s64 now_ms,
                                               const CleanOptions& options = {});

}  // namespace dc::backup
