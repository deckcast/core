// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include "util.hpp"

namespace dc::assets {

namespace {

using detail::as_int;
using detail::as_text;
using detail::now_ms;
using detail::online_root;
using detail::to_unix_seconds;

/// The suffix of the part file of a copy that is not complete (spec 7.2).
constexpr std::string_view part_suffix = ".deckcast-part";

/// The prefix of the names that a bundle manifest skips.
constexpr std::string_view reserved_prefix = ".deckcast";

/// Gives the extension of the last name of a path with its dot, or empty.
std::string extension_of(std::string_view rel_path) {
    const auto slash = rel_path.rfind('/');
    const std::string_view name = slash == std::string_view::npos ? rel_path : rel_path.substr(slash + 1);
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        return {};
    }
    return std::string(name.substr(dot));
}

/// Gives the relative path of the asset form: "<asset uuid>/<role>", "-<name>" for a named file,
/// and the extension.
std::string asset_path(std::string_view asset_uuid, const AssetFile& file, std::string_view extension) {
    std::string out(asset_uuid);
    out += '/';
    out += to_string(file.role);
    if (!file.name.empty()) {
        out += '-';
        out += file.name;
    }
    out += extension;
    return out;
}

/// Gives the path of the part file of a destination.
std::filesystem::path part_of(const std::filesystem::path& destination) {
    std::filesystem::path out = destination;
    out += std::string(part_suffix);
    return out;
}

/// The result of one copy from one source.
enum class Outcome : std::uint8_t {
    copied,      ///< The copy is complete.
    bad_source,  ///< The hash of the copy differs from the hash of the file.
    failed,      ///< A read or a write failed.
    cancelled,   ///< The cancel flag or the progress callback stopped the copy.
};

/// Copies one regular file to a destination and computes its hash. Gives the outcome and a message.
Outcome copy_regular(const std::filesystem::path& from, const std::filesystem::path& to, const CopyOptions& options,
                     std::int64_t& done, std::int64_t total, std::string& hash, std::string& message) {
    std::ifstream in(from, std::ios::binary);
    if (!in) {
        message = "Cannot open \"" + path_to_utf8(from) + "\".";
        return Outcome::failed;
    }
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!out) {
        message = "Cannot write \"" + path_to_utf8(to) + "\".";
        return Outcome::failed;
    }
    std::vector<char> buffer(std::max<std::size_t>(options.buffer_bytes, 4096));
    Blake3 hasher;
    while (in) {
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            return Outcome::cancelled;
        }
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) {
            break;
        }
        hasher.update(std::as_bytes(std::span<const char>(buffer.data(), got)));
        out.write(buffer.data(), static_cast<std::streamsize>(got));
        if (!out) {
            message = "Cannot write \"" + path_to_utf8(to) + "\": the disk can be full.";
            return Outcome::failed;
        }
        done += static_cast<std::int64_t>(got);
        if (options.progress && !options.progress(done, total)) {
            return Outcome::cancelled;
        }
    }
    if (in.bad()) {
        message = "Cannot read \"" + path_to_utf8(from) + "\".";
        return Outcome::failed;
    }
    out.close();
    if (!out) {
        message = "Cannot close \"" + path_to_utf8(to) + "\".";
        return Outcome::failed;
    }
    hash = hasher.text();
    return Outcome::copied;
}

/// One file of a bundle.
struct BundleEntry {
    std::string rel_path;        ///< The path below the bundle, in the normal form.
    std::filesystem::path path;  ///< The absolute path.
    std::int64_t size{0};        ///< The size in bytes.
};

/// Lists the regular files below a bundle folder, sorted by relative path.
Result<std::vector<BundleEntry>> bundle_files(const std::filesystem::path& folder) {
    std::error_code ec;
    if (!std::filesystem::is_directory(folder, ec)) {
        return Error{ErrorCode::not_found, "The bundle folder \"" + path_to_utf8(folder) + "\" does not exist."};
    }
    std::vector<BundleEntry> out;
    std::filesystem::recursive_directory_iterator it(folder, ec);
    if (ec) {
        return Error{ErrorCode::io, "Cannot read the bundle \"" + path_to_utf8(folder) + "\": " + ec.message()};
    }
    for (; it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            return Error{ErrorCode::io, "Cannot read the bundle \"" + path_to_utf8(folder) + "\": " + ec.message()};
        }
        const std::string name = path_to_utf8(it->path().filename());
        std::error_code type_ec;
        if (name.starts_with(reserved_prefix)) {
            if (it->is_directory(type_ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(type_ec)) {
            continue;
        }
        auto rel = relative_to_root(folder, it->path());
        if (!rel) {
            return rel.error();
        }
        std::error_code size_ec;
        const auto size = it->file_size(size_ec);
        if (size_ec) {
            return Error{ErrorCode::io, "Cannot read the size of \"" + rel.value() + "\"."};
        }
        out.push_back(BundleEntry{std::move(rel).value(), it->path(), static_cast<std::int64_t>(size)});
    }
    std::sort(out.begin(), out.end(),
              [](const BundleEntry& a, const BundleEntry& b) { return a.rel_path < b.rel_path; });
    return out;
}

/// Adds one line of a manifest.
void add_manifest_line(std::string& manifest, const std::string& rel_path, std::int64_t size, const std::string& hash) {
    manifest += rel_path;
    manifest += '\t';
    manifest += std::to_string(size);
    manifest += '\t';
    manifest += hash;
    manifest += '\n';
}

/// Copies a bundle folder to a part folder. Gives the outcome, the bytes and the manifest hash.
Outcome copy_bundle(const std::filesystem::path& from, const std::filesystem::path& to, const CopyOptions& options,
                    std::int64_t& done, std::int64_t total, std::string& hash, std::string& message) {
    auto files = bundle_files(from);
    if (!files) {
        message = files.error().message;
        return Outcome::failed;
    }
    std::error_code ec;
    std::filesystem::remove_all(to, ec);
    std::filesystem::create_directories(to, ec);
    if (ec) {
        message = "Cannot make \"" + path_to_utf8(to) + "\": " + ec.message();
        return Outcome::failed;
    }
    std::string manifest;
    for (const auto& entry : files.value()) {
        const auto target = to / path_from_utf8(entry.rel_path);
        std::filesystem::create_directories(target.parent_path(), ec);
        if (ec) {
            message = "Cannot make the folder of \"" + entry.rel_path + "\": " + ec.message();
            return Outcome::failed;
        }
        std::string file_hash;
        const Outcome one = copy_regular(entry.path, target, options, done, total, file_hash, message);
        if (one != Outcome::copied) {
            return one;
        }
        add_manifest_line(manifest, entry.rel_path, entry.size, file_hash);
        std::error_code time_ec;
        const auto time = std::filesystem::last_write_time(entry.path, time_ec);
        if (!time_ec) {
            std::filesystem::last_write_time(target, time, time_ec);
        }
    }
    Blake3 hasher;
    hasher.update(manifest);
    hash = hasher.text();
    return Outcome::copied;
}

/// Gives the bytes of a source: the size of a file, or the sum of the files of a bundle.
std::int64_t source_bytes(const std::filesystem::path& path, bool bundle) {
    std::error_code ec;
    if (!bundle) {
        const auto size = std::filesystem::file_size(path, ec);
        return ec ? 0 : static_cast<std::int64_t>(size);
    }
    auto files = bundle_files(path);
    if (!files) {
        return 0;
    }
    std::int64_t total = 0;
    for (const auto& f : files.value()) {
        total += f.size;
    }
    return total;
}

/// Removes a part file or a part folder, and ignores errors.
void remove_part(const std::filesystem::path& part) {
    std::error_code ec;
    std::filesystem::remove_all(part, ec);
}

/// Replaces the destination with the part: removes an old file or folder at the destination first.
Result<void> commit_part(const std::filesystem::path& part, const std::filesystem::path& destination) {
    std::error_code ec;
    if (std::filesystem::is_directory(destination, ec)) {
        std::filesystem::remove_all(destination, ec);
    }
    std::filesystem::rename(part, destination, ec);
    if (ec) {
        return Error{ErrorCode::io, "Cannot rename \"" + path_to_utf8(part) + "\": " + ec.message()};
    }
    return {};
}

/// Tells if a storage is a cache.
bool is_cache(const Storage& storage) noexcept {
    return (storage.purposes & purpose_cache) != 0;
}

/// Checks that the disk of a root has the bytes free, with the minimum free space of the policy when
/// the storage is a cache.
bool has_space(const std::filesystem::path& root, std::int64_t needed, const CachePolicy* policy) {
    std::error_code ec;
    const auto space = std::filesystem::space(root, ec);
    if (ec) {
        return true;  // The space is not known: the write itself fails when the disk is full.
    }
    std::int64_t keep = 0;
    if (policy != nullptr) {
        keep = std::max(policy->min_free_bytes,
                        static_cast<std::int64_t>(policy->min_free_fraction * static_cast<double>(space.capacity)));
    }
    return static_cast<std::int64_t>(space.available) - needed >= keep;
}

}  // namespace

/// Reads the files, their assets and the replicas, then writes the plan in one transaction.
Result<CopyPlan> plan_copies(AssetStore& store, StorageId target, std::span<const FileId> files,
                             const PlanOptions& options) {
    auto storage = store.find_storage(target);
    if (!storage) {
        return storage.error();
    }
    if (!storage.value()) {
        return Error{ErrorCode::not_found, "The target storage does not exist."};
    }
    if (storage.value()->read_only) {
        return Error{ErrorCode::invalid_argument, "The target storage is read-only."};
    }
    const bool asset_form =
        options.path == CopyPath::asset || (options.path == CopyPath::automatic && is_cache(*storage.value()));
    auto t = db::Transaction::begin(store.connection());
    if (!t) {
        return t.error();
    }
    CopyPlan plan;
    for (const FileId id : files) {
        auto file = store.find_file(id);
        if (!file) {
            return file.error();
        }
        if (!file.value()) {
            return Error{ErrorCode::not_found, "The file " + std::to_string(id) + " does not exist."};
        }
        auto replicas = store.replicas(id);
        if (!replicas) {
            return replicas.error();
        }
        const Replica* on_target = nullptr;
        for (const auto& r : replicas.value()) {
            if (r.storage == target) {
                on_target = &r;
            }
        }
        if (on_target != nullptr && on_target->state == ReplicaState::present) {
            if (options.pin_until_ms > 0) {
                if (auto pinned = store.pin_replica(on_target->id, options.pin_until_ms); !pinned) {
                    return pinned.error();
                }
            }
            plan.present.push_back(id);
            continue;
        }
        auto sources = store.sources(id);
        if (!sources) {
            return sources.error();
        }
        std::erase_if(sources.value(), [&](const Replica& r) { return r.storage == target; });
        if (sources.value().empty()) {
            plan.no_source.push_back(id);
            continue;
        }
        CopyJob job;
        job.file = id;
        job.size = file.value()->size;
        job.bundle = file.value()->is_bundle;
        if (on_target != nullptr) {
            job.replica = on_target->id;
            job.rel_path = on_target->rel_path;
            if (on_target->state != ReplicaState::pending && on_target->state != ReplicaState::copying) {
                if (auto set = store.set_replica_state(on_target->id, ReplicaState::pending); !set) {
                    return set.error();
                }
            }
        } else {
            const std::string& source_path = sources.value().front().rel_path;
            std::string rel_path;
            bool use_asset = asset_form;
            if (!use_asset) {
                auto used = store.find_replica(target, source_path);
                if (!used) {
                    return used.error();
                }
                use_asset = used.value().has_value();
                rel_path = source_path;
            }
            if (use_asset) {
                auto asset = store.find_asset(file.value()->asset);
                if (!asset) {
                    return asset.error();
                }
                if (!asset.value()) {
                    return Error{ErrorCode::not_found, "The asset of the file does not exist."};
                }
                rel_path = asset_path(asset.value()->uuid, *file.value(),
                                      file.value()->is_bundle ? std::string{} : extension_of(source_path));
            }
            Replica replica;
            replica.file = id;
            replica.storage = target;
            replica.rel_path = rel_path;
            replica.size = file.value()->size;
            replica.state = ReplicaState::pending;
            auto added = store.add_replica(replica);
            if (!added) {
                return added.error();
            }
            job.replica = added.value();
            job.rel_path = std::move(rel_path);
        }
        if (options.pin_until_ms > 0) {
            if (auto pinned = store.pin_replica(job.replica, options.pin_until_ms); !pinned) {
                return pinned.error();
            }
        }
        plan.jobs.push_back(std::move(job));
    }
    if (auto committed = t.value().commit(); !committed) {
        return committed.error();
    }
    return plan;
}

/// Reads the replicas of the cache, then removes the candidates one by one until there is room.
Result<RoomReport> make_room(AssetStore& store, StorageId storage, HostId host, std::int64_t needed_bytes,
                             const CachePolicy& policy) {
    auto found = store.find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    auto root = online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    const std::filesystem::path root_path = path_from_utf8(root.value());
    const std::int64_t quota = found.value()->quota_bytes;
    auto sizes = store.connection().query(
        "SELECT file_size FROM asset_replica WHERE storage_id = ? AND state IN (1, 4, 5, 6)", {storage});
    if (!sizes) {
        return sizes.error();
    }
    RoomReport report;
    for (const auto& row : sizes.value().rows) {
        report.used_bytes += as_int(row[0]);
    }
    auto enough = [&] {
        const bool quota_ok = quota <= 0 || report.used_bytes + needed_bytes <= quota;
        return quota_ok && has_space(root_path, needed_bytes, &policy);
    };
    if (enough()) {
        return report;
    }
    auto candidates = store.connection().query(
        "SELECT r.id, r.rel_path, r.file_size, r.state, "
        "(SELECT COUNT(*) FROM asset_replica o WHERE o.file_id = r.file_id AND o.id <> r.id AND o.state = 1) "
        "FROM asset_replica r WHERE r.storage_id = ? AND r.state IN (1, 5, 6) AND r.pinned_until_ms <= ? "
        "ORDER BY CASE WHEN r.state = 6 THEN 0 ELSE 1 END, r.last_used_ms, r.id",
        {storage, now_ms()});
    if (!candidates) {
        return candidates.error();
    }
    for (const auto& row : candidates.value().rows) {
        const auto state = static_cast<ReplicaState>(as_int(row[3]));
        const std::int64_t others = as_int(row[4]);
        if (state != ReplicaState::corrupt && others == 0) {
            continue;  // The only readable copy of the file.
        }
        const ReplicaId id = as_int(row[0]);
        // The row goes first, so that no host resolves a file that is about to go.
        if (auto removed = store.remove_replica(id); !removed) {
            return removed.error();
        }
        std::error_code ec;
        std::filesystem::remove_all(join_root(root.value(), as_text(row[1])), ec);
        ++report.removed;
        report.freed_bytes += as_int(row[2]);
        report.used_bytes -= as_int(row[2]);
        if (enough()) {
            return report;
        }
    }
    report.enough = enough();
    return report;
}

/// Checks the job, makes room, then tries each source until one copy succeeds.
Result<CopyResult> run_copy(AssetStore& store, ReplicaId replica, HostId host, const CopyOptions& options) {
    auto found = store.find_replica(replica);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The replica does not exist."};
    }
    const Replica target = *found.value();
    if (target.state != ReplicaState::pending && target.state != ReplicaState::copying) {
        return Error{ErrorCode::conflict, "The replica has no planned copy."};
    }
    auto file = store.find_file(target.file);
    if (!file) {
        return file.error();
    }
    if (!file.value()) {
        return Error{ErrorCode::not_found, "The file of the replica does not exist."};
    }
    auto storage = store.find_storage(target.storage);
    if (!storage) {
        return storage.error();
    }
    if (!storage.value() || storage.value()->read_only) {
        return Error{ErrorCode::invalid_argument, "The target storage is missing or read-only."};
    }
    auto root = online_root(store, target.storage, host);
    if (!root) {
        return root.error();
    }
    auto sources = store.resolve_all(target.file, host);
    if (!sources) {
        return sources.error();
    }
    std::erase_if(sources.value(), [&](const Resolved& r) { return r.storage == target.storage; });
    if (sources.value().empty()) {
        return Error{ErrorCode::not_found, "The host can read no replica of the file."};
    }

    const bool bundle = file.value()->is_bundle;
    const std::filesystem::path destination = join_root(root.value(), target.rel_path);
    const std::filesystem::path part = part_of(destination);
    CopyResult result;
    const std::int64_t needed = std::max(file.value()->size, source_bytes(sources.value().front().path, bundle));
    if (is_cache(*storage.value())) {
        auto room = make_room(store, target.storage, host, needed, options.cache);
        if (!room) {
            return room.error();
        }
        result.evicted = room.value().removed;
        if (!room.value().enough) {
            return Error{ErrorCode::conflict,
                         "The cache has no room for the file, and it cannot remove more replicas."};
        }
    } else if (!has_space(path_from_utf8(root.value()), needed, nullptr)) {
        return Error{ErrorCode::io, "The target storage has not enough free space."};
    }
    if (auto set = store.set_replica_state(replica, ReplicaState::copying); !set) {
        return set.error();
    }
    // Sets the replica pending again after a failure, and keeps the first error.
    auto back_to_pending = [&](Error error) -> Result<CopyResult> {
        remove_part(part);
        (void)store.set_replica_state(replica, ReplicaState::pending);
        return error;
    };
    std::error_code ec;
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec) {
        return back_to_pending(
            Error{ErrorCode::io, "Cannot make the folder of \"" + target.rel_path + "\": " + ec.message()});
    }
    const std::string& expected = file.value()->content_hash;
    for (const auto& source : sources.value()) {
        std::int64_t done = 0;
        const std::int64_t total = source_bytes(source.path, bundle);
        std::string hash;
        std::string message;
        const Outcome outcome = bundle ? copy_bundle(source.path, part, options, done, total, hash, message)
                                       : copy_regular(source.path, part, options, done, total, hash, message);
        if (outcome == Outcome::cancelled) {
            return back_to_pending(Error{ErrorCode::conflict, "The copy was stopped."});
        }
        if (outcome == Outcome::failed) {
            remove_part(part);
            result.warnings.push_back(message);
            continue;
        }
        if (!expected.empty() && hash != expected) {
            remove_part(part);
            result.warnings.push_back("The copy of \"" + path_to_utf8(source.path) + "\" has a different hash.");
            if (auto bad = store.set_replica_state(source.replica, ReplicaState::corrupt); !bad) {
                return back_to_pending(bad.error());
            }
            continue;
        }
        // The time of the source, then the final name.
        std::int64_t mtime = 0;
        std::error_code time_ec;
        const auto source_time = std::filesystem::last_write_time(source.path, time_ec);
        if (!time_ec) {
            mtime = to_unix_seconds(source_time);
            std::filesystem::last_write_time(part, source_time, time_ec);
        }
        if (auto committed = commit_part(part, destination); !committed) {
            return back_to_pending(committed.error());
        }
        if (expected.empty()) {
            AssetFile updated = *file.value();
            updated.content_hash = hash;
            if (updated.size == 0) {
                updated.size = done;
            }
            if (auto written = store.update_file(updated); !written) {
                return back_to_pending(written.error());
            }
        }
        if (auto set = store.set_replica_state(replica, ReplicaState::present, done, mtime, now_ms()); !set) {
            return set.error();
        }
        if (auto used = store.touch_replica(replica, now_ms()); !used) {
            return used.error();
        }
        result.source = source.storage;
        result.bytes = done;
        return result;
    }
    std::string reasons;
    for (const auto& w : result.warnings) {
        reasons += ' ';
        reasons += w;
    }
    return back_to_pending(Error{ErrorCode::io, "No source of the file could be copied." + reasons});
}

/// Runs each job, and stops only when the cancel flag is set.
Result<CopiesReport> run_copies(AssetStore& store, std::span<const CopyJob> jobs, HostId host,
                                const CopyOptions& options) {
    CopiesReport report;
    for (const auto& job : jobs) {
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            report.cancelled = true;
            break;
        }
        auto copied = run_copy(store, job.replica, host, options);
        if (copied) {
            ++report.copied;
            report.bytes += copied.value().bytes;
            report.evicted += copied.value().evicted;
            continue;
        }
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            report.cancelled = true;
            break;
        }
        ++report.failed;
        report.errors.push_back("\"" + job.rel_path + "\": " + copied.error().message);
    }
    return report;
}

/// Hashes each file of the bundle and builds the manifest lines.
Result<std::string> bundle_manifest(const std::filesystem::path& folder, const HashOptions& options) {
    auto files = bundle_files(folder);
    if (!files) {
        return files.error();
    }
    std::string manifest;
    for (const auto& entry : files.value()) {
        auto hash = hash_file(entry.path, options);
        if (!hash) {
            return hash.error();
        }
        add_manifest_line(manifest, entry.rel_path, entry.size, hash.value());
    }
    return manifest;
}

/// Hashes the manifest.
Result<std::string> bundle_hash(const std::filesystem::path& folder, const HashOptions& options) {
    auto manifest = bundle_manifest(folder, options);
    if (!manifest) {
        return manifest.error();
    }
    Blake3 hasher;
    hasher.update(manifest.value());
    return hasher.text();
}

}  // namespace dc::assets
