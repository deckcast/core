// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Object storages in the asset store (spec section 16): the S3 client of each storage, the mount
/// check with the marker object, the scan of a bucket, copies to and from object storage, the
/// clean-up of stopped uploads, and presigned read URLs.
///
/// This header is available when core is built with dc_object (DC_ASSETS_WITH_OBJECT is 1). The
/// functions wait for the network. Run them on a worker thread, never on the audio thread.

#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/object/s3.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::assets {

/// The name of the user metadata that holds the BLAKE3 content hash of an object (spec 16.5):
/// the header x-amz-meta-deckcast-blake3.
inline constexpr std::string_view blake3_metadata = "deckcast-blake3";

/// The default priority of an object storage (spec 16.1). A host uses a disk replica first.
inline constexpr int object_storage_priority = 500;

/// Gives the keys of a credential profile. The default is object::load_credentials().
using CredentialSource = std::function<Result<object::Credentials>(std::string_view profile)>;

/// The settings of an ObjectAccess.
struct ObjectAccessOptions {
    CredentialSource credentials;  ///< Empty uses object::load_credentials().
    object::S3Options s3;          ///< The settings of each S3 client.
    /// The size of a part of a multipart upload, and the largest file of a single PUT. The default
    /// is 64 MiB (spec 16.5). Some services need smaller parts. The minimum of the API is 5 MiB.
    std::int64_t part_bytes{object::s3_part_bytes};
};

/// Gives the S3 clients of the object storages that one host can reach. For each storage, it reads
/// the location (asset_object_store) and the mount of the host. The root of the mount is the name
/// of the credential profile (spec 16.2). It keeps each client until forget().
class ObjectAccess {
public:
    /// Makes the access of a host. The store and the HTTP client must stay until it is released.
    ObjectAccess(AssetStore& store, net::HttpClient& http, HostId host, ObjectAccessOptions options = {});

    /// Gives the host.
    [[nodiscard]] HostId host() const noexcept { return host_; }

    /// Gives the settings.
    [[nodiscard]] const ObjectAccessOptions& options() const noexcept { return options_; }

    /// Gives the client of an object storage. It fails with invalid_argument for a storage of another
    /// kind, with not_found when the storage has no location or the host has no enabled mount of it,
    /// and with the failure of the credential source.
    [[nodiscard]] Result<object::S3Client*> client(StorageId storage);

    /// Gives the location of an object storage, as client() read it.
    [[nodiscard]] Result<ObjectStore> location(StorageId storage);

    /// Gives the key of a relative path: the prefix of the location and the path.
    [[nodiscard]] static std::string key_of(const ObjectStore& location, std::string_view rel_path);

    /// Forgets the clients, for example after a change of a location, a mount or the keys.
    void forget() noexcept { clients_.clear(); }

private:
    /// A client and its location.
    struct Entry {
        ObjectStore location;
        std::unique_ptr<object::S3Client> client;
    };

    AssetStore& store_;
    net::HttpClient& http_;
    HostId host_;
    ObjectAccessOptions options_;
    std::map<StorageId, Entry> clients_;
};

/// Checks the marker object of each enabled mount of an object storage of the host (spec 16.3) and
/// writes the states with AssetStore::record_mount_checks(). A service that cannot be reached, keys
/// that the service refuses, and a missing marker give offline. A marker of another storage gives
/// mismatch.
[[nodiscard]] Result<std::vector<MountCheck>> check_object_mounts(AssetStore& store, ObjectAccess& access);

/// Writes the marker object of an object storage, when the storage has none. A marker of a
/// different storage gives ErrorCode::conflict and is not replaced.
[[nodiscard]] Result<void> prepare_object_root(AssetStore& store, ObjectAccess& access, StorageId storage);

/// Lists the keys below the prefix of an object storage and reconciles them with the replicas of the
/// storage (spec 16.6). It compares the size and the Last-Modified time; it reads an object only for
/// a hash (options.hash) when the object has no hash in its metadata. The mount of the host must be
/// online, else it gives ErrorCode::io and changes nothing. It marks replicas missing only after a
/// complete list and a second check of the marker. A scan of an object storage does not find moves
/// and has no part files.
[[nodiscard]] Result<ScanReport> scan_object_storage(AssetStore& store, ObjectAccess& access, StorageId storage,
                                                     const ScanOptions& options = {});

/// Copies a file to its pending replica, when the target or the only sources are object storages
/// (spec 16.5). For other copies it calls run_copy().
/// - To an object storage: it reads a disk replica that the host can read, one PUT for a file
///   smaller than 64 MiB, else a multipart upload with parts of 64 MiB. A stopped upload continues
///   with the parts that the service has. The object gets the BLAKE3 hash in its metadata. The hash
///   of the read is compared before the upload completes; a different hash makes the source corrupt.
/// - From an object storage to a disk: it reads ranges of 8 MiB into the part file and continues a
///   part file of a stopped copy. It checks the hash, renames the part, and sets the time of the file
///   to the time of the object.
/// A bundle, and a copy between two object storages, give ErrorCode::unsupported.
[[nodiscard]] Result<CopyResult> run_object_copy(AssetStore& store, ObjectAccess& access, ReplicaId replica,
                                                 const CopyOptions& options = {});

/// Runs the jobs of a plan with run_object_copy(), as run_copies() does.
[[nodiscard]] Result<CopiesReport> run_object_copies(AssetStore& store, ObjectAccess& access,
                                                     std::span<const CopyJob> jobs, const CopyOptions& options = {});

/// Stops the multipart uploads below the prefix of an object storage that started before a time
/// (spec 16.5: older than 24 hours). Gives the number of stopped uploads.
[[nodiscard]] Result<std::int64_t> clean_object_uploads(AssetStore& store, ObjectAccess& access, StorageId storage,
                                                        std::int64_t started_before_ms);

/// Gives a URL that reads a present replica of an object storage until it expires (spec 16.4: 15
/// minutes), for example for a redirect of Keep.
[[nodiscard]] Result<std::string> presign_replica(AssetStore& store, ObjectAccess& access, ReplicaId replica,
                                                  std::chrono::seconds expires = std::chrono::seconds{900});

}  // namespace dc::assets
