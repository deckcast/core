// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/db/migrate.hpp>

#include <algorithm>
#include <chrono>
#include <string>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "schema.hpp"

namespace dc::assets {

namespace detail {

/// One storage as the resolve of one host sees it.
struct StorageView {
    std::string root;                           ///< The root of the mount.
    MountState state{MountState::unknown};      ///< The state of the mount.
    std::tuple<int, int, int, StorageId> rank;  ///< The resolve order: lower is better.
    VolumeId volume{0};                         ///< The volume of the storage, or 0.
};

}  // namespace detail

namespace {

using detail::StorageView;

using db::Value;

/// The columns of asset_host, in the order of read_host().
constexpr std::string_view host_columns = "id, uuid, name, host_role, last_seen_ms";

/// The columns of asset_storage, in the order of read_storage().
constexpr std::string_view storage_columns =
    "id, uuid, name, kind, purposes, priority, is_read_only, owner_host_id, quota_bytes";

/// The columns of asset_mount, in the order of read_mount().
constexpr std::string_view mount_columns = "host_id, storage_id, root_path, enabled, state, checked_ms";

/// The columns of asset, in the order of read_asset().
constexpr std::string_view asset_columns = "id, uuid, kind, title, state, created_ms, updated_ms";

/// The columns of asset_file, in the order of read_file().
constexpr std::string_view file_columns =
    "id, asset_id, file_role, name, media_type, file_size, content_hash, duration_ms, is_bundle";

/// The columns of asset_replica, in the order of read_replica().
constexpr std::string_view replica_columns =
    "id, file_id, storage_id, rel_path, file_size, file_mtime, state, verified_ms, last_used_ms, pinned_until_ms";

/// The number of file IDs in one query of resolve_many().
constexpr std::size_t resolve_chunk = 100;

/// Gives the time now in milliseconds since 1970.
std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives an integer value, or 0 for NULL. Reals are truncated.
std::int64_t as_int(const Value& value) noexcept {
    if (const auto* i = std::get_if<std::int64_t>(&value)) {
        return *i;
    }
    if (const auto* d = std::get_if<double>(&value)) {
        return static_cast<std::int64_t>(*d);
    }
    return 0;
}

/// Gives a text value, or empty for NULL and other types.
std::string as_text(const Value& value) {
    if (const auto* s = std::get_if<std::string>(&value)) {
        return *s;
    }
    return {};
}

/// Converts a Boolean to a stored integer.
Value flag(bool value) noexcept {
    return std::int64_t{value ? 1 : 0};
}

/// Converts an enum to a stored integer.
template <class E>
Value enum_value(E value) noexcept {
    return static_cast<std::int64_t>(value);
}

/// Reads a host row.
Host read_host(const std::vector<Value>& row) {
    return Host{as_int(row[0]), as_text(row[1]), as_text(row[2]), as_text(row[3]), as_int(row[4])};
}

/// Reads a storage row.
Storage read_storage(const std::vector<Value>& row) {
    Storage s;
    s.id = as_int(row[0]);
    s.uuid = as_text(row[1]);
    s.name = as_text(row[2]);
    s.kind = static_cast<StorageKind>(as_int(row[3]));
    s.purposes = static_cast<std::uint32_t>(as_int(row[4]));
    s.priority = static_cast<int>(as_int(row[5]));
    s.read_only = as_int(row[6]) != 0;
    if (!std::holds_alternative<std::nullptr_t>(row[7])) {
        s.owner_host = as_int(row[7]);
    }
    s.quota_bytes = as_int(row[8]);
    return s;
}

/// Reads a mount row.
Mount read_mount(const std::vector<Value>& row) {
    return Mount{
        as_int(row[0]), as_int(row[1]), as_text(row[2]), as_int(row[3]) != 0, static_cast<MountState>(as_int(row[4])),
        as_int(row[5])};
}

/// Reads an asset row.
Asset read_asset(const std::vector<Value>& row) {
    return Asset{as_int(row[0]),
                 as_text(row[1]),
                 static_cast<AssetKind>(as_int(row[2])),
                 as_text(row[3]),
                 static_cast<AssetState>(as_int(row[4])),
                 as_int(row[5]),
                 as_int(row[6])};
}

/// Reads a file row.
AssetFile read_file(const std::vector<Value>& row) {
    AssetFile f;
    f.id = as_int(row[0]);
    f.asset = as_int(row[1]);
    f.role = static_cast<FileRole>(as_int(row[2]));
    f.name = as_text(row[3]);
    f.media_type = as_text(row[4]);
    f.size = as_int(row[5]);
    f.content_hash = as_text(row[6]);
    f.duration_ms = as_int(row[7]);
    f.is_bundle = as_int(row[8]) != 0;
    return f;
}

/// Reads a replica row.
Replica read_replica(const std::vector<Value>& row) {
    Replica r;
    r.id = as_int(row[0]);
    r.file = as_int(row[1]);
    r.storage = as_int(row[2]);
    r.rel_path = as_text(row[3]);
    r.size = as_int(row[4]);
    r.mtime = as_int(row[5]);
    r.state = static_cast<ReplicaState>(as_int(row[6]));
    r.verified_ms = as_int(row[7]);
    r.last_used_ms = as_int(row[8]);
    r.pinned_until_ms = as_int(row[9]);
    return r;
}

/// Reads all the rows of a query with one function.
template <class T, class Read>
Result<std::vector<T>> read_all(db::Connection& db, std::string_view sql, std::initializer_list<Value> values,
                                Read read) {
    auto rows = db.query(sql, values);
    if (!rows) {
        return rows.error();
    }
    std::vector<T> out;
    out.reserve(rows.value().rows.size());
    for (const auto& row : rows.value().rows) {
        out.push_back(read(row));
    }
    return out;
}

/// Reads the first row of a query, or no value.
template <class T, class Read>
Result<std::optional<T>> read_first(db::Connection& db, std::string_view sql, std::initializer_list<Value> values,
                                    Read read) {
    auto rows = db.query(sql, values);
    if (!rows) {
        return rows.error();
    }
    if (rows.value().rows.empty()) {
        return std::optional<T>{};
    }
    return std::optional<T>(read(rows.value().rows.front()));
}

/// Gives the text "SELECT <columns> FROM <table> <rest>".
std::string select(std::string_view columns, std::string_view table, std::string_view rest) {
    std::string sql = "SELECT ";
    sql += columns;
    sql += " FROM ";
    sql += table;
    sql += ' ';
    sql += rest;
    return sql;
}

/// Starts a transaction when the connection has none. When the caller has a transaction open, the
/// store uses it and does not commit.
class Batch {
public:
    /// Starts a transaction when the connection has none.
    [[nodiscard]] static Result<Batch> begin(db::Connection& db) {
        if (db.in_transaction()) {
            return Batch(std::nullopt);
        }
        auto t = db::Transaction::begin(db);
        if (!t) {
            return t.error();
        }
        return Batch(std::move(t).value());
    }

    /// Commits the transaction that this Batch started. Does nothing when the caller owns the transaction.
    [[nodiscard]] Result<void> commit() {
        if (transaction_) {
            return transaction_->commit();
        }
        return {};
    }

private:
    /// Keeps the transaction, or no value.
    explicit Batch(std::optional<db::Transaction> t) : transaction_(std::move(t)) {}

    std::optional<db::Transaction> transaction_;
};

/// Runs a statement that must change one row. No changed row gives not_found with the message.
Result<void> run_one(db::Connection& db, std::string_view sql, std::initializer_list<Value> values,
                     const char* not_found) {
    auto changed = db.run(sql, values);
    if (!changed) {
        return changed.error();
    }
    if (changed.value() == 0) {
        return Error{ErrorCode::not_found, not_found};
    }
    return {};
}

/// Tells if the value is a storage kind of this version. The object kind is reserved.
bool valid(StorageKind kind) noexcept {
    return kind == StorageKind::local || kind == StorageKind::network || kind == StorageKind::removable ||
           kind == StorageKind::object;
}

/// Tells if the value is an asset kind.
bool valid(AssetKind kind) noexcept {
    const auto v = static_cast<int>(kind);
    return v >= 1 && v <= 7;
}

/// Tells if the value is an asset state.
bool valid(AssetState state) noexcept {
    const auto v = static_cast<int>(state);
    return v >= 1 && v <= 3;
}

/// Tells if the value is a file role.
bool valid(FileRole role) noexcept {
    const auto v = static_cast<int>(role);
    return v >= 1 && v <= 6;
}

/// Tells if the value is a replica state.
bool valid(ReplicaState state) noexcept {
    const auto v = static_cast<int>(state);
    return v >= 1 && v <= 6;
}

/// Tells if a replica in this state has a readable file.
bool readable(ReplicaState state) noexcept {
    return state == ReplicaState::present || state == ReplicaState::changed;
}

/// Checks the fields of a storage.
Result<void> check_storage(const Storage& s) {
    if (!valid(s.kind)) {
        return Error{ErrorCode::invalid_argument, "The storage kind is not supported in this version."};
    }
    if ((s.purposes & ~all_purposes) != 0) {
        return Error{ErrorCode::invalid_argument, "The storage has an unknown purpose flag."};
    }
    if (s.quota_bytes < 0) {
        return Error{ErrorCode::invalid_argument, "The quota of a storage cannot be negative."};
    }
    if (!s.uuid.empty() && !is_valid_uuid(s.uuid)) {
        return Error{ErrorCode::invalid_argument, "The storage UUID is not correct."};
    }
    return {};
}

/// Gives the owner of a storage as a value: the host ID or NULL.
Value owner_value(const Storage& s) {
    if (s.owner_host) {
        return std::int64_t{*s.owner_host};
    }
    return nullptr;
}

/// A candidate replica of resolve().
struct Candidate {
    ReplicaId replica{0};              ///< The replica.
    StorageId storage{0};              ///< The storage.
    std::string rel_path;              ///< The relative path.
    const StorageView* view{nullptr};  ///< The mount of the host.
};

/// Picks the best candidate. With Verify::exists, skips candidates whose file does not exist.
std::optional<Resolved> pick(std::vector<Candidate>& candidates, const ResolveOptions& options) {
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.view->rank < b.view->rank; });
    for (const auto& c : candidates) {
        Resolved out{join_root(c.view->root, c.rel_path), c.replica, c.storage};
        if (options.verify == Verify::exists) {
            std::error_code ec;
            if (!std::filesystem::exists(out.path, ec)) {
                continue;
            }
        }
        return out;
    }
    return std::nullopt;
}

}  // namespace

/// Gives the name of the storage kind.
const char* to_string(StorageKind kind) noexcept {
    switch (kind) {
        case StorageKind::local: return "local";
        case StorageKind::network: return "network";
        case StorageKind::removable: return "removable";
        case StorageKind::object: return "object";
    }
    return "unknown";
}

/// Gives the name of the mount state.
const char* to_string(MountState state) noexcept {
    switch (state) {
        case MountState::unknown: return "unknown";
        case MountState::online: return "online";
        case MountState::offline: return "offline";
        case MountState::mismatch: return "mismatch";
    }
    return "unknown";
}

/// Gives the name of the asset kind.
const char* to_string(AssetKind kind) noexcept {
    switch (kind) {
        case AssetKind::audio: return "audio";
        case AssetKind::video: return "video";
        case AssetKind::image: return "image";
        case AssetKind::graphics: return "graphics";
        case AssetKind::document: return "document";
        case AssetKind::data: return "data";
        case AssetKind::other: return "other";
    }
    return "unknown";
}

/// Gives the name of the asset state.
const char* to_string(AssetState state) noexcept {
    switch (state) {
        case AssetState::active: return "active";
        case AssetState::archived: return "archived";
        case AssetState::deleted: return "deleted";
    }
    return "unknown";
}

/// Gives the name of the file role.
const char* to_string(FileRole role) noexcept {
    switch (role) {
        case FileRole::original: return "original";
        case FileRole::house: return "house";
        case FileRole::proxy: return "proxy";
        case FileRole::thumbnail: return "thumbnail";
        case FileRole::waveform: return "waveform";
        case FileRole::sidecar: return "sidecar";
    }
    return "unknown";
}

/// Gives the name of the replica state.
const char* to_string(ReplicaState state) noexcept {
    switch (state) {
        case ReplicaState::present: return "present";
        case ReplicaState::missing: return "missing";
        case ReplicaState::pending: return "pending";
        case ReplicaState::copying: return "copying";
        case ReplicaState::changed: return "changed";
        case ReplicaState::corrupt: return "corrupt";
    }
    return "unknown";
}

/// The kept statements and the resolve cache.
struct AssetStore::State {
    std::unique_ptr<db::Statement> replicas_of_file;  ///< The candidates of resolve().
    std::unique_ptr<db::Statement> replicas_chunk;    ///< The candidates of a full chunk of resolve_many().
    std::unordered_map<HostId, HostView> views;       ///< The resolve views, by host.
};

/// Opens the connection, then uses it.
Result<std::unique_ptr<AssetStore>> AssetStore::open(const db::Config& config, std::string_view origin) {
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return open(std::move(connection).value(), origin);
}

/// Gives the module name and the steps of the back end.
db::ModuleSchema assets_schema(db::Backend backend) noexcept {
    return db::ModuleSchema{module, detail::schema_of(backend)};
}

/// Runs the migrations of the module "assets" and opens the change log.
Result<std::unique_ptr<AssetStore>> AssetStore::open(std::unique_ptr<db::Connection> connection,
                                                     std::string_view origin) {
    if (!connection) {
        return Error{ErrorCode::invalid_argument, "The asset store needs an open connection."};
    }
    if (auto migrated = db::migrate(*connection, module, detail::schema_of(connection->backend())); !migrated) {
        return migrated.error();
    }
    auto log = db::ChangeLog::open(*connection, origin);
    if (!log) {
        return log.error();
    }
    auto changes = std::make_unique<db::ChangeLog>(std::move(log).value());
    return std::unique_ptr<AssetStore>(new AssetStore(std::move(connection), std::move(changes)));
}

/// Keeps the connection and the change log, and makes the empty state.
AssetStore::AssetStore(std::unique_ptr<db::Connection> db, std::unique_ptr<db::ChangeLog> changes)
    : db_(std::move(db)), changes_(std::move(changes)), state_(std::make_unique<State>()) {}

/// The statements go before the connection, because of the member order.
AssetStore::~AssetStore() = default;

/// Records a change of the module "assets".
Result<void> AssetStore::changed(std::string_view entity, std::int64_t id, db::ChangeType type) {
    return changes_->record(module, entity, id, type);
}

/// Clears the resolve views. The next resolve reads them again.
void AssetStore::reload_mounts() noexcept {
    state_->views.clear();
}

// Hosts

/// Finds the host by UUID: updates the name and role when they differ, or inserts a new row.
Result<HostId> AssetStore::register_host(const Host& host) {
    if (!is_valid_uuid(host.uuid)) {
        return Error{ErrorCode::invalid_argument, "The host UUID is not correct."};
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto existing = find_host_by_uuid(host.uuid);
    if (!existing) {
        return existing.error();
    }
    HostId id = 0;
    if (existing.value()) {
        id = existing.value()->id;
        if (existing.value()->name != host.name || existing.value()->role != host.role) {
            if (auto ran =
                    db_->run("UPDATE asset_host SET name = ?, host_role = ? WHERE id = ?", {host.name, host.role, id});
                !ran) {
                return ran.error();
            }
            if (auto logged = changed("host", id, db::ChangeType::update); !logged) {
                return logged.error();
            }
        }
    } else {
        if (auto ran = db_->run("INSERT INTO asset_host (uuid, name, host_role, last_seen_ms) VALUES (?, ?, ?, ?)",
                                {host.uuid, host.name, host.role, std::int64_t{host.last_seen_ms}});
            !ran) {
            return ran.error();
        }
        id = db_->last_insert_id();
        if (auto logged = changed("host", id, db::ChangeType::insert); !logged) {
            return logged.error();
        }
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Selects the host row with the ID.
Result<std::optional<Host>> AssetStore::find_host(HostId id) {
    return read_first<Host>(*db_, select(host_columns, "asset_host", "WHERE id = ?"), {id}, read_host);
}

/// Selects the host row with the UUID.
Result<std::optional<Host>> AssetStore::find_host_by_uuid(std::string_view uuid) {
    return read_first<Host>(*db_, select(host_columns, "asset_host", "WHERE uuid = ?"), {std::string(uuid)}, read_host);
}

/// Selects all host rows.
Result<std::vector<Host>> AssetStore::hosts() {
    return read_all<Host>(*db_, select(host_columns, "asset_host", "ORDER BY name, id"), {}, read_host);
}

/// Removes the mounts, clears the owner of storages and removes the host, in one transaction.
Result<void> AssetStore::remove_host(HostId id) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto owned = db_->query("SELECT id FROM asset_storage WHERE owner_host_id = ?", {id});
    if (!owned) {
        return owned.error();
    }
    for (const char* sql : {"DELETE FROM asset_mount WHERE host_id = ?",
                            "UPDATE asset_storage SET owner_host_id = NULL WHERE owner_host_id = ?"}) {
        if (auto ran = db_->run(sql, {id}); !ran) {
            return ran.error();
        }
    }
    if (auto removed = run_one(*db_, "DELETE FROM asset_host WHERE id = ?", {id}, "The host does not exist.");
        !removed) {
        return removed;
    }
    for (const auto& row : owned.value().rows) {
        if (auto logged = changed("storage", as_int(row[0]), db::ChangeType::update); !logged) {
            return logged;
        }
    }
    if (auto logged = changed("mount", id, db::ChangeType::remove); !logged) {
        return logged;
    }
    if (auto logged = changed("host", id, db::ChangeType::remove); !logged) {
        return logged;
    }
    reload_mounts();
    return batch.value().commit();
}

// Storages

/// Checks the fields, makes a UUID when it is empty, and inserts the row.
Result<StorageId> AssetStore::add_storage(const Storage& storage) {
    if (auto checked = check_storage(storage); !checked) {
        return checked.error();
    }
    const std::string uuid = storage.uuid.empty() ? make_uuid() : storage.uuid;
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran =
            db_->run("INSERT INTO asset_storage (uuid, name, kind, purposes, priority, is_read_only, owner_host_id, "
                     "quota_bytes) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                     {uuid, storage.name, enum_value(storage.kind), std::int64_t{storage.purposes},
                      std::int64_t{storage.priority}, flag(storage.read_only), owner_value(storage),
                      std::int64_t{storage.quota_bytes}});
        !ran) {
        return ran.error();
    }
    const StorageId id = db_->last_insert_id();
    if (auto logged = changed("storage", id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    reload_mounts();
    return id;
}

/// Updates all the columns except the UUID.
Result<void> AssetStore::update_storage(const Storage& storage) {
    if (auto checked = check_storage(storage); !checked) {
        return checked;
    }
    if ((storage.purposes & purpose_cache) != 0U) {
        auto member = volume_of(storage.id);
        if (!member) {
            return member.error();
        }
        if (member.value()) {
            return Error{ErrorCode::invalid_argument, "A member of a volume cannot be a cache storage."};
        }
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = run_one(*db_,
                           "UPDATE asset_storage SET name = ?, kind = ?, purposes = ?, priority = ?, is_read_only = ?, "
                           "owner_host_id = ?, quota_bytes = ? WHERE id = ?",
                           {storage.name, enum_value(storage.kind), std::int64_t{storage.purposes},
                            std::int64_t{storage.priority}, flag(storage.read_only), owner_value(storage),
                            std::int64_t{storage.quota_bytes}, std::int64_t{storage.id}},
                           "The storage does not exist.");
        !ran) {
        return ran;
    }
    if (auto logged = changed("storage", storage.id, db::ChangeType::update); !logged) {
        return logged;
    }
    reload_mounts();
    return batch.value().commit();
}

/// Refuses a storage with replicas, then removes its mounts and its row.
Result<void> AssetStore::remove_storage(StorageId id) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto count = replica_count(id);
    if (!count) {
        return count.error();
    }
    if (count.value() > 0) {
        return Error{ErrorCode::conflict,
                     "The storage has " + std::to_string(count.value()) + " replicas. Remove or move them first."};
    }
    auto hosts_of = db_->query("SELECT host_id FROM asset_mount WHERE storage_id = ?", {id});
    if (!hosts_of) {
        return hosts_of.error();
    }
    if (auto ran = db_->run("DELETE FROM asset_mount WHERE storage_id = ?", {id}); !ran) {
        return ran.error();
    }
    if (auto ran = db_->run("DELETE FROM asset_volume_member WHERE storage_id = ?", {id}); !ran) {
        return ran.error();
    }
    if (auto ran = db_->run("DELETE FROM asset_object_store WHERE storage_id = ?", {id}); !ran) {
        return ran.error();
    }
    if (auto removed = run_one(*db_, "DELETE FROM asset_storage WHERE id = ?", {id}, "The storage does not exist.");
        !removed) {
        return removed;
    }
    for (const auto& row : hosts_of.value().rows) {
        if (auto logged = changed("mount", as_int(row[0]), db::ChangeType::update); !logged) {
            return logged;
        }
    }
    if (auto logged = changed("storage", id, db::ChangeType::remove); !logged) {
        return logged;
    }
    reload_mounts();
    return batch.value().commit();
}

/// Selects the storage row with the ID.
Result<std::optional<Storage>> AssetStore::find_storage(StorageId id) {
    return read_first<Storage>(*db_, select(storage_columns, "asset_storage", "WHERE id = ?"), {id}, read_storage);
}

/// Selects the storage row with the UUID.
Result<std::optional<Storage>> AssetStore::find_storage_by_uuid(std::string_view uuid) {
    return read_first<Storage>(*db_, select(storage_columns, "asset_storage", "WHERE uuid = ?"), {std::string(uuid)},
                               read_storage);
}

/// Selects all storage rows.
Result<std::vector<Storage>> AssetStore::storages() {
    return read_all<Storage>(*db_, select(storage_columns, "asset_storage", "ORDER BY priority, id"), {}, read_storage);
}

/// Checks the storage and the fields, then replaces the row of the location in one transaction.
Result<void> AssetStore::set_object_store(const ObjectStore& location) {
    auto storage = find_storage(location.storage);
    if (!storage) {
        return storage.error();
    }
    if (!storage.value() || storage.value()->kind != StorageKind::object) {
        return Error{ErrorCode::invalid_argument, "The storage does not exist or is not of kind object."};
    }
    if (!location.endpoint.starts_with("http://") && !location.endpoint.starts_with("https://")) {
        return Error{ErrorCode::invalid_argument, "The endpoint of an object storage must be an http or https URL."};
    }
    if (location.bucket.empty() || location.region.empty()) {
        return Error{ErrorCode::invalid_argument, "An object storage needs a bucket and a region."};
    }
    if (!location.prefix.empty() && (location.prefix.back() != '/' || location.prefix.front() == '/')) {
        return Error{ErrorCode::invalid_argument,
                     "The key prefix of an object storage must be empty, or end with \"/\" and not start with it."};
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = db_->run("DELETE FROM asset_object_store WHERE storage_id = ?", {location.storage}); !ran) {
        return ran.error();
    }
    if (auto ran = db_->run("INSERT INTO asset_object_store (storage_id, endpoint, region, bucket, key_prefix, "
                            "path_style, storage_class, encryption, checksums, conditional_writes) "
                            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                            {location.storage, location.endpoint, location.region, location.bucket, location.prefix,
                             flag(location.path_style), location.storage_class, location.encryption,
                             flag(location.checksums), flag(location.conditional_writes)});
        !ran) {
        return ran.error();
    }
    if (auto logged = changed("object_store", location.storage, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Reads the row of the location.
Result<std::optional<ObjectStore>> AssetStore::find_object_store(StorageId storage) {
    return read_first<ObjectStore>(
        *db_,
        "SELECT storage_id, endpoint, region, bucket, key_prefix, path_style, storage_class, encryption, checksums, "
        "conditional_writes FROM asset_object_store WHERE storage_id = ?",
        {storage}, [](const std::vector<Value>& row) {
            ObjectStore location;
            location.storage = as_int(row[0]);
            location.endpoint = as_text(row[1]);
            location.region = as_text(row[2]);
            location.bucket = as_text(row[3]);
            location.prefix = as_text(row[4]);
            location.path_style = as_int(row[5]) != 0;
            location.storage_class = as_text(row[6]);
            location.encryption = as_text(row[7]);
            location.checksums = as_int(row[8]) != 0;
            location.conditional_writes = as_int(row[9]) != 0;
            return location;
        });
}

// Mounts

/// Updates the row of the host and storage, or inserts it. A new root makes the state unknown.
Result<void> AssetStore::set_mount(const Mount& mount) {
    if (mount.root.empty()) {
        return Error{ErrorCode::invalid_argument, "The root of a mount is empty."};
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto existing =
        read_first<Mount>(*db_, select(mount_columns, "asset_mount", "WHERE host_id = ? AND storage_id = ?"),
                          {mount.host, mount.storage}, read_mount);
    if (!existing) {
        return existing.error();
    }
    if (existing.value()) {
        const bool same_root = existing.value()->root == mount.root;
        const MountState state = same_root ? existing.value()->state : MountState::unknown;
        const std::int64_t checked = same_root ? existing.value()->checked_ms : 0;
        if (auto ran =
                db_->run("UPDATE asset_mount SET root_path = ?, enabled = ?, state = ?, checked_ms = ? "
                         "WHERE host_id = ? AND storage_id = ?",
                         {mount.root, flag(mount.enabled), enum_value(state), checked, mount.host, mount.storage});
            !ran) {
            return ran.error();
        }
    } else {
        if (auto ran = db_->run("INSERT INTO asset_mount (host_id, storage_id, root_path, enabled, state, checked_ms) "
                                "VALUES (?, ?, ?, ?, ?, ?)",
                                {mount.host, mount.storage, mount.root, flag(mount.enabled),
                                 enum_value(MountState::unknown), std::int64_t{0}});
            !ran) {
            return ran.error();
        }
    }
    if (auto logged = changed("mount", mount.host, existing.value() ? db::ChangeType::update : db::ChangeType::insert);
        !logged) {
        return logged;
    }
    reload_mounts();
    return batch.value().commit();
}

/// Deletes the row of the host and storage.
Result<void> AssetStore::remove_mount(HostId host, StorageId storage) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto removed = run_one(*db_, "DELETE FROM asset_mount WHERE host_id = ? AND storage_id = ?", {host, storage},
                               "The mount does not exist.");
        !removed) {
        return removed;
    }
    if (auto logged = changed("mount", host, db::ChangeType::remove); !logged) {
        return logged;
    }
    reload_mounts();
    return batch.value().commit();
}

/// Selects the mount rows of a host.
Result<std::vector<Mount>> AssetStore::mounts(HostId host) {
    return read_all<Mount>(*db_, select(mount_columns, "asset_mount", "WHERE host_id = ? ORDER BY storage_id"), {host},
                           read_mount);
}

/// Selects the mount rows of a storage.
Result<std::vector<Mount>> AssetStore::storage_mounts(StorageId storage) {
    return read_all<Mount>(*db_, select(mount_columns, "asset_mount", "WHERE storage_id = ? ORDER BY host_id"),
                           {storage}, read_mount);
}

/// Reads the marker of each enabled mount, then writes the states, the check time and the last
/// seen time of the host in one transaction.
Result<std::vector<MountCheck>> AssetStore::check_mounts(HostId host) {
    auto rows = db_->query(
        "SELECT m.storage_id, m.root_path, m.state, s.uuid FROM asset_mount m "
        "JOIN asset_storage s ON s.id = m.storage_id WHERE m.host_id = ? AND m.enabled = 1 AND s.kind <> 4 "
        "ORDER BY m.storage_id",
        {host});
    if (!rows) {
        return rows.error();
    }
    std::vector<MountCheck> checks;
    for (const auto& row : rows.value().rows) {
        MountCheck check;
        check.storage = as_int(row[0]);
        const std::string root = as_text(row[1]);
        const auto old_state = static_cast<MountState>(as_int(row[2]));
        const std::string uuid = as_text(row[3]);
        auto marker = read_marker(path_from_utf8(root));
        if (!marker) {
            check.state = MountState::offline;
            check.message = marker.error().message;
        } else if (marker.value().storage_uuid != uuid) {
            check.state = MountState::mismatch;
            check.message = "The root \"" + root + "\" has the marker of the storage " + marker.value().storage_uuid +
                            ", not " + uuid + ".";
        } else {
            check.state = MountState::online;
        }
        (void)old_state;
        checks.push_back(std::move(check));
    }
    if (auto recorded = record_mount_checks(host, checks); !recorded) {
        return recorded.error();
    }
    return checks;
}

/// Compares the states with the stored ones, then writes the states, the check time and the last
/// seen time of the host in one transaction.
Result<void> AssetStore::record_mount_checks(HostId host, std::span<const MountCheck> checks) {
    auto old_rows = db_->query("SELECT storage_id, state FROM asset_mount WHERE host_id = ?", {host});
    if (!old_rows) {
        return old_rows.error();
    }
    bool any_changed = false;
    for (const auto& check : checks) {
        bool found = false;
        for (const auto& row : old_rows.value().rows) {
            if (as_int(row[0]) == check.storage) {
                found = true;
                any_changed = any_changed || static_cast<MountState>(as_int(row[1])) != check.state;
            }
        }
        if (!found) {
            return Error{ErrorCode::not_found,
                         "The host has no mount of the storage " + std::to_string(check.storage) + "."};
        }
    }
    const std::int64_t now = now_ms();
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    for (const auto& check : checks) {
        if (auto ran = db_->run("UPDATE asset_mount SET state = ?, checked_ms = ? WHERE host_id = ? AND storage_id = ?",
                                {enum_value(check.state), now, host, check.storage});
            !ran) {
            return ran.error();
        }
    }
    if (auto seen = run_one(*db_, "UPDATE asset_host SET last_seen_ms = ? WHERE id = ?", {now, host},
                            "The host does not exist.");
        !seen) {
        return seen.error();
    }
    if (any_changed) {
        if (auto logged = changed("mount", host, db::ChangeType::update); !logged) {
            return logged.error();
        }
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    reload_mounts();
    return {};
}

/// Finds the storage, then writes its marker.
Result<void> AssetStore::prepare_root(StorageId storage, const std::filesystem::path& root) {
    auto found = find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    auto volume = volume_uuid_of(storage);
    if (!volume) {
        return volume.error();
    }
    return write_marker(root, found.value()->uuid, found.value()->name, volume.value());
}

/// Gives the UUID of the volume of the storage, or an empty text.
Result<std::string> AssetStore::volume_uuid_of(StorageId storage) {
    auto rows = db_->query(
        "SELECT v.uuid FROM asset_volume_member m JOIN asset_volume v ON v.id = m.volume_id "
        "WHERE m.storage_id = ?",
        {storage});
    if (!rows) {
        return rows.error();
    }
    return rows.value().rows.empty() ? std::string{} : as_text(rows.value().rows.front().at(0));
}

// Assets

/// Checks the fields, fills the UUID and times, and inserts the row.
Result<AssetId> AssetStore::add_asset(const Asset& asset) {
    if (!valid(asset.kind) || !valid(asset.state)) {
        return Error{ErrorCode::invalid_argument, "The asset kind or state is not correct."};
    }
    if (!asset.uuid.empty() && !is_valid_uuid(asset.uuid)) {
        return Error{ErrorCode::invalid_argument, "The asset UUID is not correct."};
    }
    const std::string uuid = asset.uuid.empty() ? make_uuid() : asset.uuid;
    const std::int64_t now = now_ms();
    const std::int64_t created = asset.created_ms == 0 ? now : asset.created_ms;
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran =
            db_->run("INSERT INTO asset (uuid, kind, title, state, created_ms, updated_ms) VALUES (?, ?, ?, ?, ?, ?)",
                     {uuid, enum_value(asset.kind), asset.title, enum_value(asset.state), created, now});
        !ran) {
        return ran.error();
    }
    const AssetId id = db_->last_insert_id();
    if (auto logged = changed("asset", id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Updates the kind, title, state and time.
Result<void> AssetStore::update_asset(const Asset& asset) {
    if (!valid(asset.kind) || !valid(asset.state)) {
        return Error{ErrorCode::invalid_argument, "The asset kind or state is not correct."};
    }
    return logged_update("UPDATE asset SET kind = ?, title = ?, state = ?, updated_ms = ? WHERE id = ?",
                         {enum_value(asset.kind), asset.title, enum_value(asset.state), now_ms(), asset.id},
                         "The asset does not exist.", "asset", asset.id, db::ChangeType::update);
}

/// Deletes the row. The foreign keys remove its files and their replicas.
Result<void> AssetStore::remove_asset(AssetId id) {
    return logged_update("DELETE FROM asset WHERE id = ?", {id}, "The asset does not exist.", "asset", id,
                         db::ChangeType::remove);
}

/// Selects the asset row with the ID.
Result<std::optional<Asset>> AssetStore::find_asset(AssetId id) {
    return read_first<Asset>(*db_, select(asset_columns, "asset", "WHERE id = ?"), {id}, read_asset);
}

/// Selects the asset row with the UUID.
Result<std::optional<Asset>> AssetStore::find_asset_by_uuid(std::string_view uuid) {
    return read_first<Asset>(*db_, select(asset_columns, "asset", "WHERE uuid = ?"), {std::string(uuid)}, read_asset);
}

/// Counts the asset rows.
Result<std::int64_t> AssetStore::asset_count() {
    auto rows = db_->query("SELECT COUNT(*) FROM asset");
    if (!rows) {
        return rows.error();
    }
    return as_int(rows.value().rows.at(0).at(0));
}

/// Changes the text to a LIKE pattern with "!" as the escape character: "%word%".
std::string like_pattern(std::string_view word) {
    std::string out = "%";
    for (const char c : word) {
        if (c == '%' || c == '_' || c == '!' || c == '[') {
            out += '!';
        }
        out += c;
    }
    out += '%';
    return out;
}

/// Builds the WHERE clause from the filters, with one LOWER(title) LIKE for each word, and reads
/// one page. LOWER() changes ASCII letters on all back ends; other letters depend on the back end.
Result<std::vector<Asset>> AssetStore::find_assets(const AssetQuery& query) {
    if (query.limit < 1 || query.limit > 500) {
        return Error{ErrorCode::invalid_argument, "The page size must be from 1 to 500."};
    }
    std::string sql = select(asset_columns, "asset", "WHERE id > ?");
    std::vector<Value> values{std::int64_t{query.after}};
    if (query.kind) {
        sql += " AND kind = ?";
        values.emplace_back(enum_value(*query.kind));
    }
    if (query.state) {
        sql += " AND state = ?";
        values.emplace_back(enum_value(*query.state));
    }
    if (query.on_storage) {
        sql +=
            " AND EXISTS (SELECT 1 FROM asset_file f JOIN asset_replica r ON r.file_id = f.id "
            "WHERE f.asset_id = asset.id AND r.storage_id = ?)";
        values.emplace_back(std::int64_t{*query.on_storage});
    }
    std::size_t start = 0;
    const std::string_view text = query.text;
    while (start < text.size()) {
        std::size_t end = text.find(' ', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        if (end > start) {
            std::string word(text.substr(start, end - start));
            for (char& c : word) {
                if (c >= 'A' && c <= 'Z') {
                    c = static_cast<char>(c - 'A' + 'a');
                }
            }
            sql += " AND LOWER(title) LIKE ? ESCAPE '!'";
            values.emplace_back(like_pattern(word));
        }
        start = end + 1;
    }
    sql += " ORDER BY id";
    // The page size is a checked integer, so it is safe in the text. FETCH FIRST is standard SQL;
    // MySQL and SQL Server need their own forms.
    const std::string n = std::to_string(query.limit);
    switch (db_->backend()) {
        case db::Backend::mysql:
        case db::Backend::sqlite:
        case db::Backend::postgresql: sql += " LIMIT " + n; break;
        case db::Backend::sqlserver: sql += " OFFSET 0 ROWS FETCH NEXT " + n + " ROWS ONLY"; break;
        case db::Backend::firebird: sql += " ROWS " + n; break;
    }
    auto statement = db_->prepare(sql);
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    if (auto bound = s.bind_all(values); !bound) {
        return bound.error();
    }
    std::vector<Asset> out;
    const int columns = s.column_count();
    std::vector<Value> row(static_cast<std::size_t>(columns));
    while (true) {
        auto stepped = s.step();
        if (!stepped) {
            return stepped.error();
        }
        if (!stepped.value()) {
            break;
        }
        for (int i = 0; i < columns; ++i) {
            row[static_cast<std::size_t>(i)] = s.column(i);
        }
        out.push_back(read_asset(row));
    }
    return out;
}

// Files

/// Checks the fields and inserts the row. The change is an update of the asset.
Result<FileId> AssetStore::add_file(const AssetFile& file) {
    if (!valid(file.role)) {
        return Error{ErrorCode::invalid_argument, "The file role is not correct."};
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = db_->run(
            "INSERT INTO asset_file (asset_id, file_role, name, media_type, file_size, content_hash, duration_ms, "
            "is_bundle) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
            {file.asset, enum_value(file.role), file.name, file.media_type, file.size, file.content_hash,
             file.duration_ms, flag(file.is_bundle)});
        !ran) {
        return ran.error();
    }
    const FileId id = db_->last_insert_id();
    if (auto logged = changed("asset", file.asset, db::ChangeType::update); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Updates all the columns except the asset. The change is an update of the asset.
Result<void> AssetStore::update_file(const AssetFile& file) {
    if (!valid(file.role)) {
        return Error{ErrorCode::invalid_argument, "The file role is not correct."};
    }
    auto found = find_file(file.id);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The file does not exist."};
    }
    return logged_update(
        "UPDATE asset_file SET file_role = ?, name = ?, media_type = ?, file_size = ?, content_hash = ?, "
        "duration_ms = ?, is_bundle = ? WHERE id = ?",
        {enum_value(file.role), file.name, file.media_type, file.size, file.content_hash, file.duration_ms,
         flag(file.is_bundle), file.id},
        "The file does not exist.", "asset", found.value()->asset, db::ChangeType::update);
}

/// Deletes the row. The foreign key removes its replicas.
Result<void> AssetStore::remove_file(FileId id) {
    auto found = find_file(id);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The file does not exist."};
    }
    return logged_update("DELETE FROM asset_file WHERE id = ?", {id}, "The file does not exist.", "asset",
                         found.value()->asset, db::ChangeType::update);
}

/// Selects the file row with the ID.
Result<std::optional<AssetFile>> AssetStore::find_file(FileId id) {
    return read_first<AssetFile>(*db_, select(file_columns, "asset_file", "WHERE id = ?"), {id}, read_file);
}

/// Selects the file row with the asset, role and name.
Result<std::optional<AssetFile>> AssetStore::find_file(AssetId asset, FileRole role, std::string_view name) {
    return read_first<AssetFile>(
        *db_, select(file_columns, "asset_file", "WHERE asset_id = ? AND file_role = ? AND name = ?"),
        {asset, enum_value(role), std::string(name)}, read_file);
}

/// Selects the file rows of an asset.
Result<std::vector<AssetFile>> AssetStore::files(AssetId asset) {
    return read_all<AssetFile>(*db_, select(file_columns, "asset_file", "WHERE asset_id = ? ORDER BY file_role, name"),
                               {asset}, read_file);
}

// Replicas

/// Makes the path normal, checks the state and inserts the row.
Result<ReplicaId> AssetStore::add_replica(const Replica& replica) {
    if (!valid(replica.state)) {
        return Error{ErrorCode::invalid_argument, "The replica state is not correct."};
    }
    auto path = normalize_rel_path(replica.rel_path);
    if (!path) {
        return path.error();
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = db_->run(
            "INSERT INTO asset_replica (file_id, storage_id, rel_path, file_size, file_mtime, state, verified_ms, "
            "last_used_ms, pinned_until_ms) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
            {replica.file, replica.storage, path.value(), replica.size, replica.mtime, enum_value(replica.state),
             replica.verified_ms, replica.last_used_ms, replica.pinned_until_ms});
        !ran) {
        return ran.error();
    }
    const ReplicaId id = db_->last_insert_id();
    if (auto logged = changed("replica", id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Updates the state and the values that are given.
Result<void> AssetStore::set_replica_state(ReplicaId id, ReplicaState state, std::optional<std::int64_t> size,
                                           std::optional<std::int64_t> mtime, std::optional<std::int64_t> verified_ms) {
    if (!valid(state)) {
        return Error{ErrorCode::invalid_argument, "The replica state is not correct."};
    }
    // COALESCE keeps the old value for NULL, so that one statement serves all the cases.
    auto optional = [](const std::optional<std::int64_t>& v) -> Value { return v ? Value{*v} : Value{nullptr}; };
    return logged_update(
        "UPDATE asset_replica SET state = ?, file_size = COALESCE(?, file_size), file_mtime = COALESCE(?, file_mtime), "
        "verified_ms = COALESCE(?, verified_ms) WHERE id = ?",
        {enum_value(state), optional(size), optional(mtime), optional(verified_ms), id}, "The replica does not exist.",
        "replica", id, db::ChangeType::update);
}

/// Makes the path normal and updates it.
Result<void> AssetStore::move_replica(ReplicaId id, std::string_view rel_path) {
    auto path = normalize_rel_path(rel_path);
    if (!path) {
        return path.error();
    }
    return logged_update("UPDATE asset_replica SET rel_path = ? WHERE id = ?", {path.value(), id},
                         "The replica does not exist.", "replica", id, db::ChangeType::update);
}

/// Updates the last use without a change log entry.
Result<void> AssetStore::touch_replica(ReplicaId id, std::int64_t used_ms) {
    return run_one(*db_, "UPDATE asset_replica SET last_used_ms = ? WHERE id = ?", {used_ms, id},
                   "The replica does not exist.");
}

/// Updates the pin without a change log entry.
Result<void> AssetStore::pin_replica(ReplicaId id, std::int64_t until_ms) {
    return run_one(*db_, "UPDATE asset_replica SET pinned_until_ms = ? WHERE id = ?", {until_ms, id},
                   "The replica does not exist.");
}

/// Deletes the row.
Result<void> AssetStore::remove_replica(ReplicaId id) {
    return logged_update("DELETE FROM asset_replica WHERE id = ?", {id}, "The replica does not exist.", "replica", id,
                         db::ChangeType::remove);
}

/// Selects the replica row with the ID.
Result<std::optional<Replica>> AssetStore::find_replica(ReplicaId id) {
    return read_first<Replica>(*db_, select(replica_columns, "asset_replica", "WHERE id = ?"), {id}, read_replica);
}

/// Makes the path normal and selects the row of the storage with the path.
Result<std::optional<Replica>> AssetStore::find_replica(StorageId storage, std::string_view rel_path) {
    auto path = normalize_rel_path(rel_path);
    if (!path) {
        return path.error();
    }
    return read_first<Replica>(*db_, select(replica_columns, "asset_replica", "WHERE storage_id = ? AND rel_path = ?"),
                               {storage, path.value()}, read_replica);
}

/// Selects the replica rows of a file.
Result<std::vector<Replica>> AssetStore::replicas(FileId file) {
    return read_all<Replica>(*db_, select(replica_columns, "asset_replica", "WHERE file_id = ? ORDER BY storage_id"),
                             {file}, read_replica);
}

/// Counts the replica rows of a storage.
Result<std::int64_t> AssetStore::replica_count(StorageId storage) {
    auto rows = db_->query("SELECT COUNT(*) FROM asset_replica WHERE storage_id = ?", {storage});
    if (!rows) {
        return rows.error();
    }
    return as_int(rows.value().rows.at(0).at(0));
}

// Tracks of the music library

/// Removes the old link and inserts the new one in one transaction.
Result<void> AssetStore::link_track(TrackId track, AssetId asset) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto found = find_asset(asset);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The asset does not exist."};
    }
    if (auto ran = db_->run("DELETE FROM track_asset WHERE track_id = ?", {track}); !ran) {
        return ran.error();
    }
    if (auto ran = db_->run("INSERT INTO track_asset (track_id, asset_id) VALUES (?, ?)", {track, asset}); !ran) {
        return ran.error();
    }
    if (auto logged = changed("track_asset", track, db::ChangeType::update); !logged) {
        return logged.error();
    }
    return batch.value().commit();
}

/// Deletes the link, and records a change only when a link was there.
Result<void> AssetStore::unlink_track(TrackId track) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto ran = db_->run("DELETE FROM track_asset WHERE track_id = ?", {track});
    if (!ran) {
        return ran.error();
    }
    if (ran.value() > 0) {
        if (auto logged = changed("track_asset", track, db::ChangeType::remove); !logged) {
            return logged.error();
        }
    }
    return batch.value().commit();
}

/// Selects the asset of the track.
Result<std::optional<AssetId>> AssetStore::track_asset(TrackId track) {
    return read_first<AssetId>(*db_, "SELECT asset_id FROM track_asset WHERE track_id = ?", {track},
                               [](const std::vector<Value>& row) { return as_int(row[0]); });
}

/// Selects the tracks of the asset.
Result<std::vector<TrackId>> AssetStore::asset_tracks(AssetId asset) {
    return read_all<TrackId>(*db_, "SELECT track_id FROM track_asset WHERE asset_id = ? ORDER BY track_id", {asset},
                             [](const std::vector<Value>& row) { return as_int(row[0]); });
}

/// Counts the links.
Result<std::int64_t> AssetStore::linked_track_count() {
    auto rows = db_->query("SELECT COUNT(*) FROM track_asset", {});
    if (!rows) {
        return rows.error();
    }
    return as_int(rows.value().rows.at(0).at(0));
}

// Volumes

namespace {

/// The columns of asset_volume, in the order of read_volume().
constexpr std::string_view volume_columns = "id, uuid, name, purposes, min_copies";

/// Reads a volume row.
Volume read_volume(const std::vector<Value>& row) {
    Volume v;
    v.id = as_int(row[0]);
    v.uuid = as_text(row[1]);
    v.name = as_text(row[2]);
    v.purposes = static_cast<std::uint32_t>(as_int(row[3]));
    v.min_copies = static_cast<int>(as_int(row[4]));
    return v;
}

/// Checks the fields of a volume that a program can set.
Result<void> check_volume_fields(const Volume& volume) {
    if (volume.name.empty() || volume.name.size() > 200) {
        return Error{ErrorCode::invalid_argument, "The name of a volume must have 1 to 200 characters."};
    }
    if (volume.min_copies < 0) {
        return Error{ErrorCode::invalid_argument, "min_copies must not be negative."};
    }
    if ((volume.purposes & ~all_purposes) != 0U || (volume.purposes & purpose_cache) != 0U) {
        return Error{ErrorCode::invalid_argument, "The purposes of a volume are not correct. A volume is not a cache."};
    }
    if (!volume.uuid.empty() && !is_valid_uuid(volume.uuid)) {
        return Error{ErrorCode::invalid_argument, "The volume UUID is not correct."};
    }
    return {};
}

/// Gives the normal form of a prefix: a relative path with "/" at its end.
Result<std::string> normal_prefix(std::string_view prefix) {
    while (!prefix.empty() && prefix.back() == '/') {
        prefix.remove_suffix(1);
    }
    auto normal = normalize_rel_path(prefix);
    if (prefix.empty() || !normal) {
        return Error{ErrorCode::invalid_argument, "The prefix \"" + std::string(prefix) + "\" is not a relative path."};
    }
    return normal.value() + "/";
}

}  // namespace

/// Checks the fields, fills the UUID and inserts the row.
Result<VolumeId> AssetStore::add_volume(const Volume& volume) {
    if (auto checked = check_volume_fields(volume); !checked) {
        return checked.error();
    }
    const std::string uuid = volume.uuid.empty() ? make_uuid() : volume.uuid;
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = db_->run("INSERT INTO asset_volume (uuid, name, purposes, min_copies) VALUES (?, ?, ?, ?)",
                            {uuid, volume.name, std::int64_t{volume.purposes}, std::int64_t{volume.min_copies}});
        !ran) {
        return ran.error();
    }
    const VolumeId id = db_->last_insert_id();
    if (auto logged = changed("volume", id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Updates the name, the purposes and min_copies.
Result<void> AssetStore::update_volume(const Volume& volume) {
    if (auto checked = check_volume_fields(volume); !checked) {
        return checked;
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = run_one(*db_, "UPDATE asset_volume SET name = ?, purposes = ?, min_copies = ? WHERE id = ?",
                           {volume.name, std::int64_t{volume.purposes}, std::int64_t{volume.min_copies}, volume.id},
                           "The volume does not exist.");
        !ran) {
        return ran;
    }
    if (auto logged = changed("volume", volume.id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Refuses a volume with members, then removes its prefixes and the row.
Result<void> AssetStore::remove_volume(VolumeId id) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto members = db_->query("SELECT COUNT(*) FROM asset_volume_member WHERE volume_id = ?", {id});
    if (!members) {
        return members.error();
    }
    if (as_int(members.value().rows.at(0).at(0)) > 0) {
        return Error{ErrorCode::conflict, "The volume has members. Remove them from the volume first."};
    }
    if (auto ran = db_->run("DELETE FROM asset_volume_prefix WHERE volume_id = ?", {id}); !ran) {
        return ran.error();
    }
    if (auto removed = run_one(*db_, "DELETE FROM asset_volume WHERE id = ?", {id}, "The volume does not exist.");
        !removed) {
        return removed;
    }
    if (auto logged = changed("volume", id, db::ChangeType::remove); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Selects the volume by ID.
Result<std::optional<Volume>> AssetStore::find_volume(VolumeId id) {
    return read_first<Volume>(*db_, select(volume_columns, "asset_volume", "WHERE id = ?"), {id}, read_volume);
}

/// Selects the volume by name.
Result<std::optional<Volume>> AssetStore::find_volume_by_name(std::string_view name) {
    return read_first<Volume>(*db_, select(volume_columns, "asset_volume", "WHERE name = ?"), {std::string(name)},
                              read_volume);
}

/// Selects all volumes.
Result<std::vector<Volume>> AssetStore::volumes() {
    return read_all<Volume>(*db_, select(volume_columns, "asset_volume", "ORDER BY id"), {}, read_volume);
}

/// Checks the storage and the volume, then replaces the member row.
Result<void> AssetStore::set_volume_member(StorageId storage, std::optional<VolumeId> volume) {
    auto found = find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    if (volume) {
        if ((found.value()->purposes & purpose_cache) != 0U) {
            return Error{ErrorCode::invalid_argument, "A cache storage cannot be a member of a volume."};
        }
        auto v = find_volume(*volume);
        if (!v) {
            return v.error();
        }
        if (!v.value()) {
            return Error{ErrorCode::not_found, "The volume does not exist."};
        }
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = db_->run("DELETE FROM asset_volume_member WHERE storage_id = ?", {storage}); !ran) {
        return ran.error();
    }
    if (volume) {
        if (auto ran =
                db_->run("INSERT INTO asset_volume_member (storage_id, volume_id) VALUES (?, ?)", {storage, *volume});
            !ran) {
            return ran.error();
        }
    }
    if (auto logged = changed("storage", storage, db::ChangeType::update); !logged) {
        return logged;
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed;
    }
    reload_mounts();
    return {};
}

/// Selects the volume of the storage.
Result<std::optional<VolumeId>> AssetStore::volume_of(StorageId storage) {
    return read_first<VolumeId>(*db_, "SELECT volume_id FROM asset_volume_member WHERE storage_id = ?", {storage},
                                [](const std::vector<Value>& row) { return as_int(row[0]); });
}

/// Selects the storages of the member rows.
Result<std::vector<Storage>> AssetStore::volume_members(VolumeId volume) {
    return read_all<Storage>(
        *db_,
        select(storage_columns, "asset_storage",
               "WHERE id IN (SELECT storage_id FROM asset_volume_member WHERE volume_id = ?) ORDER BY priority, id"),
        {volume}, read_storage);
}

/// Checks the prefix against the prefixes of the other channels, then replaces the row.
Result<void> AssetStore::set_volume_prefix(VolumeId volume, std::string_view channel, std::string_view prefix) {
    if (channel.size() > 200) {
        return Error{ErrorCode::invalid_argument, "The key of a channel must have at most 200 characters."};
    }
    auto normal = normal_prefix(prefix);
    if (!normal) {
        return normal.error();
    }
    auto v = find_volume(volume);
    if (!v) {
        return v.error();
    }
    if (!v.value()) {
        return Error{ErrorCode::not_found, "The volume does not exist."};
    }
    auto existing = volume_prefixes(volume);
    if (!existing) {
        return existing.error();
    }
    for (const auto& p : existing.value()) {
        if (p.channel == channel) {
            continue;
        }
        if (p.prefix.starts_with(normal.value()) || normal.value().starts_with(p.prefix)) {
            return Error{ErrorCode::conflict, "The prefix \"" + normal.value() + "\" overlaps the prefix \"" +
                                                  p.prefix + "\" of the channel \"" + p.channel + "\"."};
        }
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = db_->run("DELETE FROM asset_volume_prefix WHERE volume_id = ? AND channel = ?",
                            {volume, std::string(channel)});
        !ran) {
        return ran.error();
    }
    if (auto ran = db_->run("INSERT INTO asset_volume_prefix (volume_id, channel, prefix) VALUES (?, ?, ?)",
                            {volume, std::string(channel), normal.value()});
        !ran) {
        return ran.error();
    }
    if (auto logged = changed("volume", volume, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Deletes the row of the channel.
Result<void> AssetStore::remove_volume_prefix(VolumeId volume, std::string_view channel) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto ran =
        db_->run("DELETE FROM asset_volume_prefix WHERE volume_id = ? AND channel = ?", {volume, std::string(channel)});
    if (!ran) {
        return ran.error();
    }
    if (ran.value() > 0) {
        if (auto logged = changed("volume", volume, db::ChangeType::update); !logged) {
            return logged;
        }
    }
    return batch.value().commit();
}

/// Selects the prefixes of the volume.
Result<std::vector<VolumePrefix>> AssetStore::volume_prefixes(VolumeId volume) {
    return read_all<VolumePrefix>(*db_,
                                  "SELECT volume_id, channel, prefix FROM asset_volume_prefix WHERE volume_id = ? "
                                  "ORDER BY prefix",
                                  {volume}, [](const std::vector<Value>& row) {
                                      return VolumePrefix{as_int(row[0]), as_text(row[1]), as_text(row[2])};
                                  });
}

/// Finds the prefix that the path is below.
Result<std::optional<std::string>> AssetStore::channel_of(VolumeId volume, std::string_view rel_path) {
    auto prefixes = volume_prefixes(volume);
    if (!prefixes) {
        return prefixes.error();
    }
    for (const auto& p : prefixes.value()) {
        if (rel_path.starts_with(p.prefix)) {
            return std::optional<std::string>{p.channel};
        }
    }
    return std::optional<std::string>{};
}

/// Selects the prefix of the channel.
Result<std::optional<std::string>> AssetStore::prefix_of(VolumeId volume, std::string_view channel) {
    return read_first<std::string>(*db_, "SELECT prefix FROM asset_volume_prefix WHERE volume_id = ? AND channel = ?",
                                   {volume, std::string(channel)},
                                   [](const std::vector<Value>& row) { return as_text(row[0]); });
}

// Resolve

/// Gives the resolve view of a host: its enabled mounts, with the rank of each storage. The view
/// is read once and kept until a change of a mount or a storage, or reload_mounts().
Result<const AssetStore::HostView*> AssetStore::view_of(HostId host) {
    if (auto it = state_->views.find(host); it != state_->views.end()) {
        return &it->second;
    }
    auto rows = db_->query(
        "SELECT m.storage_id, m.root_path, m.state, s.kind, s.purposes, s.priority, s.owner_host_id, vm.volume_id "
        "FROM asset_mount m JOIN asset_storage s ON s.id = m.storage_id "
        "LEFT JOIN asset_volume_member vm ON vm.storage_id = m.storage_id "
        "WHERE m.host_id = ? AND m.enabled = 1 AND s.kind <> 4",
        {host});
    if (!rows) {
        return rows.error();
    }
    HostView view;
    for (const auto& row : rows.value().rows) {
        const StorageId storage = as_int(row[0]);
        const auto kind = static_cast<StorageKind>(as_int(row[3]));
        const bool owned = !std::holds_alternative<std::nullptr_t>(row[6]) && as_int(row[6]) == host &&
                           (kind == StorageKind::local || kind == StorageKind::removable);
        const bool cache = (static_cast<std::uint32_t>(as_int(row[4])) & purpose_cache) != 0;
        view[storage] = StorageView{as_text(row[1]),
                                    static_cast<MountState>(as_int(row[2])),
                                    {owned ? 0 : 1, cache ? 0 : 1, static_cast<int>(as_int(row[5])), storage},
                                    as_int(row[7])};
    }
    auto [it, inserted] = state_->views.emplace(host, std::move(view));
    return &it->second;
}

/// Reads the replicas of the file with a kept statement, keeps those on usable mounts of the host,
/// and picks the best.
Result<Resolved> AssetStore::resolve(FileId file, HostId host, const ResolveOptions& options) {
    auto view = view_of(host);
    if (!view) {
        return view.error();
    }
    if (!state_->replicas_of_file) {
        auto prepared = db_->prepare("SELECT id, storage_id, rel_path, state FROM asset_replica WHERE file_id = ?");
        if (!prepared) {
            return prepared.error();
        }
        state_->replicas_of_file = std::move(prepared).value();
    }
    db::Statement& s = *state_->replicas_of_file;
    std::vector<Candidate> candidates;
    {
        if (auto bound = s.bind(1, Value{file}); !bound) {
            return bound.error();
        }
        while (true) {
            auto row = s.step();
            if (!row) {
                (void)s.reset();
                return row.error();
            }
            if (!row.value()) {
                break;
            }
            if (!readable(static_cast<ReplicaState>(s.column_int(3)))) {
                continue;
            }
            const StorageId storage = s.column_int(1);
            const auto it = view.value()->find(storage);
            if (it == view.value()->end()) {
                continue;
            }
            const MountState state = it->second.state;
            if (state != MountState::online && !(options.allow_unknown && state == MountState::unknown)) {
                continue;
            }
            if (options.volume && it->second.volume != *options.volume) {
                continue;
            }
            candidates.push_back(Candidate{s.column_int(0), storage, s.column_text(2), &it->second});
        }
        if (auto reset = s.reset(); !reset) {
            return reset.error();
        }
    }
    if (auto best = pick(candidates, options)) {
        return std::move(*best);
    }
    return Error{ErrorCode::not_found, "No replica of the file " + std::to_string(file) + " is readable on the host " +
                                           std::to_string(host) + "."};
}

/// Reads the replicas of the file, keeps those on usable mounts of the host, and sorts them by rank.
Result<std::vector<Resolved>> AssetStore::resolve_all(FileId file, HostId host, const ResolveOptions& options) {
    auto view = view_of(host);
    if (!view) {
        return view.error();
    }
    auto rows = db_->query("SELECT id, storage_id, rel_path, state FROM asset_replica WHERE file_id = ?", {file});
    if (!rows) {
        return rows.error();
    }
    std::vector<Candidate> candidates;
    for (const auto& row : rows.value().rows) {
        if (!readable(static_cast<ReplicaState>(as_int(row[3])))) {
            continue;
        }
        const StorageId storage = as_int(row[1]);
        const auto it = view.value()->find(storage);
        if (it == view.value()->end()) {
            continue;
        }
        const MountState state = it->second.state;
        if (state != MountState::online && !(options.allow_unknown && state == MountState::unknown)) {
            continue;
        }
        if (options.volume && it->second.volume != *options.volume) {
            continue;
        }
        candidates.push_back(Candidate{as_int(row[0]), storage, as_text(row[2]), &it->second});
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.view->rank < b.view->rank; });
    std::vector<Resolved> out;
    for (const auto& c : candidates) {
        Resolved r{join_root(c.view->root, c.rel_path), c.replica, c.storage};
        if (options.verify == Verify::exists) {
            std::error_code ec;
            if (!std::filesystem::exists(r.path, ec)) {
                continue;
            }
        }
        out.push_back(std::move(r));
    }
    return out;
}

/// Reads the replicas of up to 100 files in each query, groups them by file, and picks the best of
/// each file.
Result<std::vector<std::optional<Resolved>>> AssetStore::resolve_many(std::span<const FileId> files, HostId host,
                                                                      const ResolveOptions& options) {
    auto view = view_of(host);
    if (!view) {
        return view.error();
    }
    std::vector<std::optional<Resolved>> out(files.size());
    std::unordered_map<FileId, std::vector<Candidate>> by_file;
    by_file.reserve(files.size());
    for (std::size_t start = 0; start < files.size(); start += resolve_chunk) {
        const std::size_t count = std::min(resolve_chunk, files.size() - start);
        std::string sql = "SELECT file_id, id, storage_id, rel_path, state FROM asset_replica WHERE file_id IN (?";
        for (std::size_t i = 1; i < count; ++i) {
            sql += ", ?";
        }
        sql += ')';
        // A full chunk uses the kept statement. The last, smaller chunk is prepared once.
        std::unique_ptr<db::Statement> local;
        db::Statement* s = nullptr;
        if (count == resolve_chunk) {
            if (!state_->replicas_chunk) {
                auto prepared = db_->prepare(sql);
                if (!prepared) {
                    return prepared.error();
                }
                state_->replicas_chunk = std::move(prepared).value();
            }
            s = state_->replicas_chunk.get();
        } else {
            auto prepared = db_->prepare(sql);
            if (!prepared) {
                return prepared.error();
            }
            local = std::move(prepared).value();
            s = local.get();
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (auto bound = s->bind(static_cast<int>(i + 1), Value{files[start + i]}); !bound) {
                (void)s->reset();
                return bound.error();
            }
        }
        while (true) {
            auto row = s->step();
            if (!row) {
                (void)s->reset();
                return row.error();
            }
            if (!row.value()) {
                break;
            }
            if (!readable(static_cast<ReplicaState>(s->column_int(4)))) {
                continue;
            }
            const StorageId storage = s->column_int(2);
            const auto it = view.value()->find(storage);
            if (it == view.value()->end()) {
                continue;
            }
            const MountState state = it->second.state;
            if (state != MountState::online && !(options.allow_unknown && state == MountState::unknown)) {
                continue;
            }
            if (options.volume && it->second.volume != *options.volume) {
                continue;
            }
            by_file[s->column_int(0)].push_back(Candidate{s->column_int(1), storage, s->column_text(3), &it->second});
        }
        if (auto reset = s->reset(); !reset) {
            return reset.error();
        }
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (auto it = by_file.find(files[i]); it != by_file.end()) {
            out[i] = pick(it->second, options);
        }
    }
    return out;
}

/// Selects the readable replicas of a file, ordered by the priority of their storages.
Result<std::vector<Replica>> AssetStore::sources(FileId file) {
    return read_all<Replica>(
        *db_,
        "SELECT r.id, r.file_id, r.storage_id, r.rel_path, r.file_size, r.file_mtime, r.state, r.verified_ms, "
        "r.last_used_ms, r.pinned_until_ms FROM asset_replica r JOIN asset_storage s ON s.id = r.storage_id "
        "WHERE r.file_id = ? AND r.state IN (1, 5) "
        "ORDER BY CASE WHEN s.kind = 4 THEN 1 ELSE 0 END, s.priority, s.id",
        {file}, read_replica);
}

/// Runs a statement that must change one row, and records the change, in one transaction.
Result<void> AssetStore::logged_update(std::string_view sql, std::initializer_list<db::Value> values,
                                       const char* not_found, std::string_view entity, std::int64_t id,
                                       db::ChangeType type) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = run_one(*db_, sql, values, not_found); !ran) {
        return ran;
    }
    if (auto logged = changed(entity, id, type); !logged) {
        return logged;
    }
    return batch.value().commit();
}

}  // namespace dc::assets
