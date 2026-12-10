// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Copies of asset files between storages: copy plans, the copier, bundles and the cache policy.
/// See section 7 of docs/specs/asset-storage.md.
///
/// These functions run on the host that mounts the storages. They read and write files and can
/// take a long time. Run them on a worker thread, never on the audio thread.

#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::assets {

/// How plan_copies() names a new replica on the target storage.
enum class CopyPath : std::uint8_t {
    automatic = 0,  ///< The asset form for a cache storage, else the path of the best source.
    source = 1,     ///< The relative path of the best source. The asset form when that path is in use.
    asset = 2,      ///< "<asset uuid>/<role>" with the name of a sidecar and the extension of the source (spec 7.5).
};

/// The settings of plan_copies().
struct PlanOptions {
    std::int64_t pin_until_ms{0};        ///< Pins each replica on the target until this time. 0: no pin.
    CopyPath path{CopyPath::automatic};  ///< How a new replica is named.
};

/// One copy that a plan needs: a pending replica on the target storage.
struct CopyJob {
    ReplicaId replica{0};  ///< The pending replica on the target.
    FileId file{0};        ///< The file.
    std::string rel_path;  ///< The relative path of the replica.
    std::int64_t size{0};  ///< The size of the file, or 0 when it is not known.
    bool bundle{false};    ///< True when the file is a folder.

    /// Compares all the fields.
    friend bool operator==(const CopyJob&, const CopyJob&) = default;
};

/// The result of plan_copies().
struct CopyPlan {
    std::vector<CopyJob> jobs;      ///< The copies to make, in the order of the files.
    std::vector<FileId> present;    ///< Files that already have a present replica on the target.
    std::vector<FileId> no_source;  ///< Files with no present replica on any storage.
};

/// Makes a copy job for each file that has no present replica on the target storage (spec 7.1). A
/// new replica is pending. A replica on the target in a different state becomes pending again. The
/// plan is written in one transaction. A read-only target gives ErrorCode::invalid_argument.
[[nodiscard]] Result<CopyPlan> plan_copies(AssetStore& store, StorageId target, std::span<const FileId> files,
                                           const PlanOptions& options = {});

/// The cache policy of a cache storage (spec 7.4).
struct CachePolicy {
    double min_free_fraction{0.05};  ///< The part of the disk that must stay free. The default is 5 %.
    std::int64_t min_free_bytes{0};  ///< The free space that must stay, in bytes, when it is more.
};

/// The result of make_room().
struct RoomReport {
    std::int64_t removed{0};      ///< The replicas that were removed.
    std::int64_t freed_bytes{0};  ///< The bytes of those replicas.
    std::int64_t used_bytes{0};   ///< The bytes of the replicas of the storage after the removals.
    bool enough{true};            ///< False when the storage cannot get the room.
};

/// Removes replicas of a cache storage until it has room for the bytes: the quota and the minimum
/// free space of the disk (spec 7.4). It never removes a pinned replica, or the only present or
/// changed replica of a file. Corrupt replicas go first, then the replica that was used least
/// recently. Each row is removed from the database before its file is deleted.
[[nodiscard]] Result<RoomReport> make_room(AssetStore& store, StorageId storage, HostId host, std::int64_t needed_bytes,
                                           const CachePolicy& policy = {});

/// The progress of a copy in bytes. The callback gives false to stop the copy.
using CopyProgress = std::function<bool(std::int64_t done, std::int64_t total)>;

/// The settings of run_copy().
struct CopyOptions {
    std::size_t buffer_bytes{1U << 20U};       ///< The size of one read. The default is 1 MiB.
    CopyProgress progress;                     ///< Called after each read.
    const std::atomic<bool>* cancel{nullptr};  ///< When it becomes true, the copy stops.
    CachePolicy cache;                         ///< The policy when the target is a cache storage.
};

/// The result of run_copy().
struct CopyResult {
    StorageId source{0};                ///< The storage of the replica that was copied.
    std::int64_t bytes{0};              ///< The bytes that were copied.
    std::int64_t evicted{0};            ///< Replicas that the cache policy removed to make room.
    std::vector<std::string> warnings;  ///< Sources that failed, with the reason.
};

/// Copies a file to its pending replica (spec 7.2). It tries the readable replicas of the host in
/// the resolve order. It writes "<rel_path>.deckcast-part", computes the hash while it copies, sets
/// the time of the source, and renames the part to the final name. A different hash makes the
/// source corrupt, and the copier tries the next source. On success the replica is present and
/// verified. On failure it is pending again. A stop gives ErrorCode::conflict.
[[nodiscard]] Result<CopyResult> run_copy(AssetStore& store, ReplicaId replica, HostId host,
                                          const CopyOptions& options = {});

/// The result of run_copies().
struct CopiesReport {
    std::int64_t copied{0};           ///< Jobs that succeeded.
    std::int64_t failed{0};           ///< Jobs that failed.
    std::int64_t bytes{0};            ///< The bytes that were copied.
    std::int64_t evicted{0};          ///< Replicas that the cache policy removed.
    std::vector<std::string> errors;  ///< One message for each failed job.
    bool cancelled{false};            ///< True when the cancel flag stopped the copies.
};

/// Runs the jobs of a plan in order. A failed job does not stop the others. The progress of the
/// options is for each job.
[[nodiscard]] Result<CopiesReport> run_copies(AssetStore& store, std::span<const CopyJob> jobs, HostId host,
                                              const CopyOptions& options = {});

/// Gives the content hash of a bundle: the BLAKE3 hash of its manifest (spec 7.3). The manifest has
/// one line for each regular file below the folder, sorted by relative path: the relative path, a
/// tab, the size in decimal, a tab, the content hash of the file, and a line feed. Names that start
/// with ".deckcast" are not in the manifest.
[[nodiscard]] Result<std::string> bundle_hash(const std::filesystem::path& folder, const HashOptions& options = {});

/// Gives the manifest of a bundle as text, as bundle_hash() reads it.
[[nodiscard]] Result<std::string> bundle_manifest(const std::filesystem::path& folder, const HashOptions& options = {});

}  // namespace dc::assets
