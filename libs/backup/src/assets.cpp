// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/backup/assets.hpp>

#if defined(DC_BACKUP_WITH_OBJECT)
#include <deckcast/assets/object.hpp>
#endif

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <system_error>
#include <utility>

namespace dc::backup {

namespace {

using assets::AssetKind;
using assets::AssetStore;
using assets::FileId;
using assets::HostId;
using assets::ReplicaId;
using assets::ReplicaState;
using assets::StorageId;
using assets::StorageKind;

/// The asset kinds and their names in the selection JSON.
constexpr AssetKind all_kinds[] = {AssetKind::audio,    AssetKind::video, AssetKind::image, AssetKind::graphics,
                                   AssetKind::document, AssetKind::data,  AssetKind::other};

/// Gives the time in milliseconds since 1970, from the system clock.
std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives n parameter marks: "?, ?, ?".
std::string marks(std::size_t n) {
    std::string text;
    for (std::size_t i = 0; i < n; ++i) {
        text += i == 0 ? "?" : ", ?";
    }
    return text;
}

/// Runs a query with a list of values, and gives the rows.
Result<db::Rows> query_values(db::Connection& connection, const std::string& sql,
                              const std::vector<db::Value>& values) {
    auto statement = connection.prepare(sql);
    if (!statement) {
        return statement.error();
    }
    auto& s = *statement.value();
    if (auto bound = s.bind_all(values); !bound) {
        return bound.error();
    }
    db::Rows rows;
    while (true) {
        auto row = s.step();
        if (!row) {
            return row.error();
        }
        if (!row.value()) {
            break;
        }
        std::vector<db::Value> values_of_row;
        for (int i = 0; i < s.column_count(); ++i) {
            values_of_row.push_back(s.column(i));
        }
        rows.rows.push_back(std::move(values_of_row));
    }
    return rows;
}

/// Gives an integer column of a row.
std::int64_t int_of(const db::Value& value) {
    if (const auto* number = std::get_if<std::int64_t>(&value)) {
        return *number;
    }
    if (const auto* real = std::get_if<double>(&value)) {
        return static_cast<std::int64_t>(*real);
    }
    return 0;
}

/// Gives a text column of a row.
std::string text_of(const db::Value& value) {
    if (const auto* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    return {};
}

/// Finds a storage, and checks that it has the purpose backup.
Result<assets::Storage> backup_storage(AssetStore& store, StorageId target) {
    auto storage = store.find_storage(target);
    if (!storage) {
        return storage.error();
    }
    if (!storage.value()) {
        return fail(ErrorCode::not_found, "The storage " + std::to_string(target) + " does not exist.");
    }
    if ((storage.value()->purposes & assets::purpose_backup) == 0) {
        return fail(ErrorCode::invalid_argument,
                    "The storage " + storage.value()->name + " does not have the purpose backup.");
    }
    return *storage.value();
}

/// Gives the root of the mount of a storage on a host, or not_found.
Result<std::string> mount_root(AssetStore& store, HostId host, StorageId storage) {
    auto mounts = store.mounts(host);
    if (!mounts) {
        return mounts.error();
    }
    for (const auto& m : mounts.value()) {
        if (m.storage == storage && m.enabled) {
            return m.root;
        }
    }
    return fail(ErrorCode::not_found, "The host has no enabled mount of the storage " + std::to_string(storage) + ".");
}

#if defined(DC_BACKUP_WITH_OBJECT)
/// Reads an object in ranges and gives its BLAKE3 hash, or not_found when it does not exist.
Result<std::string> hash_object(assets::ObjectAccess& access, StorageId storage, std::string_view rel_path) {
    auto client = access.client(storage);
    if (!client) {
        return client.error();
    }
    auto location = access.location(storage);
    if (!location) {
        return location.error();
    }
    const std::string key = assets::ObjectAccess::key_of(location.value(), rel_path);
    auto info = client.value()->head_object(key);
    if (!info) {
        return info.error();
    }
    assets::Blake3 hash;
    for (std::int64_t offset = 0; offset < info.value().size; offset += object::s3_range_bytes) {
        const std::int64_t length = std::min<std::int64_t>(object::s3_range_bytes, info.value().size - offset);
        auto part = client.value()->get_object(key, offset, length);
        if (!part) {
            return part.error();
        }
        hash.update(part.value());
    }
    return hash.text();
}
#endif

}  // namespace

/// Reads the kinds, the archived flag and the storage UUIDs.
Result<BackupSelection> parse_selection(std::string_view json) {
    BackupSelection selection;
    if (json.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return selection;
    }
    const auto value = nlohmann::json::parse(json, nullptr, false);
    if (value.is_discarded() || !value.is_object()) {
        return fail(ErrorCode::invalid_argument, "The selection of a backup plan is not a JSON object.");
    }
    if (const auto it = value.find("kinds"); it != value.end()) {
        if (!it->is_array()) {
            return fail(ErrorCode::invalid_argument, "The selection field \"kinds\" must be a list of names.");
        }
        for (const auto& name : *it) {
            const auto* found = std::find_if(std::begin(all_kinds), std::end(all_kinds), [&](AssetKind k) {
                return name.is_string() && name.get<std::string>() == assets::to_string(k);
            });
            if (found == std::end(all_kinds)) {
                return fail(ErrorCode::invalid_argument, "The selection has an unknown asset kind: " + name.dump());
            }
            selection.kinds.push_back(*found);
        }
    }
    if (const auto it = value.find("archived"); it != value.end()) {
        if (!it->is_boolean()) {
            return fail(ErrorCode::invalid_argument, "The selection field \"archived\" must be true or false.");
        }
        selection.archived = it->get<bool>();
    }
    if (const auto it = value.find("storages"); it != value.end()) {
        if (!it->is_array() || !std::all_of(it->begin(), it->end(), [](const auto& s) { return s.is_string(); })) {
            return fail(ErrorCode::invalid_argument, "The selection field \"storages\" must be a list of UUIDs.");
        }
        for (const auto& uuid : *it) {
            selection.storages.push_back(uuid.get<std::string>());
        }
    }
    return selection;
}

/// Writes all the fields.
std::string selection_json(const BackupSelection& selection) {
    nlohmann::json kinds = nlohmann::json::array();
    for (const auto kind : selection.kinds) {
        kinds.push_back(assets::to_string(kind));
    }
    return nlohmann::json{{"kinds", kinds}, {"archived", selection.archived}, {"storages", selection.storages}}.dump();
}

/// Queries the files of the active (and archived) assets of the kinds, on the storages.
Result<std::vector<FileId>> select_backup_files(AssetStore& store, const BackupSelection& selection) {
    std::vector<db::Value> values;
    std::string sql = "SELECT f.id FROM asset_file f JOIN asset a ON a.id = f.asset_id WHERE a.state IN (" +
                      std::string(selection.archived ? "1, 2" : "1") + ")";
    if (!selection.kinds.empty()) {
        sql += " AND a.kind IN (" + marks(selection.kinds.size()) + ")";
        for (const auto kind : selection.kinds) {
            values.emplace_back(static_cast<std::int64_t>(kind));
        }
    }
    if (!selection.storages.empty()) {
        sql +=
            " AND EXISTS (SELECT 1 FROM asset_replica r WHERE r.file_id = f.id AND r.state = 1 AND r.storage_id IN (" +
            marks(selection.storages.size()) + "))";
        for (const auto& uuid : selection.storages) {
            auto storage = store.find_storage_by_uuid(uuid);
            if (!storage) {
                return storage.error();
            }
            if (!storage.value()) {
                return fail(ErrorCode::not_found,
                            "The selection names the storage " + uuid + ", which does not exist.");
            }
            values.emplace_back(std::int64_t{storage.value()->id});
        }
    }
    sql += " ORDER BY f.id";
    auto rows = query_values(store.connection(), sql, values);
    if (!rows) {
        return rows.error();
    }
    std::vector<FileId> files;
    files.reserve(rows.value().rows.size());
    for (const auto& row : rows.value().rows) {
        files.push_back(int_of(row.at(0)));
    }
    return files;
}

/// Plans the copies with the paths of the sources, and runs them.
Result<AssetBackupReport> run_asset_backup(AssetStore& store, StorageId target, const BackupSelection& selection,
                                           HostId host, const AssetBackupOptions& options) {
    auto storage = backup_storage(store, target);
    if (!storage) {
        return storage.error();
    }
    auto files = select_backup_files(store, selection);
    if (!files) {
        return files.error();
    }
    AssetBackupReport report;
    report.selected = static_cast<std::int64_t>(files.value().size());
    assets::PlanOptions plan_options;
    plan_options.path = assets::CopyPath::source;
    auto plan = assets::plan_copies(store, target, files.value(), plan_options);
    if (!plan) {
        return plan.error();
    }
    report.already = static_cast<std::int64_t>(plan.value().present.size());
    report.no_source = plan.value().no_source;
    if (plan.value().jobs.empty()) {
        return report;
    }
    Result<assets::CopiesReport> copies = fail(ErrorCode::internal, "not run");
    if (storage.value().kind == StorageKind::object) {
#if defined(DC_BACKUP_WITH_OBJECT)
        if (options.object == nullptr) {
            return fail(ErrorCode::invalid_argument, "A backup to an object storage needs an ObjectAccess.");
        }
        copies = assets::run_object_copies(store, *options.object, plan.value().jobs, options.copy);
#else
        return fail(ErrorCode::unsupported, "This build has no object storages (dc_object).");
#endif
    } else {
        copies = assets::run_copies(store, plan.value().jobs, host, options.copy);
    }
    if (!copies) {
        return copies.error();
    }
    report.copied = copies.value().copied;
    report.failed = copies.value().failed;
    report.bytes = copies.value().bytes;
    report.errors = std::move(copies.value().errors);
    report.cancelled = copies.value().cancelled;
    return report;
}

/// Reads the replicas that were verified longest ago, and sets their states.
Result<SampleReport> verify_backup_sample(AssetStore& store, StorageId target, HostId host,
                                          const SampleOptions& options) {
    auto storage = backup_storage(store, target);
    if (!storage) {
        return storage.error();
    }
    if (!(options.fraction >= 0.0 && options.fraction <= 1.0) || options.minimum < 0) {
        return fail(ErrorCode::invalid_argument,
                    "The sample fraction must be from 0 to 1, and the minimum at least 0.");
    }
    auto rows = query_values(store.connection(),
                             "SELECT r.id, r.rel_path, f.content_hash FROM asset_replica r JOIN asset_file f ON "
                             "f.id = r.file_id WHERE r.storage_id = ? AND r.state = 1 ORDER BY r.verified_ms, r.id",
                             {std::int64_t{target}});
    if (!rows) {
        return rows.error();
    }
    SampleReport report;
    report.total = static_cast<std::int64_t>(rows.value().rows.size());
    const auto wanted = static_cast<std::int64_t>(std::ceil(options.fraction * static_cast<double>(report.total)));
    const std::int64_t count = std::min(report.total, std::max(options.minimum, wanted));
    for (std::int64_t i = 0; i < count; ++i) {
        const auto& row = rows.value().rows[static_cast<std::size_t>(i)];
        const ReplicaId replica = int_of(row.at(0));
        const std::string rel_path = text_of(row.at(1));
        if (storage.value().kind != StorageKind::object) {
            assets::VerifyOptions verify;
            verify.fill_missing_hash = false;
            auto state = assets::verify_replica(store, replica, host, verify);
            if (!state) {
                report.errors.push_back(rel_path + ": " + state.error().message);
                continue;
            }
            ++report.checked;
            if (state.value() == ReplicaState::present) {
                ++report.ok;
            } else if (state.value() == ReplicaState::corrupt) {
                ++report.corrupt;
            } else if (state.value() == ReplicaState::missing) {
                ++report.missing;
            }
            continue;
        }
#if defined(DC_BACKUP_WITH_OBJECT)
        if (options.object == nullptr) {
            return fail(ErrorCode::invalid_argument, "A check of an object storage needs an ObjectAccess.");
        }
        const std::string expected = text_of(row.at(2));
        if (expected.empty()) {
            report.errors.push_back(rel_path + ": the file has no hash.");
            continue;
        }
        auto hash = hash_object(*options.object, target, rel_path);
        ReplicaState state = ReplicaState::present;
        if (!hash) {
            if (hash.error().code != ErrorCode::not_found) {
                report.errors.push_back(rel_path + ": " + hash.error().message);
                continue;
            }
            state = ReplicaState::missing;
            ++report.missing;
        } else if (hash.value() != expected) {
            state = ReplicaState::corrupt;
            ++report.corrupt;
        } else {
            ++report.ok;
        }
        ++report.checked;
        auto set = store.set_replica_state(
            replica, state, std::nullopt, std::nullopt,
            state == ReplicaState::present ? std::optional<std::int64_t>(now_ms()) : std::nullopt);
        if (!set) {
            return set.error();
        }
#else
        return fail(ErrorCode::unsupported, "This build has no object storages (dc_object).");
#endif
    }
    return report;
}

/// Removes the files and the rows of the backup replicas of assets that were deleted long enough ago.
Result<CleanReport> clean_backup(AssetStore& store, StorageId target, HostId host, const RetentionPolicy& policy,
                                 std::int64_t now, const CleanOptions& options) {
    auto storage = backup_storage(store, target);
    if (!storage) {
        return storage.error();
    }
    auto rows =
        query_values(store.connection(),
                     "SELECT r.id, r.rel_path, a.updated_ms, f.is_bundle FROM asset_replica r JOIN asset_file f "
                     "ON f.id = r.file_id JOIN asset a ON a.id = f.asset_id WHERE r.storage_id = ? AND a.state = 3 "
                     "ORDER BY r.id",
                     {std::int64_t{target}});
    if (!rows) {
        return rows.error();
    }
    const bool object = storage.value().kind == StorageKind::object;
    std::string root;
    CleanReport report;
    for (const auto& row : rows.value().rows) {
        const ReplicaId replica = int_of(row.at(0));
        const std::string rel_path = text_of(row.at(1));
        if (!deleted_asset_expired(int_of(row.at(2)), now, policy)) {
            ++report.kept;
            continue;
        }
        if (options.remove_files && object) {
#if defined(DC_BACKUP_WITH_OBJECT)
            if (options.object == nullptr) {
                return fail(ErrorCode::invalid_argument, "A clean-up of an object storage needs an ObjectAccess.");
            }
            auto client = options.object->client(target);
            auto location = options.object->location(target);
            if (!client || !location) {
                return client ? location.error() : client.error();
            }
            auto removed = client.value()->delete_object(assets::ObjectAccess::key_of(location.value(), rel_path));
            if (!removed && removed.error().code != ErrorCode::not_found) {
                report.errors.push_back(rel_path + ": " + removed.error().message);
                continue;
            }
#else
            return fail(ErrorCode::unsupported, "This build has no object storages (dc_object).");
#endif
        } else if (options.remove_files) {
            if (root.empty()) {
                auto found = mount_root(store, host, target);
                if (!found) {
                    return found.error();
                }
                root = std::move(found.value());
            }
            const auto path = assets::join_root(root, rel_path);
            std::error_code ec;
            if (int_of(row.at(3)) != 0) {
                std::filesystem::remove_all(path, ec);
            } else {
                std::filesystem::remove(path, ec);
            }
            if (ec) {
                report.errors.push_back(rel_path + ": " + ec.message());
                continue;
            }
        }
        if (auto removed = store.remove_replica(replica); !removed) {
            return removed.error();
        }
        ++report.removed;
    }
    return report;
}

}  // namespace dc::backup
