// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Scan and reconcile of a storage, the check of the hashes of its replicas, and the adoption of
/// the tracks of the music library. See sections 8 and 9 of docs/specs/asset-storage.md.
///
/// These functions run on the host that mounts the storage. They read files and can take a long
/// time. Run them on a worker thread, never on the audio thread.

#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::assets {

/// The progress of a long operation. The callback gives false to stop it.
using ScanProgress = std::function<bool(std::int64_t done, std::int64_t total)>;

/// The settings of scan_storage().
struct ScanOptions {
    bool hash{false};               ///< Computes the hash of changed and new files.
    bool register_new{false};       ///< Makes an asset, an original file and a replica for each new file.
    bool remove_part_files{true};   ///< Removes old part files of stopped copies. Not on a read-only storage.
    std::int64_t part_age_s{3600};  ///< The age of a part file that the scan removes, in seconds.
    int batch_rows{1000};           ///< The number of changes in one transaction.
    ScanProgress progress;          ///< Called after each batch. Total is 0 while the scan walks the root.
};

/// The result of scan_storage().
struct ScanReport {
    std::int64_t files{0};       ///< The files that the walk found.
    std::int64_t unchanged{0};   ///< Replicas with the same size and time.
    std::int64_t changed{0};     ///< Replicas that became changed: the size or time differ.
    std::int64_t restored{0};    ///< Replicas that became present again: the file is back or its hash is the same.
    std::int64_t corrupt{0};     ///< Replicas whose new hash differs from the hash of the file.
    std::int64_t missing{0};     ///< Replicas that became missing.
    std::int64_t moved{0};       ///< Missing replicas that the scan found at a new path.
    std::int64_t registered{0};  ///< New files that became assets.
    std::int64_t part_files_removed{0};  ///< Old part files that the scan removed.
    std::vector<std::string> new_files;  ///< New files that did not become assets, as relative paths.
    std::vector<std::string>
        warnings;           ///< Paths that are not portable or not valid, and names that differ only in case.
    bool cancelled{false};  ///< True when the progress callback stopped the scan.
};

/// Walks the root of the mount of the host for the storage, and reconciles the files with the
/// replicas of the storage (spec section 8). The mount must be enabled and its marker must have the
/// UUID of the storage, else the scan gives ErrorCode::io and changes nothing. The scan marks
/// replicas as missing only after a full walk with no error, and after a second check of the marker.
[[nodiscard]] Result<ScanReport> scan_storage(AssetStore& store, StorageId storage, HostId host,
                                              const ScanOptions& options = {});

/// The settings of verify_storage().
struct VerifyOptions {
    bool fill_missing_hash{true};              ///< Sets the hash of a file that has none from its first replica.
    std::int64_t older_than_ms{0};             ///< Checks only replicas that were verified before this time. 0: all.
    ScanProgress progress;                     ///< Called after each replica.
    const std::atomic<bool>* cancel{nullptr};  ///< Stops the hash of a large file when it becomes true.
};

/// The result of verify_storage().
struct VerifyReport {
    std::int64_t checked{0};  ///< Replicas whose file the check read.
    std::int64_t ok{0};       ///< Replicas whose hash is the hash of the file. They became present.
    std::int64_t corrupt{0};  ///< Replicas whose hash differs. They became corrupt.
    std::int64_t missing{0};  ///< Replicas with no file. They became missing.
    std::int64_t filled{0};   ///< Files that had no hash and got the hash of the replica.
    std::int64_t skipped{0};  ///< Replicas that are missing, pending or copying.
    bool cancelled{false};    ///< True when the progress callback or the cancel flag stopped the check.
};

/// Computes the hash of one replica on the host and compares it with the hash of its file. Gives
/// the new state of the replica. The hash of a bundle is the hash of its manifest (see bundle_hash()).
[[nodiscard]] Result<ReplicaState> verify_replica(AssetStore& store, ReplicaId replica, HostId host,
                                                  const VerifyOptions& options = {});

/// Computes the hash of each present, changed or corrupt replica of the storage on the host, and
/// sets each state. The mount must be online, as for scan_storage().
[[nodiscard]] Result<VerifyReport> verify_storage(AssetStore& store, StorageId storage, HostId host,
                                                  const VerifyOptions& options = {});

/// The settings of adopt_tracks().
struct AdoptOptions {
    bool hash{false};       ///< Computes the hash of each new file. Slow for a large library.
    ScanProgress progress;  ///< Called after each batch of tracks.
};

/// The result of adopt_tracks().
struct AdoptReport {
    std::int64_t tracks{0};             ///< The tracks of the library.
    std::int64_t adopted{0};            ///< Tracks that got a new asset.
    std::int64_t linked{0};             ///< Tracks that got the asset of a replica that was already at their path.
    std::int64_t already_linked{0};     ///< Tracks that had an asset.
    std::int64_t outside{0};            ///< Tracks whose path is below no online mount of the host.
    std::int64_t links_removed{0};      ///< Links of tracks that are no longer in the library.
    std::vector<std::string> warnings;  ///< Paths that are not valid relative paths, and files that do not exist.
    bool cancelled{false};              ///< True when the progress callback stopped the adoption.
};

/// Links each track of the music library to an asset (spec section 9). The table "track" of
/// dc_library must be in the database of the store. For each track with no asset whose path is below
/// the root of an online mount of the host, it uses the asset of the replica at that path, or makes
/// an asset (kind audio), an original file and a present replica. dc_assets does not link dc_library.
[[nodiscard]] Result<AdoptReport> adopt_tracks(AssetStore& store, HostId host, const AdoptOptions& options = {});

/// Gives the asset kind and the MIME type for the extension of a path, for example "audio" and
/// "audio/flac" for "a.flac". An unknown extension gives other and "application/octet-stream".
[[nodiscard]] std::pair<AssetKind, std::string> kind_of_path(std::string_view rel_path);

}  // namespace dc::assets
