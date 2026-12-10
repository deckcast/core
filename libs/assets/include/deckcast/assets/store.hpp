// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The asset store: hosts, storages, mounts, assets, files and replicas in a dc_db database, and
/// the resolve of a file to a path that a host can read.
///
/// An AssetStore is for one thread at a time, as its connection is. It is not for the audio thread.

#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/db/archive.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/connection.hpp>

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dc::assets {

namespace detail {
/// One storage as the resolve of one host sees it. Internal to the store.
struct StorageView;
}  // namespace detail

/// How resolve() checks a replica before it gives its path.
enum class Verify : std::uint8_t {
    none = 0,    ///< Uses the database only. The fastest.
    exists = 1,  ///< Also checks that the file exists, and tries the next replica when it does not.
};

/// The settings of resolve().
struct ResolveOptions {
    Verify verify{Verify::none};     ///< The check of the file.
    bool allow_unknown{false};       ///< Also uses mounts that the host did not check yet.
    std::optional<VolumeId> volume;  ///< Only the members of this volume (spec 18.3).
};

/// A replica that a host can read.
struct Resolved {
    std::filesystem::path path;  ///< The absolute path on the host.
    ReplicaId replica{0};        ///< The replica.
    StorageId storage{0};        ///< The storage of the replica.

    /// Compares all the fields.
    friend bool operator==(const Resolved&, const Resolved&) = default;
};

/// The filters and the page of find_assets().
struct AssetQuery {
    std::string text;                     ///< Words that the title must contain, case ignored. Empty: all.
    std::optional<AssetKind> kind;        ///< Only this kind.
    std::optional<AssetState> state;      ///< Only this state.
    std::optional<StorageId> on_storage;  ///< Only assets with a replica on this storage.
    AssetId after{0};                     ///< The last ID of the previous page, or 0 for the first page.
    int limit{100};                       ///< The page size, from 1 to 500.
};

/// The result of the check of one mount.
struct MountCheck {
    StorageId storage{0};                   ///< The storage.
    MountState state{MountState::unknown};  ///< The new state.
    std::string message;                    ///< Why the mount is not online, or empty.
};

/// Gives the schema of the asset tables (the module `module`) for a back end, for db::import_archive() and
/// db::test_restore().
[[nodiscard]] db::ModuleSchema assets_schema(db::Backend backend) noexcept;

/// The asset store in one database.
class AssetStore {
public:
    /// Opens or makes the tables of the module "assets", and changes them to the current version.
    /// The store records each change in the change log, with the origin, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<AssetStore>> open(const db::Config& config,
                                                                  std::string_view origin = {});

    /// Uses a connection that is already open, for example from db::open_profile().
    [[nodiscard]] static Result<std::unique_ptr<AssetStore>> open(std::unique_ptr<db::Connection> connection,
                                                                  std::string_view origin = {});

    /// Closes the database.
    ~AssetStore();

    AssetStore(const AssetStore&) = delete;
    AssetStore& operator=(const AssetStore&) = delete;

    /// Gives the database connection, for example for a transaction around many changes.
    [[nodiscard]] db::Connection& connection() noexcept { return *db_; }

    // Hosts

    /// Adds a host, or updates the name and role of the host with the same UUID. Gives its ID.
    [[nodiscard]] Result<HostId> register_host(const Host& host);

    /// Gives the host, or no value.
    [[nodiscard]] Result<std::optional<Host>> find_host(HostId id);

    /// Gives the host with the UUID, or no value.
    [[nodiscard]] Result<std::optional<Host>> find_host_by_uuid(std::string_view uuid);

    /// Gives all hosts, ordered by name.
    [[nodiscard]] Result<std::vector<Host>> hosts();

    /// Removes a host and its mounts. Storages that the host owns stay, with no owner.
    [[nodiscard]] Result<void> remove_host(HostId id);

    // Storages

    /// Adds a storage. An empty UUID gives a new UUID. Gives its ID.
    [[nodiscard]] Result<StorageId> add_storage(const Storage& storage);

    /// Writes all the fields of a storage. The UUID does not change.
    [[nodiscard]] Result<void> update_storage(const Storage& storage);

    /// Removes a storage and its mounts. A storage that has replicas gives ErrorCode::conflict.
    [[nodiscard]] Result<void> remove_storage(StorageId id);

    /// Gives the storage, or no value.
    [[nodiscard]] Result<std::optional<Storage>> find_storage(StorageId id);

    /// Gives the storage with the UUID, or no value.
    [[nodiscard]] Result<std::optional<Storage>> find_storage_by_uuid(std::string_view uuid);

    /// Gives all storages, ordered by priority and ID.
    [[nodiscard]] Result<std::vector<Storage>> storages();

    /// Writes the location of an object storage (spec 16.1). The storage must exist and be of kind
    /// object, the endpoint must be an http or https URL, the bucket must not be empty, and the prefix
    /// must be empty or end with "/". Else it gives ErrorCode::invalid_argument.
    [[nodiscard]] Result<void> set_object_store(const ObjectStore& location);

    /// Gives the location of an object storage, or no value.
    [[nodiscard]] Result<std::optional<ObjectStore>> find_object_store(StorageId storage);

    // Mounts

    /// Adds or replaces the mount of a host for a storage. The state becomes unknown until the next
    /// check, unless the root does not change.
    [[nodiscard]] Result<void> set_mount(const Mount& mount);

    /// Removes the mount of a host for a storage.
    [[nodiscard]] Result<void> remove_mount(HostId host, StorageId storage);

    /// Gives the mounts of a host, ordered by storage.
    [[nodiscard]] Result<std::vector<Mount>> mounts(HostId host);

    /// Gives the mounts of a storage on all hosts, ordered by host.
    [[nodiscard]] Result<std::vector<Mount>> storage_mounts(StorageId storage);

    /// Checks the marker of each enabled mount of the host, writes the states and sets the last
    /// seen time of the host. Run it on the host itself, when the program starts and then from time
    /// to time. It does not check the mounts of object storages: check_object_mounts() of
    /// deckcast/assets/object.hpp does.
    [[nodiscard]] Result<std::vector<MountCheck>> check_mounts(HostId host);

    /// Writes the results of mount checks that a program made itself, for example the checks of
    /// object storages, with the check time and the last seen time of the host.
    [[nodiscard]] Result<void> record_mount_checks(HostId host, std::span<const MountCheck> checks);

    /// Makes the root of a mount ready: writes the marker of the storage when the root has none.
    /// The root must exist. A marker of a different storage gives ErrorCode::conflict.
    [[nodiscard]] Result<void> prepare_root(StorageId storage, const std::filesystem::path& root);

    // Assets

    /// Adds an asset. An empty UUID gives a new UUID, and a zero created_ms gives now. Gives its ID.
    [[nodiscard]] Result<AssetId> add_asset(const Asset& asset);

    /// Writes the kind, title and state of an asset, and sets updated_ms to now.
    [[nodiscard]] Result<void> update_asset(const Asset& asset);

    /// Removes an asset with its files and their replicas from the database. The files on the
    /// storages stay.
    [[nodiscard]] Result<void> remove_asset(AssetId id);

    /// Gives the asset, or no value.
    [[nodiscard]] Result<std::optional<Asset>> find_asset(AssetId id);

    /// Gives the asset with the UUID, or no value.
    [[nodiscard]] Result<std::optional<Asset>> find_asset_by_uuid(std::string_view uuid);

    /// Gives the number of assets.
    [[nodiscard]] Result<std::int64_t> asset_count();

    /// Gives one page of the assets that match the query, ordered by ID. A limit out of range gives
    /// ErrorCode::invalid_argument.
    [[nodiscard]] Result<std::vector<Asset>> find_assets(const AssetQuery& query);

    // Files

    /// Adds a file to an asset. A second file with the same role and name gives ErrorCode::conflict.
    [[nodiscard]] Result<FileId> add_file(const AssetFile& file);

    /// Writes all the fields of a file except its asset.
    [[nodiscard]] Result<void> update_file(const AssetFile& file);

    /// Removes a file and its replicas from the database.
    [[nodiscard]] Result<void> remove_file(FileId id);

    /// Gives the file, or no value.
    [[nodiscard]] Result<std::optional<AssetFile>> find_file(FileId id);

    /// Gives the file of an asset with a role and name, or no value.
    [[nodiscard]] Result<std::optional<AssetFile>> find_file(AssetId asset, FileRole role, std::string_view name = {});

    /// Gives the files of an asset, ordered by role and name.
    [[nodiscard]] Result<std::vector<AssetFile>> files(AssetId asset);

    // Replicas

    /// Adds a replica. The store keeps the relative path in the normal form. A second replica of the
    /// file on the storage, or a path that a replica of the storage has, gives ErrorCode::conflict.
    [[nodiscard]] Result<ReplicaId> add_replica(const Replica& replica);

    /// Sets the state of a replica. Also sets the size, time and verified time when they have values.
    [[nodiscard]] Result<void> set_replica_state(ReplicaId id, ReplicaState state,
                                                 std::optional<std::int64_t> size = {},
                                                 std::optional<std::int64_t> mtime = {},
                                                 std::optional<std::int64_t> verified_ms = {});

    /// Changes the relative path of a replica, for example after a rename on the storage.
    [[nodiscard]] Result<void> move_replica(ReplicaId id, std::string_view rel_path);

    /// Sets the last use of a replica. Records no change in the change log.
    [[nodiscard]] Result<void> touch_replica(ReplicaId id, std::int64_t used_ms);

    /// Pins a replica of a cache until a time. 0 removes the pin. Records no change in the change log.
    [[nodiscard]] Result<void> pin_replica(ReplicaId id, std::int64_t until_ms);

    /// Removes a replica from the database. The file on the storage stays.
    [[nodiscard]] Result<void> remove_replica(ReplicaId id);

    /// Gives the replica, or no value.
    [[nodiscard]] Result<std::optional<Replica>> find_replica(ReplicaId id);

    /// Gives the replica at a relative path of a storage, or no value.
    [[nodiscard]] Result<std::optional<Replica>> find_replica(StorageId storage, std::string_view rel_path);

    /// Gives the replicas of a file, ordered by storage.
    [[nodiscard]] Result<std::vector<Replica>> replicas(FileId file);

    /// Gives the number of replicas of a storage.
    [[nodiscard]] Result<std::int64_t> replica_count(StorageId storage);

    // Tracks of the music library

    /// Links a track of the library to an asset. A track has at most one asset: a new link replaces
    /// the old one. The store does not check that the track exists.
    [[nodiscard]] Result<void> link_track(TrackId track, AssetId asset);

    /// Removes the link of a track. A track with no link is not an error.
    [[nodiscard]] Result<void> unlink_track(TrackId track);

    /// Gives the asset of a track, or no value.
    [[nodiscard]] Result<std::optional<AssetId>> track_asset(TrackId track);

    /// Gives the tracks that link to an asset, ordered by ID.
    [[nodiscard]] Result<std::vector<TrackId>> asset_tracks(AssetId asset);

    /// Gives the number of linked tracks.
    [[nodiscard]] Result<std::int64_t> linked_track_count();

    // Volumes (spec section 18)

    /// Adds a volume and gives its ID. The name must be unique and not empty. min_copies must not be
    /// negative. A name or UUID in use gives conflict.
    [[nodiscard]] Result<VolumeId> add_volume(const Volume& volume);

    /// Changes the name, the purposes and min_copies of a volume. The UUID does not change.
    [[nodiscard]] Result<void> update_volume(const Volume& volume);

    /// Removes a volume and its prefixes. A volume that has members gives conflict.
    [[nodiscard]] Result<void> remove_volume(VolumeId id);

    /// Gives a volume, or no value.
    [[nodiscard]] Result<std::optional<Volume>> find_volume(VolumeId id);

    /// Gives the volume with a name, or no value.
    [[nodiscard]] Result<std::optional<Volume>> find_volume_by_name(std::string_view name);

    /// Gives all volumes, ordered by ID.
    [[nodiscard]] Result<std::vector<Volume>> volumes();

    /// Makes a storage a member of a volume, or (with no value) removes it from its volume. A storage
    /// is a member of at most one volume. A cache storage gives invalid_argument. The replicas stay.
    /// Write the marker again (prepare_root()) to put the volume in it.
    [[nodiscard]] Result<void> set_volume_member(StorageId storage, std::optional<VolumeId> volume);

    /// Gives the volume of a storage, or no value.
    [[nodiscard]] Result<std::optional<VolumeId>> volume_of(StorageId storage);

    /// Gives the UUID of the volume of a storage, or an empty text. The marker holds it.
    [[nodiscard]] Result<std::string> volume_uuid_of(StorageId storage);

    /// Gives the members of a volume, ordered by priority, then by ID.
    [[nodiscard]] Result<std::vector<Storage>> volume_members(VolumeId volume);

    /// Sets the prefix of a channel in a volume (spec 18.2). The empty channel is the shared prefix.
    /// The prefix is a relative path; a "/" is added at its end. A prefix that is below a prefix of a
    /// different channel, or above one, gives conflict. It does not move files.
    [[nodiscard]] Result<void> set_volume_prefix(VolumeId volume, std::string_view channel, std::string_view prefix);

    /// Removes the prefix of a channel. A channel with no prefix is not an error.
    [[nodiscard]] Result<void> remove_volume_prefix(VolumeId volume, std::string_view channel);

    /// Gives the prefixes of a volume, ordered by prefix.
    [[nodiscard]] Result<std::vector<VolumePrefix>> volume_prefixes(VolumeId volume);

    /// Gives the channel of a relative path in a volume, or no value when it is below no prefix.
    [[nodiscard]] Result<std::optional<std::string>> channel_of(VolumeId volume, std::string_view rel_path);

    /// Gives the prefix of a channel in a volume, or no value.
    [[nodiscard]] Result<std::optional<std::string>> prefix_of(VolumeId volume, std::string_view channel);

    // Resolve

    /// Gives the best replica of a file that the host can read: a storage that the host owns first,
    /// then a cache, then the lower priority. Gives ErrorCode::not_found when no replica is readable.
    /// A replica on an object storage has no path, so resolve does not use it (spec 16.4).
    [[nodiscard]] Result<Resolved> resolve(FileId file, HostId host, const ResolveOptions& options = {});

    /// Resolves many files with few queries. Each result has no value when no replica is readable.
    [[nodiscard]] Result<std::vector<std::optional<Resolved>>> resolve_many(std::span<const FileId> files, HostId host,
                                                                            const ResolveOptions& options = {});

    /// Gives all the replicas of a file that the host can read, best first, in the order of
    /// resolve(). Empty when no replica is readable. The copier uses it to try each source.
    [[nodiscard]] Result<std::vector<Resolved>> resolve_all(FileId file, HostId host,
                                                            const ResolveOptions& options = {});

    /// Gives the replicas of a file that are present on any storage, in the resolve order of no host,
    /// with the replicas of object storages after the others (spec 16.4). Use it to plan a copy when
    /// resolve() gives ErrorCode::not_found.
    [[nodiscard]] Result<std::vector<Replica>> sources(FileId file);

    /// Reads the mounts and storages again on the next resolve. Call it when the change log has a
    /// change of a storage or a mount from a different program.
    void reload_mounts() noexcept;

private:
    /// Takes the open connection and its change log. Use open().
    AssetStore(std::unique_ptr<db::Connection> db, std::unique_ptr<db::ChangeLog> changes);

    /// Records a change in the change log.
    [[nodiscard]] Result<void> changed(std::string_view entity, std::int64_t id, db::ChangeType type);

    /// Runs a statement that must change one row, and records the change, in one transaction.
    [[nodiscard]] Result<void> logged_update(std::string_view sql, std::initializer_list<db::Value> values,
                                             const char* not_found, std::string_view entity, std::int64_t id,
                                             db::ChangeType type);

    /// The storages that one host can reach, with their resolve order. Internal to the store.
    using HostView = std::unordered_map<StorageId, detail::StorageView>;

    /// Gives the resolve view of a host, read once and kept until a mount or storage changes.
    [[nodiscard]] Result<const HostView*> view_of(HostId host);

    /// The kept statements and the resolve cache.
    struct State;

    std::unique_ptr<db::Connection> db_;
    std::unique_ptr<db::ChangeLog> changes_;  // After db_, so that it is destroyed first.
    std::unique_ptr<State> state_;            // After db_, so that it is destroyed first.
};

}  // namespace dc::assets
