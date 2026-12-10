// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace dc::assets {

namespace {

using db::Value;

/// The suffix of the part file of a copy that is not complete (spec 7.2).
constexpr std::string_view part_suffix = ".deckcast-part";

/// The prefix of the names that a scan ignores: the marker and other files of DeckCast.
constexpr std::string_view reserved_prefix = ".deckcast";

/// The number of files between two calls of the progress callback while the scan walks.
constexpr std::int64_t walk_progress_files = 1000;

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

/// Converts the time of a file to seconds since 1970. The epoch of the file clock is different on
/// each system.
std::int64_t to_unix_seconds(std::filesystem::file_time_type time) {
#if defined(_MSC_VER)
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
    const auto system = std::chrono::file_clock::to_sys(time);
#endif
    return std::chrono::duration_cast<std::chrono::seconds>(system.time_since_epoch()).count();
}

/// Gives the size and the time (seconds since 1970) of a regular file, or no value when the file
/// does not exist or is not a regular file.
std::optional<std::pair<std::int64_t, std::int64_t>> stat_file(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return std::nullopt;
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto time = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return std::nullopt;
    }
    return std::pair{static_cast<std::int64_t>(size), to_unix_seconds(time)};
}

/// Gives the text in lower case, for ASCII letters only.
std::string ascii_lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

/// Gives the last name of a relative path without its extension, for a title.
std::string stem_of(std::string_view rel_path) {
    const auto slash = rel_path.rfind('/');
    std::string_view name = slash == std::string_view::npos ? rel_path : rel_path.substr(slash + 1);
    const auto dot = name.rfind('.');
    if (dot != std::string_view::npos && dot > 0) {
        name = name.substr(0, dot);
    }
    return std::string(name);
}

/// Gives the root of the mount of the host for the storage, after a check of its marker. A mount
/// that is not enabled, or a marker that is missing or of a different storage, gives ErrorCode::io.
Result<std::string> online_root(AssetStore& store, StorageId storage, HostId host) {
    auto found = store.find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    auto mounts = store.mounts(host);
    if (!mounts) {
        return mounts.error();
    }
    const auto it = std::find_if(mounts.value().begin(), mounts.value().end(),
                                 [&](const Mount& m) { return m.storage == storage; });
    if (it == mounts.value().end()) {
        return Error{ErrorCode::not_found, "The host has no mount of the storage."};
    }
    if (!it->enabled) {
        return Error{ErrorCode::io, "The mount of the storage is not enabled on the host."};
    }
    auto marker = read_marker(path_from_utf8(it->root));
    if (!marker) {
        return Error{ErrorCode::io, "The mount \"" + it->root + "\" is offline: " + marker.error().message};
    }
    if (marker.value().storage_uuid != found.value()->uuid) {
        return Error{ErrorCode::io, "The mount \"" + it->root + "\" has the marker of a different storage."};
    }
    return it->root;
}

/// Runs the changes of a scan or an adoption in transactions of a maximum number of changes, so
/// that other programs can write between two transactions. When the caller has a transaction open,
/// the changes go into it.
class Batcher {
public:
    /// Uses the connection of the store, with the maximum number of changes in one transaction.
    Batcher(AssetStore& store, int limit) : db_(store.connection()), limit_(std::max(limit, 1)) {}

    /// Starts a transaction when none is open. Call it before each change.
    [[nodiscard]] Result<void> before() {
        if (transaction_ || db_.in_transaction()) {
            return {};
        }
        auto t = db::Transaction::begin(db_);
        if (!t) {
            return t.error();
        }
        transaction_.emplace(std::move(t).value());
        return {};
    }

    /// Counts one change, and commits when the transaction has the maximum number of changes. Gives
    /// true when it committed.
    [[nodiscard]] Result<bool> after() {
        ++count_;
        if (count_ < limit_) {
            return false;
        }
        if (auto done = finish(); !done) {
            return done.error();
        }
        return true;
    }

    /// Commits the open transaction of the batcher.
    [[nodiscard]] Result<void> finish() {
        count_ = 0;
        if (!transaction_) {
            return {};
        }
        auto committed = transaction_->commit();
        transaction_.reset();
        return committed;
    }

private:
    db::Connection& db_;
    int limit_;
    int count_{0};
    std::optional<db::Transaction> transaction_;
};

/// A replica of the storage, with the values of its file.
struct Known {
    Replica replica;            ///< The replica.
    std::string file_hash;      ///< The content hash of the file, or empty.
    std::int64_t file_size{0};  ///< The size of the file.
    bool bundle{false};         ///< True when the file is a folder.
    bool seen{false};           ///< True when the walk found its file or folder.
};

/// A regular file that the walk found.
struct Found {
    std::string rel_path;        ///< The relative path, in the normal form.
    std::filesystem::path path;  ///< The absolute path.
    std::int64_t size{0};        ///< The size in bytes.
    std::int64_t mtime{0};       ///< The time, in seconds since 1970.
    std::string hash;            ///< The hash, when the scan computed it.
};

/// A change that the scan writes in its write step.
struct Change {
    enum class Kind : std::uint8_t {
        state,  ///< Sets the state, size and time of a replica.
        move,   ///< Moves a replica to a new path, and sets it present.
        add,    ///< Makes an asset, an original file and a replica.
    } kind{Kind::state};
    ReplicaId replica{0};                       ///< The replica of a state or move change.
    ReplicaState state{ReplicaState::present};  ///< The new state.
    std::optional<std::int64_t> size;           ///< The new size, or no change.
    std::optional<std::int64_t> mtime;          ///< The new time, or no change.
    std::optional<std::int64_t> verified_ms;    ///< The new verified time, or no change.
    const Found* found{nullptr};                ///< The file of a move or add change.
};

/// Reads the replicas of a storage with the hash, size and bundle flag of their files.
Result<std::vector<Known>> known_replicas(AssetStore& store, StorageId storage) {
    auto rows = store.connection().query(
        "SELECT r.id, r.file_id, r.storage_id, r.rel_path, r.file_size, r.file_mtime, r.state, r.verified_ms, "
        "r.last_used_ms, r.pinned_until_ms, f.content_hash, f.file_size, f.is_bundle FROM asset_replica r "
        "JOIN asset_file f ON f.id = r.file_id WHERE r.storage_id = ?",
        {storage});
    if (!rows) {
        return rows.error();
    }
    std::vector<Known> out;
    out.reserve(rows.value().rows.size());
    for (const auto& row : rows.value().rows) {
        Known k;
        k.replica.id = as_int(row[0]);
        k.replica.file = as_int(row[1]);
        k.replica.storage = as_int(row[2]);
        k.replica.rel_path = as_text(row[3]);
        k.replica.size = as_int(row[4]);
        k.replica.mtime = as_int(row[5]);
        k.replica.state = static_cast<ReplicaState>(as_int(row[6]));
        k.replica.verified_ms = as_int(row[7]);
        k.replica.last_used_ms = as_int(row[8]);
        k.replica.pinned_until_ms = as_int(row[9]);
        k.file_hash = as_text(row[10]);
        k.file_size = as_int(row[11]);
        k.bundle = as_int(row[12]) != 0;
        out.push_back(std::move(k));
    }
    return out;
}

/// Tells if a scan can change a replica in this state. A copier owns pending and copying replicas.
bool scan_owns(ReplicaState state) noexcept {
    return state != ReplicaState::pending && state != ReplicaState::copying;
}

/// Tells if a replica in this state can become missing.
bool can_go_missing(ReplicaState state) noexcept {
    return state == ReplicaState::present || state == ReplicaState::changed || state == ReplicaState::corrupt;
}

/// Makes an asset, an original file and a present replica for a file. Gives the asset.
Result<AssetId> add_original(AssetStore& store, StorageId storage, const std::string& rel_path,
                             const std::string& title, std::int64_t size, std::int64_t mtime, const std::string& hash,
                             std::int64_t duration_ms) {
    auto [kind, media_type] = kind_of_path(rel_path);
    auto asset = store.add_asset(Asset{0, {}, kind, title, AssetState::active, 0, 0});
    if (!asset) {
        return asset.error();
    }
    AssetFile file;
    file.asset = asset.value();
    file.role = FileRole::original;
    file.media_type = std::move(media_type);
    file.size = size;
    file.content_hash = hash;
    file.duration_ms = duration_ms;
    auto file_id = store.add_file(file);
    if (!file_id) {
        return file_id.error();
    }
    Replica replica;
    replica.file = file_id.value();
    replica.storage = storage;
    replica.rel_path = rel_path;
    replica.size = size;
    replica.mtime = mtime;
    replica.state = ReplicaState::present;
    replica.verified_ms = hash.empty() ? 0 : now_ms();
    if (auto added = store.add_replica(replica); !added) {
        return added.error();
    }
    return asset.value();
}

/// Writes one change of a scan.
Result<void> apply(AssetStore& store, StorageId storage, const Change& change) {
    switch (change.kind) {
        case Change::Kind::state:
            return store.set_replica_state(change.replica, change.state, change.size, change.mtime, change.verified_ms);
        case Change::Kind::move:
            if (auto moved = store.move_replica(change.replica, change.found->rel_path); !moved) {
                return moved;
            }
            return store.set_replica_state(change.replica, ReplicaState::present, change.found->size,
                                           change.found->mtime, now_ms());
        case Change::Kind::add: {
            auto added = add_original(store, storage, change.found->rel_path, stem_of(change.found->rel_path),
                                      change.found->size, change.found->mtime, change.found->hash, 0);
            if (!added) {
                return added.error();
            }
            return {};
        }
    }
    return {};
}

/// The result of the check of one replica.
struct Checked {
    ReplicaState state{ReplicaState::present};  ///< The new state.
    bool filled{false};                         ///< True when the file got the hash of the replica.
};

/// Hashes one replica below a root and writes the result. The replica must not be a bundle.
Result<Checked> check_replica(AssetStore& store, const Replica& replica, const std::string& root,
                              const VerifyOptions& options) {
    const auto path = join_root(root, replica.rel_path);
    const auto stat = stat_file(path);
    if (!stat) {
        if (auto set = store.set_replica_state(replica.id, ReplicaState::missing); !set) {
            return set.error();
        }
        return Checked{ReplicaState::missing, false};
    }
    HashOptions hash_options;
    hash_options.cancel = options.cancel;
    auto hash = hash_file(path, hash_options);
    if (!hash) {
        return hash.error();
    }
    auto file = store.find_file(replica.file);
    if (!file) {
        return file.error();
    }
    if (!file.value()) {
        return Error{ErrorCode::not_found, "The file of the replica does not exist."};
    }
    const std::int64_t now = now_ms();
    Checked out;
    if (file.value()->content_hash.empty()) {
        if (!options.fill_missing_hash) {
            return Error{ErrorCode::not_found, "The file has no hash, and the check must not set it."};
        }
        AssetFile updated = *file.value();
        updated.content_hash = hash.value();
        updated.size = stat->first;
        if (auto written = store.update_file(updated); !written) {
            return written.error();
        }
        out.filled = true;
    } else if (file.value()->content_hash != hash.value()) {
        out.state = ReplicaState::corrupt;
    }
    if (auto set = store.set_replica_state(replica.id, out.state, stat->first, stat->second, now); !set) {
        return set.error();
    }
    return out;
}

}  // namespace

/// Maps the extension in lower case to a kind and a MIME type.
std::pair<AssetKind, std::string> kind_of_path(std::string_view rel_path) {
    struct Type {
        std::string_view extension;
        AssetKind kind;
        std::string_view media_type;
    };
    static constexpr Type types[] = {
        {"aac", AssetKind::audio, "audio/aac"},
        {"aif", AssetKind::audio, "audio/aiff"},
        {"aiff", AssetKind::audio, "audio/aiff"},
        {"flac", AssetKind::audio, "audio/flac"},
        {"m4a", AssetKind::audio, "audio/mp4"},
        {"mp2", AssetKind::audio, "audio/mpeg"},
        {"mp3", AssetKind::audio, "audio/mpeg"},
        {"ogg", AssetKind::audio, "audio/ogg"},
        {"opus", AssetKind::audio, "audio/opus"},
        {"wav", AssetKind::audio, "audio/wav"},
        {"wma", AssetKind::audio, "audio/x-ms-wma"},
        {"avi", AssetKind::video, "video/x-msvideo"},
        {"m4v", AssetKind::video, "video/mp4"},
        {"mkv", AssetKind::video, "video/x-matroska"},
        {"mov", AssetKind::video, "video/quicktime"},
        {"mp4", AssetKind::video, "video/mp4"},
        {"mpeg", AssetKind::video, "video/mpeg"},
        {"mpg", AssetKind::video, "video/mpeg"},
        {"mxf", AssetKind::video, "application/mxf"},
        {"ts", AssetKind::video, "video/mp2t"},
        {"webm", AssetKind::video, "video/webm"},
        {"bmp", AssetKind::image, "image/bmp"},
        {"gif", AssetKind::image, "image/gif"},
        {"jpeg", AssetKind::image, "image/jpeg"},
        {"jpg", AssetKind::image, "image/jpeg"},
        {"png", AssetKind::image, "image/png"},
        {"svg", AssetKind::image, "image/svg+xml"},
        {"tif", AssetKind::image, "image/tiff"},
        {"tiff", AssetKind::image, "image/tiff"},
        {"webp", AssetKind::image, "image/webp"},
        {"htm", AssetKind::graphics, "text/html"},
        {"html", AssetKind::graphics, "text/html"},
        {"doc", AssetKind::document, "application/msword"},
        {"docx", AssetKind::document, "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
        {"pdf", AssetKind::document, "application/pdf"},
        {"rtf", AssetKind::document, "application/rtf"},
        {"txt", AssetKind::document, "text/plain"},
        {"csv", AssetKind::data, "text/csv"},
        {"cue", AssetKind::data, "application/x-cue"},
        {"json", AssetKind::data, "application/json"},
        {"srt", AssetKind::data, "application/x-subrip"},
        {"vtt", AssetKind::data, "text/vtt"},
        {"xml", AssetKind::data, "application/xml"},
    };
    const auto slash = rel_path.rfind('/');
    const std::string_view name = slash == std::string_view::npos ? rel_path : rel_path.substr(slash + 1);
    const auto dot = name.rfind('.');
    if (dot != std::string_view::npos && dot > 0) {
        const std::string extension = ascii_lower(name.substr(dot + 1));
        for (const auto& type : types) {
            if (type.extension == extension) {
                return {type.kind, std::string(type.media_type)};
            }
        }
    }
    return {AssetKind::other, "application/octet-stream"};
}

/// Walks the root, decides the changes with no transaction open, checks the marker again, then
/// writes the changes in batches.
Result<ScanReport> scan_storage(AssetStore& store, StorageId storage, HostId host, const ScanOptions& options) {
    auto root = online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    auto storage_row = store.find_storage(storage);
    if (!storage_row) {
        return storage_row.error();
    }
    const bool read_only = storage_row.value()->read_only;
    auto known = known_replicas(store, storage);
    if (!known) {
        return known.error();
    }
    std::unordered_map<std::string, std::size_t> by_path;
    by_path.reserve(known.value().size());
    for (std::size_t i = 0; i < known.value().size(); ++i) {
        by_path.emplace(known.value()[i].replica.rel_path, i);
    }

    ScanReport report;

    // 1. Walk the root. An error stops the scan before it changes anything.
    const std::filesystem::path root_path = path_from_utf8(root.value());
    std::vector<Found> found;
    std::vector<std::filesystem::path> part_files;
    std::unordered_map<std::string, std::string> by_lower_path;
    const auto oldest_part = std::chrono::system_clock::now() - std::chrono::seconds(options.part_age_s);
    const std::int64_t oldest_part_s =
        std::chrono::duration_cast<std::chrono::seconds>(oldest_part.time_since_epoch()).count();
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(root_path,
                                                     std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) {
        return Error{ErrorCode::io, "Cannot read the root \"" + root.value() + "\": " + ec.message()};
    }
    for (; it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            return Error{ErrorCode::io, "The walk of \"" + root.value() + "\" failed: " + ec.message()};
        }
        const auto& entry = *it;
        const std::string name = path_to_utf8(entry.path().filename());
        std::error_code type_ec;
        const bool is_dir = entry.is_directory(type_ec);
        if (name.starts_with(reserved_prefix)) {
            if (is_dir) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (name.ends_with(part_suffix)) {
            if (is_dir) {
                it.disable_recursion_pending();
            }
            std::error_code time_ec;
            const auto time = entry.last_write_time(time_ec);
            if (!time_ec && to_unix_seconds(time) < oldest_part_s) {
                part_files.push_back(entry.path());
            }
            continue;
        }
        auto rel = relative_to_root(root_path, entry.path());
        if (!rel) {
            report.warnings.push_back("The path \"" + path_to_utf8(entry.path()) +
                                      "\" is not a valid relative path: " + rel.error().message);
            if (is_dir) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (is_dir) {
            const auto k = by_path.find(rel.value());
            if (k != by_path.end() && known.value()[k->second].bundle) {
                known.value()[k->second].seen = true;
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!entry.is_regular_file(type_ec)) {
            continue;
        }
        std::error_code size_ec;
        std::error_code time_ec;
        const auto size = entry.file_size(size_ec);
        const auto time = entry.last_write_time(time_ec);
        if (size_ec || time_ec) {
            report.warnings.push_back("Cannot read the size or time of \"" + rel.value() + "\".");
            continue;
        }
        for (auto& problem : portable_problems(rel.value())) {
            report.warnings.push_back("\"" + rel.value() + "\": " + problem);
        }
        const auto [lower, added] = by_lower_path.emplace(ascii_lower(rel.value()), rel.value());
        if (!added) {
            report.warnings.push_back("The paths \"" + lower->second + "\" and \"" + rel.value() +
                                      "\" differ only in case.");
        }
        found.push_back(
            Found{std::move(rel).value(), entry.path(), static_cast<std::int64_t>(size), to_unix_seconds(time), {}});
        ++report.files;
        if (options.progress && report.files % walk_progress_files == 0 && !options.progress(report.files, 0)) {
            report.cancelled = true;
            return report;
        }
    }

    // 2. Decide the changes. Only hashes read files here, and no transaction is open.
    std::vector<Change> changes;
    std::vector<const Found*> new_files;
    const std::int64_t now = now_ms();
    for (const auto& file : found) {
        const auto k = by_path.find(file.rel_path);
        if (k == by_path.end()) {
            new_files.push_back(&file);
            continue;
        }
        Known& entry = known.value()[k->second];
        entry.seen = true;
        const Replica& r = entry.replica;
        if (!scan_owns(r.state) || entry.bundle) {
            continue;
        }
        const bool same = file.size == r.size && file.mtime == r.mtime;
        const bool needs_hash = options.hash && !entry.file_hash.empty() &&
                                (!same || r.state == ReplicaState::changed || r.state == ReplicaState::corrupt);
        if (needs_hash) {
            auto hash = hash_file(file.path);
            if (!hash) {
                report.warnings.push_back("Cannot hash \"" + file.rel_path + "\": " + hash.error().message);
                continue;
            }
            const bool match = hash.value() == entry.file_hash;
            const ReplicaState state = match ? ReplicaState::present : ReplicaState::corrupt;
            if (state == r.state && same) {
                ++report.unchanged;
                continue;
            }
            ++(match ? report.restored : report.corrupt);
            changes.push_back(Change{Change::Kind::state, r.id, state, file.size, file.mtime, now, nullptr});
        } else if (same) {
            if (r.state == ReplicaState::missing) {
                ++report.restored;
                changes.push_back(Change{Change::Kind::state, r.id, ReplicaState::present, {}, {}, {}, nullptr});
            } else {
                ++report.unchanged;
            }
        } else {
            ++report.changed;
            changes.push_back(
                Change{Change::Kind::state, r.id, ReplicaState::changed, file.size, file.mtime, {}, nullptr});
        }
    }

    // Missing replicas, and moves: a new file with the size and hash of a missing replica.
    std::unordered_multimap<std::int64_t, Known*> missing_by_size;
    std::vector<Known*> missing;
    for (auto& entry : known.value()) {
        if (!entry.seen && can_go_missing(entry.replica.state)) {
            missing.push_back(&entry);
            if (!entry.file_hash.empty() && !entry.bundle) {
                missing_by_size.emplace(entry.file_size, &entry);
            }
        }
    }
    std::unordered_set<const Known*> moved;
    std::vector<const Found*> still_new;
    std::unordered_map<const Found*, std::string> new_hashes;
    for (const Found* file : new_files) {
        bool used = false;
        const auto [first, last] = missing_by_size.equal_range(file->size);
        if (first != last) {
            auto hash = hash_file(file->path);
            if (hash) {
                for (auto m = first; m != last; ++m) {
                    if (!moved.contains(m->second) && m->second->file_hash == hash.value()) {
                        moved.insert(m->second);
                        changes.push_back(
                            Change{Change::Kind::move, m->second->replica.id, ReplicaState::present, {}, {}, {}, file});
                        ++report.moved;
                        used = true;
                        break;
                    }
                }
                if (!used) {
                    new_hashes.emplace(file, std::move(hash).value());
                }
            }
        }
        if (!used) {
            still_new.push_back(file);
        }
    }
    for (Known* entry : missing) {
        if (!moved.contains(entry)) {
            ++report.missing;
            changes.push_back(
                Change{Change::Kind::state, entry->replica.id, ReplicaState::missing, {}, {}, {}, nullptr});
        }
    }
    std::vector<Found> registered;
    if (options.register_new) {
        registered.reserve(still_new.size());
        for (const Found* file : still_new) {
            Found copy = *file;
            if (const auto h = new_hashes.find(file); h != new_hashes.end()) {
                copy.hash = h->second;
            } else if (options.hash) {
                auto hash = hash_file(file->path);
                if (hash) {
                    copy.hash = std::move(hash).value();
                }
            }
            registered.push_back(std::move(copy));
        }
        for (const auto& file : registered) {
            changes.push_back(Change{Change::Kind::add, 0, ReplicaState::present, {}, {}, {}, &file});
        }
        report.registered = static_cast<std::int64_t>(registered.size());
    } else {
        for (const Found* file : still_new) {
            report.new_files.push_back(file->rel_path);
        }
        std::sort(report.new_files.begin(), report.new_files.end());
    }

    // 3. Check the marker again: a mount that went offline during the walk must not make replicas missing.
    if (report.missing > 0) {
        if (auto again = online_root(store, storage, host); !again) {
            return again.error();
        }
    }

    // 4. Write the changes in batches.
    Batcher batcher(store, options.batch_rows);
    const auto total = static_cast<std::int64_t>(changes.size());
    std::int64_t done = 0;
    for (const auto& change : changes) {
        if (auto began = batcher.before(); !began) {
            return began.error();
        }
        if (auto applied = apply(store, storage, change); !applied) {
            return applied.error();
        }
        ++done;
        auto committed = batcher.after();
        if (!committed) {
            return committed.error();
        }
        if (committed.value() && options.progress && !options.progress(done, total)) {
            report.cancelled = true;
            break;
        }
    }
    if (auto finished = batcher.finish(); !finished) {
        return finished.error();
    }

    // 5. Remove old part files of stopped copies.
    if (options.remove_part_files && !read_only && !report.cancelled) {
        for (const auto& part : part_files) {
            std::error_code remove_ec;
            if (std::filesystem::remove_all(part, remove_ec) > 0 && !remove_ec) {
                ++report.part_files_removed;
            }
        }
    }
    return report;
}

/// Finds the replica and the root, then checks the replica.
Result<ReplicaState> verify_replica(AssetStore& store, ReplicaId replica, HostId host, const VerifyOptions& options) {
    auto found = store.find_replica(replica);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The replica does not exist."};
    }
    const Replica& r = *found.value();
    if (!scan_owns(r.state)) {
        return Error{ErrorCode::conflict, "A copy of the replica is planned or running."};
    }
    auto file = store.find_file(r.file);
    if (!file) {
        return file.error();
    }
    if (file.value() && file.value()->is_bundle) {
        return Error{ErrorCode::unsupported, "The check of a bundle comes in phase A3."};
    }
    auto root = online_root(store, r.storage, host);
    if (!root) {
        return root.error();
    }
    auto checked = check_replica(store, r, root.value(), options);
    if (!checked) {
        return checked.error();
    }
    return checked.value().state;
}

/// Reads the replicas to check, then checks each one in its own transaction.
Result<VerifyReport> verify_storage(AssetStore& store, StorageId storage, HostId host, const VerifyOptions& options) {
    auto root = online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    auto known = known_replicas(store, storage);
    if (!known) {
        return known.error();
    }
    VerifyReport report;
    std::vector<const Known*> targets;
    for (const auto& entry : known.value()) {
        const auto state = entry.replica.state;
        if (entry.bundle || !scan_owns(state) || state == ReplicaState::missing) {
            ++report.skipped;
            continue;
        }
        if (options.older_than_ms > 0 && entry.replica.verified_ms >= options.older_than_ms) {
            continue;
        }
        targets.push_back(&entry);
    }
    std::sort(targets.begin(), targets.end(),
              [](const Known* a, const Known* b) { return a->replica.rel_path < b->replica.rel_path; });
    const auto total = static_cast<std::int64_t>(targets.size());
    for (const Known* entry : targets) {
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            report.cancelled = true;
            break;
        }
        auto checked = check_replica(store, entry->replica, root.value(), options);
        if (!checked) {
            if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
                report.cancelled = true;
                break;
            }
            return checked.error();
        }
        switch (checked.value().state) {
            case ReplicaState::missing: ++report.missing; break;
            case ReplicaState::corrupt:
                ++report.checked;
                ++report.corrupt;
                break;
            default:
                ++report.checked;
                ++report.ok;
                break;
        }
        if (checked.value().filled) {
            ++report.filled;
        }
        if (options.progress && !options.progress(report.checked + report.missing, total)) {
            report.cancelled = true;
            break;
        }
    }
    return report;
}

/// Reads the tracks and the links, removes links of tracks that are gone, then adopts the tracks in
/// batches: the files are read with no transaction open, then the batch is written.
Result<AdoptReport> adopt_tracks(AssetStore& store, HostId host, const AdoptOptions& options) {
    auto checks = store.check_mounts(host);
    if (!checks) {
        return checks.error();
    }
    auto mounts = store.mounts(host);
    if (!mounts) {
        return mounts.error();
    }
    std::vector<const Mount*> roots;
    for (const auto& m : mounts.value()) {
        if (m.enabled && m.state == MountState::online) {
            roots.push_back(&m);
        }
    }
    // A deeper root first, so that a storage inside a different storage gets its own files.
    std::sort(roots.begin(), roots.end(),
              [](const Mount* a, const Mount* b) { return a->root.size() > b->root.size(); });

    auto tracks = store.connection().query("SELECT id, path, title, length_ms FROM track ORDER BY id", {});
    if (!tracks) {
        return Error{ErrorCode::not_found,
                     "Cannot read the table \"track\" of dc_library in this database: " + tracks.error().message};
    }
    auto links = store.connection().query("SELECT track_id FROM track_asset", {});
    if (!links) {
        return links.error();
    }
    std::unordered_set<TrackId> linked;
    for (const auto& row : links.value().rows) {
        linked.insert(as_int(row[0]));
    }
    std::unordered_set<TrackId> present;
    for (const auto& row : tracks.value().rows) {
        present.insert(as_int(row[0]));
    }

    AdoptReport report;
    report.tracks = static_cast<std::int64_t>(tracks.value().rows.size());
    Batcher batcher(store, 1000);
    for (const TrackId track : linked) {
        if (!present.contains(track)) {
            if (auto began = batcher.before(); !began) {
                return began.error();
            }
            if (auto removed = store.unlink_track(track); !removed) {
                return removed.error();
            }
            ++report.links_removed;
            if (auto counted = batcher.after(); !counted) {
                return counted.error();
            }
        }
    }
    if (auto finished = batcher.finish(); !finished) {
        return finished.error();
    }

    /// The plan of one track.
    struct Plan {
        TrackId track{0};
        const Mount* mount{nullptr};
        StorageId storage{0};
        std::string rel_path;
        std::string title;
        std::int64_t length_ms{0};
        std::int64_t size{0};
        std::int64_t mtime{0};
        std::string hash;
    };
    constexpr std::size_t chunk = 1000;
    const auto& rows = tracks.value().rows;
    for (std::size_t start = 0; start < rows.size(); start += chunk) {
        const std::size_t end = std::min(rows.size(), start + chunk);
        std::vector<Plan> plans;
        for (std::size_t i = start; i < end; ++i) {
            const auto& row = rows[i];
            const TrackId track = as_int(row[0]);
            if (linked.contains(track)) {
                ++report.already_linked;
                continue;
            }
            const std::string path_text = as_text(row[1]);
            const std::filesystem::path path = path_from_utf8(path_text);
            const Mount* mount = nullptr;
            std::string rel_path;
            for (const Mount* m : roots) {
                auto rel = relative_to_root(path_from_utf8(m->root), path);
                if (rel) {
                    mount = m;
                    rel_path = std::move(rel).value();
                    break;
                }
                if (rel.error().code == ErrorCode::invalid_argument) {
                    report.warnings.push_back("The path \"" + path_text +
                                              "\" is not a valid relative path: " + rel.error().message);
                }
            }
            if (mount == nullptr) {
                ++report.outside;
                continue;
            }
            Plan plan;
            plan.track = track;
            plan.mount = mount;
            plan.storage = mount->storage;
            plan.rel_path = std::move(rel_path);
            plan.title = as_text(row[2]);
            if (plan.title.empty()) {
                plan.title = stem_of(plan.rel_path);
            }
            plan.length_ms = as_int(row[3]);
            plans.push_back(std::move(plan));
        }
        // Read the files with no transaction open. A replica at the path needs no read.
        for (auto& plan : plans) {
            auto existing = store.find_replica(plan.storage, plan.rel_path);
            if (!existing) {
                return existing.error();
            }
            if (existing.value()) {
                continue;
            }
            const auto stat = stat_file(join_root(plan.mount->root, plan.rel_path));
            if (!stat) {
                report.warnings.push_back("The file \"" + plan.rel_path + "\" of the track " +
                                          std::to_string(plan.track) + " does not exist.");
                plan.track = 0;
                continue;
            }
            plan.size = stat->first;
            plan.mtime = stat->second;
        }
        if (options.hash) {
            for (auto& plan : plans) {
                if (plan.track == 0 || plan.size == 0) {
                    continue;
                }
                auto hash = hash_file(join_root(plan.mount->root, plan.rel_path));
                if (hash) {
                    plan.hash = std::move(hash).value();
                }
            }
        }
        // Write the batch.
        for (const auto& plan : plans) {
            if (plan.track == 0) {
                continue;
            }
            if (auto began = batcher.before(); !began) {
                return began.error();
            }
            auto existing = store.find_replica(plan.storage, plan.rel_path);
            if (!existing) {
                return existing.error();
            }
            AssetId asset = 0;
            if (existing.value()) {
                auto file = store.find_file(existing.value()->file);
                if (!file) {
                    return file.error();
                }
                if (!file.value()) {
                    continue;
                }
                asset = file.value()->asset;
                ++report.linked;
            } else {
                auto added = add_original(store, plan.storage, plan.rel_path, plan.title, plan.size, plan.mtime,
                                          plan.hash, plan.length_ms);
                if (!added) {
                    return added.error();
                }
                asset = added.value();
                ++report.adopted;
            }
            if (auto link = store.link_track(plan.track, asset); !link) {
                return link.error();
            }
            if (auto counted = batcher.after(); !counted) {
                return counted.error();
            }
        }
        if (auto finished = batcher.finish(); !finished) {
            return finished.error();
        }
        if (options.progress && !options.progress(static_cast<std::int64_t>(end), report.tracks)) {
            report.cancelled = true;
            break;
        }
    }
    return report;
}

}  // namespace dc::assets
