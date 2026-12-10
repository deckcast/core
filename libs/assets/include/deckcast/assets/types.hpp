// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The data model of asset storage: hosts, storages, mounts, assets, files and replicas.
/// See docs/specs/asset-storage.md.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dc::assets {

/// The ID of a host in the database. IDs start at 1.
using HostId = std::int64_t;

/// The ID of a storage.
using StorageId = std::int64_t;

/// The ID of an asset.
using AssetId = std::int64_t;

/// The ID of a file (one rendition of an asset).
using FileId = std::int64_t;

/// The ID of a replica (one copy of a file on one storage).
using ReplicaId = std::int64_t;

/// The ID of a track in the table "track" of dc_library, in the same database.
using TrackId = std::int64_t;

/// The database key of a volume.
using VolumeId = std::int64_t;

/// The schema version that this code writes. Version 2 adds the links of library tracks, and
/// version 3 the locations of object storages.
inline constexpr int schema_version = 4;

/// The name of the schema module in a shared database, and the module of its changes in the
/// change log.
inline constexpr std::string_view module = "assets";

/// The kind of a storage.
enum class StorageKind : std::uint8_t {
    local = 1,      ///< A disk in one host.
    network = 2,    ///< A share that many hosts can mount, for example on a NAS.
    removable = 3,  ///< A removable drive.
    object = 4,     ///< A bucket and a key prefix in a service with the S3 API. See ObjectStore.
};

/// The purposes of a storage, as flags. A storage can have more than one.
enum Purpose : std::uint32_t {
    purpose_library = 1U << 0U,  ///< Holds the master copies of the library.
    purpose_ingest = 1U << 1U,   ///< A drop folder for new files.
    purpose_cache = 1U << 2U,    ///< Holds copies for playout. A copier can remove them.
    purpose_archive = 1U << 3U,  ///< Holds files that are not in use.
    purpose_proxy = 1U << 4U,    ///< Holds small proxies for preview.
    purpose_backup = 1U << 5U,   ///< Holds backup replicas (spec 17.2). The cache policy never removes them.
};

/// All the purpose flags together.
inline constexpr std::uint32_t all_purposes = 0x3FU;

/// The state of a mount, from the last mount check of its host.
enum class MountState : std::uint8_t {
    unknown = 0,   ///< Not checked yet.
    online = 1,    ///< The marker exists and has the UUID of the storage.
    offline = 2,   ///< The root or the marker does not exist, or cannot be read.
    mismatch = 3,  ///< The marker has the UUID of a different storage.
};

/// The kind of the content of an asset.
enum class AssetKind : std::uint8_t {
    audio = 1,     ///< Music, jingles, adverts, voice tracks.
    video = 2,     ///< Video clips.
    image = 3,     ///< Logos, cover art, slides.
    graphics = 4,  ///< Graphics templates, for example HTML templates for CasparCG.
    document = 5,  ///< Scripts, running orders, PDF files.
    data = 6,      ///< Machine data, for example captions or analysis.
    other = 7,     ///< Any other content.
};

/// The state of an asset.
enum class AssetState : std::uint8_t {
    active = 1,    ///< In use.
    archived = 2,  ///< Not in use. Its files can be on archive storages only.
    deleted = 3,   ///< Marked for removal. A later clean-up removes the files.
};

/// The role of a file of an asset.
enum class FileRole : std::uint8_t {
    original = 1,   ///< The file as it came in.
    house = 2,      ///< A conversion to the house format of a channel.
    proxy = 3,      ///< A small copy for preview.
    thumbnail = 4,  ///< A still image.
    waveform = 5,   ///< Waveform data for display.
    sidecar = 6,    ///< Other data, for example captions. The name makes it unique.
};

/// The state of a replica.
enum class ReplicaState : std::uint8_t {
    present = 1,  ///< The copy exists and matches the file.
    missing = 2,  ///< The last scan did not find the copy.
    pending = 3,  ///< A copy is planned.
    copying = 4,  ///< A copier writes the copy now.
    changed = 5,  ///< The size or time differ from the file. A check of the hash is necessary.
    corrupt = 6,  ///< The hash differs from the file.
};

/// Gives the name of a storage kind, for logs and JSON: "local", "network", "removable" or "object".
[[nodiscard]] const char* to_string(StorageKind kind) noexcept;

/// Gives the name of a mount state: "unknown", "online", "offline" or "mismatch".
[[nodiscard]] const char* to_string(MountState state) noexcept;

/// Gives the name of an asset kind: "audio", "video", "image", "graphics", "document", "data" or "other".
[[nodiscard]] const char* to_string(AssetKind kind) noexcept;

/// Gives the name of an asset state: "active", "archived" or "deleted".
[[nodiscard]] const char* to_string(AssetState state) noexcept;

/// Gives the name of a file role: "original", "house", "proxy", "thumbnail", "waveform" or "sidecar".
[[nodiscard]] const char* to_string(FileRole role) noexcept;

/// Gives the name of a replica state: "present", "missing", "pending", "copying", "changed" or "corrupt".
[[nodiscard]] const char* to_string(ReplicaState state) noexcept;

/// A computer that reads or writes assets.
struct Host {
    HostId id{0};                  ///< 0 until the store keeps the host.
    std::string uuid;              ///< The host identity. See load_host_identity().
    std::string name;              ///< A name for people, for example "Engine 1".
    std::string role;              ///< Free text, for example "server", "engine", "studio" or "ingest".
    std::int64_t last_seen_ms{0};  ///< When the host last checked its mounts, in ms since 1970.

    /// Compares all the fields.
    friend bool operator==(const Host&, const Host&) = default;
};

/// A place that holds asset files, with one root folder.
struct Storage {
    StorageId id{0};                          ///< 0 until the store keeps the storage.
    std::string uuid;                         ///< The identity. The marker in the root has the same UUID.
    std::string name;                         ///< A name for people, for example "NAS media".
    StorageKind kind{StorageKind::network};   ///< The kind.
    std::uint32_t purposes{purpose_library};  ///< The Purpose flags.
    int priority{100};                        ///< A lower number is a better source.
    bool read_only{false};                    ///< When true, no program writes to the storage.
    std::optional<HostId> owner_host;         ///< The host that holds a local or removable storage.
    std::int64_t quota_bytes{0};              ///< The maximum size of the files of a cache. 0 is no limit.

    /// Compares all the fields.
    friend bool operator==(const Storage&, const Storage&) = default;
};

/// The location of a storage of kind object: one bucket and one key prefix in a service with the
/// S3 API (spec 16.1). The database holds no key: the root of a mount of the storage is the name of
/// a credential profile on the host (spec 16.2).
struct ObjectStore {
    StorageId storage{0};             ///< The storage. It must be of kind object.
    std::string endpoint;             ///< The URL of the service, for example "https://s3.eu-west-1.amazonaws.com".
    std::string region{"us-east-1"};  ///< The signing region.
    std::string bucket;               ///< The bucket name.
    std::string prefix;               ///< The key prefix: empty, or ends with "/".
    bool path_style{true};            ///< Use endpoint/bucket/key. When false, bucket.endpoint/key.
    std::string storage_class;        ///< The storage class of new objects. Empty: the default of the bucket.
    std::string encryption;           ///< Empty, "AES256" or "aws:kms:<key id>".
    bool checksums{true};             ///< Send the x-amz-checksum-sha256 headers.
    bool conditional_writes{true};    ///< The service supports If-None-Match on a write.

    /// Compares all the fields.
    friend bool operator==(const ObjectStore&, const ObjectStore&) = default;
};

/// How one host reaches one storage.
struct Mount {
    HostId host{0};                         ///< The host.
    StorageId storage{0};                   ///< The storage.
    std::string root;                       ///< The root folder on the host, in UTF-8, in the form of its system.
    bool enabled{true};                     ///< When false, the host does not use the mount.
    MountState state{MountState::unknown};  ///< The result of the last check.
    std::int64_t checked_ms{0};             ///< When the host last checked the mount, in ms since 1970.

    /// Compares all the fields.
    friend bool operator==(const Mount&, const Mount&) = default;
};

/// One item of content.
struct Asset {
    AssetId id{0};                         ///< 0 until the store keeps the asset.
    std::string uuid;                      ///< A stable identity. Empty gives a new UUID.
    AssetKind kind{AssetKind::audio};      ///< The kind of content.
    std::string title;                     ///< A name for people.
    AssetState state{AssetState::active};  ///< The state.
    std::int64_t created_ms{0};            ///< When the asset was made, in ms since 1970. 0 gives now.
    std::int64_t updated_ms{0};            ///< When the asset last changed. The store sets it.

    /// Compares all the fields.
    friend bool operator==(const Asset&, const Asset&) = default;
};

/// One rendition of an asset.
struct AssetFile {
    FileId id{0};                       ///< 0 until the store keeps the file.
    AssetId asset{0};                   ///< The asset.
    FileRole role{FileRole::original};  ///< The role.
    std::string name;                   ///< Empty, or a name that makes a sidecar unique.
    std::string media_type;             ///< The MIME type, for example "audio/flac".
    std::int64_t size{0};               ///< The size in bytes.
    std::string content_hash;           ///< Empty, or "<algorithm>:<hex>".
    std::int64_t duration_ms{0};        ///< The length of audio or video, or 0.
    bool is_bundle{false};              ///< True when the file is a folder.

    /// Compares all the fields.
    friend bool operator==(const AssetFile&, const AssetFile&) = default;
};

/// One copy of a file on one storage.
struct Replica {
    ReplicaId id{0};                            ///< 0 until the store keeps the replica.
    FileId file{0};                             ///< The file.
    StorageId storage{0};                       ///< The storage.
    std::string rel_path;                       ///< The path below the root of the storage. See paths.hpp.
    std::int64_t size{0};                       ///< The size that the last scan or copy found.
    std::int64_t mtime{0};                      ///< The modification time, in seconds since 1970.
    ReplicaState state{ReplicaState::present};  ///< The state.
    std::int64_t verified_ms{0};                ///< When a program last compared the hash, or 0.
    std::int64_t last_used_ms{0};               ///< When an engine last played the replica.
    std::int64_t pinned_until_ms{0};            ///< A cache keeps the replica until this time. 0 is not pinned.

    /// Compares all the fields.
    friend bool operator==(const Replica&, const Replica&) = default;
};

/// A volume: one name and one ID for a content space on more than one storage (spec 18.1). The
/// storages of a volume are its members.
struct Volume {
    VolumeId id{0};                           ///< 0 until the store keeps the volume.
    std::string uuid;                         ///< The identity. Empty gives a new UUID.
    std::string name;                         ///< A unique name for people, for example "media".
    std::uint32_t purposes{purpose_library};  ///< The Purpose flags of the members.
    int min_copies{0};                        ///< The members that must have each file. 0: all members.

    /// Compares all the fields.
    friend bool operator==(const Volume&, const Volume&) = default;
};

/// The prefix of a channel in a volume (spec 18.2).
struct VolumePrefix {
    VolumeId volume{0};   ///< The volume.
    std::string channel;  ///< The key of the channel. Empty: the shared prefix.
    std::string prefix;   ///< A relative path that ends with "/", for example "radio/fm/".

    /// Compares all the fields.
    friend bool operator==(const VolumePrefix&, const VolumePrefix&) = default;
};

}  // namespace dc::assets
