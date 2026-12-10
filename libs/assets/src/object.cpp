// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "util.hpp"

#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/object.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/storage_files.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/object/credentials.hpp>
#include <deckcast/object/crypto.hpp>

#include <algorithm>
#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace dc::assets {

using detail::as_int;
using detail::as_text;
using detail::Batcher;
using detail::now_ms;
using detail::stat_file;
using detail::stem_of;

namespace {

/// The suffix of the part file of a copy that is not complete (spec 7.2).
constexpr std::string_view part_suffix = ".deckcast-part";

/// The prefix of the names that a scan skips: the marker and the files of DeckCast.
constexpr std::string_view skip_prefix = ".deckcast";

/// Gives the SHA-256 of a part in Base64, as the S3 client sends it.
std::string to_base64_sha256(std::string_view data) {
    return object::to_base64(object::sha256(data));
}

/// Gives the view of bytes as text.
std::string_view as_view(const std::vector<char>& data, std::size_t size) {
    return {data.data(), size};
}

/// Tells if a cancel flag is set.
bool cancelled(const std::atomic<bool>* cancel) {
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

/// Tells if a relative path has a name that starts with ".deckcast".
bool is_deckcast_name(std::string_view rel_path) {
    std::size_t pos = 0;
    while (pos <= rel_path.size()) {
        const auto end = std::min(rel_path.find('/', pos), rel_path.size());
        if (rel_path.substr(pos, end - pos).starts_with(skip_prefix)) {
            return true;
        }
        pos = end + 1;
    }
    return false;
}

/// Gives the BLAKE3 hash of the metadata of an object, or an empty string.
std::string metadata_hash(const object::ObjectInfo& info) {
    for (const auto& [name, value] : info.metadata) {
        if (name == blake3_metadata && is_blake3_text(value)) {
            return value;
        }
    }
    return {};
}

/// Reads an object in ranges and gives its BLAKE3 hash. Gives conflict when the cancel flag stops it.
Result<std::string> hash_object(object::S3Client& client, const std::string& key, std::int64_t size,
                                const std::atomic<bool>* cancel) {
    Blake3 hash;
    for (std::int64_t offset = 0; offset < size; offset += object::s3_range_bytes) {
        if (cancelled(cancel)) {
            return Error{ErrorCode::conflict, "The hash was stopped."};
        }
        auto part = client.get_object(key, offset, std::min(object::s3_range_bytes, size - offset));
        if (!part) {
            return part.error();
        }
        if (part.value().empty()) {
            return Error{ErrorCode::io, "The object \"" + key + "\" is shorter than its size."};
        }
        hash.update(std::string_view(part.value()));
    }
    return hash.text();
}

/// The client, the location and the marker of an object storage whose mount is online now.
struct OnlineObject {
    object::S3Client* client{nullptr};  ///< The client of the storage.
    ObjectStore location;               ///< The location.
    Storage storage;                    ///< The storage.
};

/// Reads the marker object, and gives the state of the mount with a message.
std::pair<MountState, std::string> marker_state(object::S3Client& client, const ObjectStore& location,
                                                const Storage& storage) {
    auto text = client.get_object(ObjectAccess::key_of(location, marker_file_name));
    if (!text) {
        return {MountState::offline, text.error().message};
    }
    auto marker = parse_marker(text.value());
    if (!marker) {
        return {MountState::offline, marker.error().message};
    }
    if (marker.value().storage_uuid != storage.uuid) {
        return {MountState::mismatch, "The bucket " + location.bucket + " has the marker of the storage " +
                                          marker.value().storage_uuid + ", not " + storage.uuid + "."};
    }
    return {MountState::online, {}};
}

/// Gives the client of an object storage after a check of its marker. A marker that is missing or of
/// a different storage gives ErrorCode::io.
Result<OnlineObject> online_object(AssetStore& store, ObjectAccess& access, StorageId storage) {
    auto found = store.find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    auto client = access.client(storage);
    if (!client) {
        return client.error();
    }
    auto location = access.location(storage);
    if (!location) {
        return location.error();
    }
    const auto [state, message] = marker_state(*client.value(), location.value(), *found.value());
    if (state != MountState::online) {
        return Error{ErrorCode::io, "The object storage \"" + found.value()->name + "\" is offline: " + message};
    }
    return OnlineObject{client.value(), location.value(), *found.value()};
}

/// Reads up to a count of bytes from a stream into a buffer. Gives the count that it read.
std::size_t read_some(std::ifstream& in, std::vector<char>& buffer, std::size_t count) {
    if (buffer.size() < count) {
        buffer.resize(count);
    }
    in.read(buffer.data(), static_cast<std::streamsize>(count));
    return static_cast<std::size_t>(in.gcount());
}

/// The outcome of one copy from one source.
enum class Outcome : std::uint8_t {
    done,       ///< The copy is complete.
    failed,     ///< This source failed. Try the next one.
    corrupt,    ///< The source has a different hash. Mark it corrupt and try the next one.
    cancelled,  ///< The cancel flag or the progress stopped the copy.
};

/// The result of an upload from one source.
struct Upload {
    Outcome outcome{Outcome::failed};
    std::string message;
    std::string hash;
    std::int64_t bytes{0};
};

/// Tells if the progress or the cancel flag stops a copy.
bool stop_requested(const CopyOptions& options, std::int64_t done, std::int64_t total) {
    if (cancelled(options.cancel)) {
        return true;
    }
    return options.progress && !options.progress(done, total);
}

/// Uploads one disk file to a key: one PUT, or a multipart upload that continues a stopped one.
Upload upload_file(object::S3Client& client, const ObjectStore& location, const std::string& key,
                   const std::filesystem::path& source, std::int64_t size, const std::string& expected,
                   const AssetFile& file, const CopyOptions& options, std::int64_t part_bytes) {
    Upload out;
    std::ifstream in(source, std::ios::binary);
    if (!in) {
        out.message = "Cannot open \"" + path_to_utf8(source) + "\".";
        return out;
    }
    object::PutOptions put;
    put.content_type = file.media_type.empty() ? std::string("application/octet-stream") : file.media_type;
    put.storage_class = location.storage_class;
    put.encryption = location.encryption;
    if (!expected.empty()) {
        put.metadata = {{std::string(blake3_metadata), expected}};
    }
    const std::size_t step = std::max<std::size_t>(options.buffer_bytes, 64U * 1024U);
    Blake3 hash;
    std::vector<char> buffer;

    // Reads one part of the file in steps, with the hash and the progress. Gives false to stop.
    std::string part;
    auto read_part = [&](std::int64_t length) -> Outcome {
        part.clear();
        part.reserve(static_cast<std::size_t>(length));
        while (static_cast<std::int64_t>(part.size()) < length) {
            const std::size_t want = std::min<std::size_t>(step, static_cast<std::size_t>(length) - part.size());
            const std::size_t got = read_some(in, buffer, want);
            if (got == 0) {
                out.message = "The file \"" + path_to_utf8(source) + "\" is shorter than its size.";
                return Outcome::failed;
            }
            hash.update(as_view(buffer, got));
            part.append(buffer.data(), got);
            out.bytes += static_cast<std::int64_t>(got);
            if (stop_requested(options, out.bytes, size)) {
                return Outcome::cancelled;
            }
        }
        return Outcome::done;
    };

    if (size <= part_bytes) {
        if (const auto read = read_part(size); read != Outcome::done) {
            out.outcome = read;
            return out;
        }
        out.hash = hash.text();
        if (!expected.empty() && out.hash != expected) {
            out.outcome = Outcome::corrupt;
            out.message = "The copy of \"" + path_to_utf8(source) + "\" has a different hash.";
            return out;
        }
        if (expected.empty()) {
            put.metadata = {{std::string(blake3_metadata), out.hash}};
        }
        auto written = client.put_object(key, part, put);
        if (!written) {
            out.message = written.error().message;
            return out;
        }
        out.outcome = Outcome::done;
        return out;
    }

    // A multipart upload. The metadata is set when the upload starts, so the hash must be known.
    const std::int64_t parts = (size + part_bytes - 1) / part_bytes;
    if (parts > object::s3_max_parts) {
        out.message = "The file is larger than an object storage upload permits.";
        return out;
    }
    if (expected.empty()) {
        out.message = "A large file needs its hash before an upload.";
        return out;
    }
    std::string upload_id;
    std::vector<object::UploadedPart> have;
    if (auto uploads = client.list_multipart_uploads(key); uploads) {
        for (const auto& upload : uploads.value()) {
            if (upload.key == key) {
                upload_id = upload.upload_id;
            }
        }
    }
    if (!upload_id.empty()) {
        auto listed = client.list_parts(key, upload_id);
        if (listed) {
            have = std::move(listed).value();
        } else {
            upload_id.clear();
        }
    }
    if (upload_id.empty()) {
        auto started = client.create_multipart_upload(key, put);
        if (!started) {
            out.message = started.error().message;
            return out;
        }
        upload_id = started.value();
    }
    std::vector<object::UploadedPart> done;
    for (std::int64_t number = 1; number <= parts; ++number) {
        const std::int64_t length = std::min(part_bytes, size - (number - 1) * part_bytes);
        if (const auto read = read_part(length); read != Outcome::done) {
            out.outcome = read;
            return out;  // The upload stays, so that a later copy continues it.
        }
        const std::string checksum = to_base64_sha256(part);
        const auto old = std::find_if(have.begin(), have.end(), [&](const object::UploadedPart& p) {
            return p.number == number && p.size == length &&
                   (p.checksum_sha256.empty() || !location.checksums || p.checksum_sha256 == checksum);
        });
        if (old != have.end()) {
            done.push_back(*old);
            continue;
        }
        auto sent = client.upload_part(key, upload_id, static_cast<int>(number), part);
        if (!sent) {
            out.message = sent.error().message;
            return out;
        }
        done.push_back(sent.value());
    }
    out.hash = hash.text();
    if (out.hash != expected) {
        (void)client.abort_multipart_upload(key, upload_id);
        out.outcome = Outcome::corrupt;
        out.message = "The copy of \"" + path_to_utf8(source) + "\" has a different hash.";
        return out;
    }
    auto completed = client.complete_multipart_upload(key, upload_id, done);
    if (!completed) {
        out.message = completed.error().message;
        return out;
    }
    out.outcome = Outcome::done;
    return out;
}

/// Gives the path of the part file of a destination.
std::filesystem::path part_of(const std::filesystem::path& destination) {
    auto part = destination;
    part += path_from_utf8(part_suffix);
    return part;
}

/// The result of a download from one object source.
struct Download {
    Outcome outcome{Outcome::failed};
    std::string message;
    std::string hash;
    std::int64_t bytes{0};
    std::int64_t modified_ms{0};
};

/// Downloads an object to a part file in ranges. It continues a part file of a stopped copy.
Download download_object(object::S3Client& client, const std::string& key, const std::filesystem::path& part,
                         const CopyOptions& options) {
    Download out;
    auto info = client.head_object(key);
    if (!info) {
        out.message = info.error().message;
        return out;
    }
    const std::int64_t size = info.value().size;
    out.modified_ms = info.value().modified_ms;
    Blake3 hash;
    std::int64_t offset = 0;
    // Continue a part file: hash the bytes that it has, and keep them.
    if (const auto existing = stat_file(part); existing && existing->first <= size) {
        std::ifstream old(part, std::ios::binary);
        std::vector<char> buffer;
        while (old) {
            const std::size_t got = read_some(old, buffer, 1U << 20U);
            if (got == 0) {
                break;
            }
            hash.update(as_view(buffer, got));
            offset += static_cast<std::int64_t>(got);
        }
    } else {
        std::error_code ec;
        std::filesystem::remove(part, ec);
    }
    std::ofstream file(part, std::ios::binary | std::ios::app);
    if (!file) {
        out.message = "Cannot write \"" + path_to_utf8(part) + "\".";
        return out;
    }
    out.bytes = offset;
    while (offset < size) {
        if (stop_requested(options, offset, size)) {
            out.outcome = Outcome::cancelled;
            return out;
        }
        auto range = client.get_object(key, offset, std::min(object::s3_range_bytes, size - offset));
        if (!range) {
            out.message = range.error().message;
            return out;
        }
        if (range.value().empty()) {
            out.message = "The object \"" + key + "\" is shorter than its size.";
            return out;
        }
        file.write(range.value().data(), static_cast<std::streamsize>(range.value().size()));
        if (!file) {
            out.message = "Cannot write \"" + path_to_utf8(part) + "\".";
            return out;
        }
        hash.update(std::string_view(range.value()));
        offset += static_cast<std::int64_t>(range.value().size());
        out.bytes = offset;
    }
    file.close();
    if (!file) {
        out.message = "Cannot write \"" + path_to_utf8(part) + "\".";
        return out;
    }
    out.hash = hash.text();
    out.outcome = Outcome::done;
    return out;
}

/// Sets the time of a file from milliseconds since 1970.
void set_file_time(const std::filesystem::path& path, std::int64_t ms) {
    const auto system_time = std::chrono::system_clock::time_point{std::chrono::milliseconds{ms}};
    std::error_code ec;
#if defined(_MSC_VER)
    std::filesystem::last_write_time(path, std::chrono::clock_cast<std::chrono::file_clock>(system_time), ec);
#else
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::from_sys(system_time), ec);
#endif
}

/// Gives the storage of a replica after the checks of a copy target.
Result<std::pair<Replica, AssetFile>> copy_job_of(AssetStore& store, ReplicaId replica) {
    auto found = store.find_replica(replica);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The replica does not exist."};
    }
    if (found.value()->state != ReplicaState::pending && found.value()->state != ReplicaState::copying) {
        return Error{ErrorCode::conflict, "The replica has no planned copy."};
    }
    auto file = store.find_file(found.value()->file);
    if (!file) {
        return file.error();
    }
    if (!file.value()) {
        return Error{ErrorCode::not_found, "The file of the replica does not exist."};
    }
    return std::make_pair(*found.value(), *file.value());
}

/// Gives the message of all warnings.
std::string reasons_of(const std::vector<std::string>& warnings) {
    std::string reasons;
    for (const auto& w : warnings) {
        reasons += ' ';
        reasons += w;
    }
    return reasons;
}

/// Copies a file from a disk source to a pending replica on an object storage.
Result<CopyResult> copy_to_object(AssetStore& store, ObjectAccess& access, const Replica& target, AssetFile file,
                                  const CopyOptions& options) {
    if (file.is_bundle) {
        return Error{ErrorCode::unsupported, "A bundle cannot be copied to an object storage yet."};
    }
    auto online = online_object(store, access, target.storage);
    if (!online) {
        return online.error();
    }
    if (online.value().storage.read_only) {
        return Error{ErrorCode::invalid_argument, "The target storage is read-only."};
    }
    auto sources = store.resolve_all(target.file, access.host());
    if (!sources) {
        return sources.error();
    }
    std::erase_if(sources.value(), [&](const Resolved& r) { return r.storage == target.storage; });
    if (sources.value().empty()) {
        return Error{ErrorCode::not_found, "The host can read no disk replica of the file."};
    }
    if (auto set = store.set_replica_state(target.id, ReplicaState::copying); !set) {
        return set.error();
    }
    auto back_to_pending = [&](Error error) -> Result<CopyResult> {
        (void)store.set_replica_state(target.id, ReplicaState::pending);
        return error;
    };
    const std::string key = ObjectAccess::key_of(online.value().location, target.rel_path);
    const std::int64_t part_bytes = std::max<std::int64_t>(access.options().part_bytes, std::int64_t{5} << 20U);
    CopyResult result;
    for (const auto& source : sources.value()) {
        const auto stat = stat_file(source.path);
        if (!stat) {
            result.warnings.push_back("\"" + path_to_utf8(source.path) + "\" is not a file.");
            continue;
        }
        std::string expected = file.content_hash;
        if (expected.empty() && stat->first > part_bytes) {
            HashOptions hash_options;
            hash_options.cancel = options.cancel;
            auto hashed = hash_file(source.path, hash_options);
            if (!hashed) {
                if (hashed.error().code == ErrorCode::conflict) {
                    return back_to_pending(Error{ErrorCode::conflict, "The copy was stopped."});
                }
                result.warnings.push_back(hashed.error().message);
                continue;
            }
            expected = hashed.value();
        }
        auto upload = upload_file(*online.value().client, online.value().location, key, source.path, stat->first,
                                  expected, file, options, part_bytes);
        if (upload.outcome == Outcome::cancelled) {
            return back_to_pending(Error{ErrorCode::conflict, "The copy was stopped."});
        }
        if (upload.outcome == Outcome::corrupt) {
            result.warnings.push_back(upload.message);
            if (auto bad = store.set_replica_state(source.replica, ReplicaState::corrupt); !bad) {
                return back_to_pending(bad.error());
            }
            continue;
        }
        if (upload.outcome == Outcome::failed) {
            result.warnings.push_back(upload.message);
            continue;
        }
        auto info = online.value().client->head_object(key);
        if (!info) {
            return back_to_pending(info.error());
        }
        if (file.content_hash.empty() || file.size == 0) {
            file.content_hash = upload.hash;
            file.size = upload.bytes;
            if (auto written = store.update_file(file); !written) {
                return back_to_pending(written.error());
            }
        }
        if (auto set = store.set_replica_state(target.id, ReplicaState::present, info.value().size,
                                               info.value().modified_ms / 1000, now_ms());
            !set) {
            return set.error();
        }
        result.source = source.storage;
        result.bytes = upload.bytes;
        return result;
    }
    return back_to_pending(
        Error{ErrorCode::io, "No source of the file could be copied." + reasons_of(result.warnings)});
}

/// Copies a file from an object storage to a pending replica on a disk of the host.
Result<CopyResult> copy_from_object(AssetStore& store, ObjectAccess& access, const Replica& target, AssetFile file,
                                    const CopyOptions& options) {
    if (file.is_bundle) {
        return Error{ErrorCode::unsupported, "A bundle cannot be copied from an object storage yet."};
    }
    auto root = detail::online_root(store, target.storage, access.host());
    if (!root) {
        return root.error();
    }
    auto storage = store.find_storage(target.storage);
    if (!storage) {
        return storage.error();
    }
    if (!storage.value() || storage.value()->read_only) {
        return Error{ErrorCode::invalid_argument, "The target storage is missing or read-only."};
    }
    auto sources = store.sources(target.file);
    if (!sources) {
        return sources.error();
    }
    CopyResult result;
    if ((storage.value()->purposes & purpose_cache) != 0) {
        auto room = make_room(store, target.storage, access.host(), file.size, options.cache);
        if (!room) {
            return room.error();
        }
        result.evicted = room.value().removed;
        if (!room.value().enough) {
            return Error{ErrorCode::conflict,
                         "The cache has no room for the file, and it cannot remove more replicas."};
        }
    }
    if (auto set = store.set_replica_state(target.id, ReplicaState::copying); !set) {
        return set.error();
    }
    const std::filesystem::path destination = join_root(root.value(), target.rel_path);
    const std::filesystem::path part = part_of(destination);
    auto back_to_pending = [&](Error error, bool keep_part) -> Result<CopyResult> {
        if (!keep_part) {
            std::error_code ec;
            std::filesystem::remove(part, ec);
        }
        (void)store.set_replica_state(target.id, ReplicaState::pending);
        return error;
    };
    std::error_code ec;
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec) {
        return back_to_pending(
            Error{ErrorCode::io, "Cannot make the folder of \"" + target.rel_path + "\": " + ec.message()}, false);
    }
    for (const auto& source : sources.value()) {
        auto source_storage = store.find_storage(source.storage);
        if (!source_storage || !source_storage.value() || source_storage.value()->kind != StorageKind::object) {
            continue;
        }
        auto online = online_object(store, access, source.storage);
        if (!online) {
            result.warnings.push_back(online.error().message);
            continue;
        }
        const std::string key = ObjectAccess::key_of(online.value().location, source.rel_path);
        auto download = download_object(*online.value().client, key, part, options);
        if (download.outcome == Outcome::cancelled) {
            // The part file stays, so that a later copy continues it.
            return back_to_pending(Error{ErrorCode::conflict, "The copy was stopped."}, true);
        }
        if (download.outcome == Outcome::failed) {
            result.warnings.push_back(download.message);
            continue;
        }
        if (!file.content_hash.empty() && download.hash != file.content_hash) {
            std::filesystem::remove(part, ec);
            result.warnings.push_back("The object \"" + key + "\" has a different hash.");
            if (auto bad = store.set_replica_state(source.id, ReplicaState::corrupt); !bad) {
                return back_to_pending(bad.error(), false);
            }
            continue;
        }
        set_file_time(part, download.modified_ms);
        std::filesystem::remove(destination, ec);
        std::filesystem::rename(part, destination, ec);
        if (ec) {
            return back_to_pending(
                Error{ErrorCode::io, "Cannot rename the part file of \"" + target.rel_path + "\": " + ec.message()},
                false);
        }
        if (file.content_hash.empty()) {
            file.content_hash = download.hash;
            if (file.size == 0) {
                file.size = download.bytes;
            }
            if (auto written = store.update_file(file); !written) {
                return back_to_pending(written.error(), false);
            }
        }
        const auto stat = stat_file(destination);
        if (auto set = store.set_replica_state(target.id, ReplicaState::present, download.bytes,
                                               stat ? stat->second : download.modified_ms / 1000, now_ms());
            !set) {
            return set.error();
        }
        if (auto used = store.touch_replica(target.id, now_ms()); !used) {
            return used.error();
        }
        result.source = source.storage;
        result.bytes = download.bytes;
        return result;
    }
    return back_to_pending(
        Error{ErrorCode::io, "No object source of the file could be copied." + reasons_of(result.warnings)}, false);
}

}  // namespace

/// Keeps the store, the HTTP client, the host and the settings.
ObjectAccess::ObjectAccess(AssetStore& store, net::HttpClient& http, HostId host, ObjectAccessOptions options)
    : store_(store), http_(http), host_(host), options_(std::move(options)) {}

/// Gives the prefix and the path.
std::string ObjectAccess::key_of(const ObjectStore& location, std::string_view rel_path) {
    return location.prefix + std::string(rel_path);
}

/// Reads the storage, its location, the mount of the host and the keys, then makes the client.
Result<object::S3Client*> ObjectAccess::client(StorageId storage) {
    if (const auto it = clients_.find(storage); it != clients_.end()) {
        return it->second.client.get();
    }
    auto found = store_.find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    if (found.value()->kind != StorageKind::object) {
        return Error{ErrorCode::invalid_argument,
                     "The storage \"" + found.value()->name + "\" is not an object storage."};
    }
    auto location = store_.find_object_store(storage);
    if (!location) {
        return location.error();
    }
    if (!location.value()) {
        return Error{ErrorCode::not_found, "The object storage \"" + found.value()->name + "\" has no location."};
    }
    auto mounts = store_.mounts(host_);
    if (!mounts) {
        return mounts.error();
    }
    const auto mount = std::find_if(mounts.value().begin(), mounts.value().end(),
                                    [&](const Mount& m) { return m.storage == storage && m.enabled; });
    if (mount == mounts.value().end()) {
        return Error{ErrorCode::not_found,
                     "The host has no enabled mount of the object storage \"" + found.value()->name + "\"."};
    }
    auto keys = options_.credentials ? options_.credentials(mount->root) : object::load_credentials(mount->root);
    if (!keys) {
        return keys.error();
    }
    const ObjectStore& l = *location.value();
    object::S3Location s3{l.endpoint, l.region, l.bucket, l.path_style, l.checksums, l.conditional_writes};
    Entry entry{l, std::make_unique<object::S3Client>(http_, std::move(s3), std::move(keys).value(), options_.s3)};
    auto* client = entry.client.get();
    clients_.emplace(storage, std::move(entry));
    return client;
}

/// Gives the location that client() read.
Result<ObjectStore> ObjectAccess::location(StorageId storage) {
    auto made = client(storage);
    if (!made) {
        return made.error();
    }
    return clients_.at(storage).location;
}

/// Reads the marker object of each object mount, then records the states.
Result<std::vector<MountCheck>> check_object_mounts(AssetStore& store, ObjectAccess& access) {
    auto mounts = store.mounts(access.host());
    if (!mounts) {
        return mounts.error();
    }
    std::vector<MountCheck> checks;
    for (const auto& mount : mounts.value()) {
        if (!mount.enabled) {
            continue;
        }
        auto storage = store.find_storage(mount.storage);
        if (!storage) {
            return storage.error();
        }
        if (!storage.value() || storage.value()->kind != StorageKind::object) {
            continue;
        }
        MountCheck check;
        check.storage = mount.storage;
        auto client = access.client(mount.storage);
        auto location = client ? access.location(mount.storage) : Result<ObjectStore>(client.error());
        if (!client || !location) {
            check.state = MountState::offline;
            check.message = client ? location.error().message : client.error().message;
        } else {
            auto [state, message] = marker_state(*client.value(), location.value(), *storage.value());
            check.state = state;
            check.message = std::move(message);
        }
        checks.push_back(std::move(check));
    }
    if (auto recorded = store.record_mount_checks(access.host(), checks); !recorded) {
        return recorded.error();
    }
    return checks;
}

/// Writes the marker object only when no object has its key, then checks a marker that was there.
Result<void> prepare_object_root(AssetStore& store, ObjectAccess& access, StorageId storage) {
    auto found = store.find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    auto client = access.client(storage);
    if (!client) {
        return client.error();
    }
    auto location = access.location(storage);
    if (!location) {
        return location.error();
    }
    auto volume = store.volume_uuid_of(storage);
    if (!volume) {
        return volume.error();
    }
    const std::string key = ObjectAccess::key_of(location.value(), marker_file_name);
    const std::string json = marker_json(found.value()->uuid, found.value()->name, volume.value());
    object::PutOptions put;
    put.content_type = "application/json";
    put.if_none_match = true;
    auto written = client.value()->put_object(key, json, put);
    if (written) {
        return {};
    }
    if (written.error().code != ErrorCode::conflict) {
        return written.error();
    }
    auto text = client.value()->get_object(key);
    if (!text) {
        return text.error();
    }
    auto marker = parse_marker(text.value());
    if (!marker) {
        return Error{ErrorCode::conflict, "The bucket has a marker object that is not correct."};
    }
    if (marker.value().storage_uuid != found.value()->uuid) {
        return Error{ErrorCode::conflict,
                     "The bucket has the marker of the storage " + marker.value().storage_uuid + "."};
    }
    if (marker.value().volume_uuid != volume.value()) {
        // The same storage in a different volume: write the marker again with the volume.
        put.if_none_match = false;
        auto again = client.value()->put_object(key, json, put);
        if (!again) {
            return again.error();
        }
    }
    return {};
}

/// Lists the keys, compares them with the replicas, then marks the replicas that it did not see.
Result<ScanReport> scan_object_storage(AssetStore& store, ObjectAccess& access, StorageId storage,
                                       const ScanOptions& options) {
    auto online = online_object(store, access, storage);
    if (!online) {
        return online.error();
    }
    object::S3Client& client = *online.value().client;
    const std::string& prefix = online.value().location.prefix;
    ScanReport report;

    // The complete list first, so that a failure changes nothing.
    std::vector<object::ObjectInfo> objects;
    std::string token;
    do {
        auto page = client.list_objects(prefix, token);
        if (!page) {
            return page.error();
        }
        for (auto& info : page.value().objects) {
            objects.push_back(std::move(info));
        }
        token = page.value().truncated ? page.value().next_token : std::string();
        if (options.progress && !options.progress(static_cast<std::int64_t>(objects.size()), 0)) {
            report.cancelled = true;
            return report;
        }
    } while (!token.empty());

    struct Row {
        ReplicaId id;
        FileId file;
        std::int64_t size;
        std::int64_t mtime;
        ReplicaState state;
    };
    std::unordered_map<std::string, Row> replicas;
    {
        auto rows = store.connection().query(
            "SELECT id, file_id, rel_path, file_size, file_mtime, state FROM asset_replica WHERE storage_id = ?",
            {storage});
        if (!rows) {
            return rows.error();
        }
        for (const auto& row : rows.value().rows) {
            replicas.emplace(as_text(row[2]), Row{as_int(row[0]), as_int(row[1]), as_int(row[3]), as_int(row[4]),
                                                  static_cast<ReplicaState>(as_int(row[5]))});
        }
    }
    // Gives the hash of a file of the store, or an empty string.
    auto file_hash = [&store](FileId id) -> std::string {
        auto file = store.find_file(id);
        return (file && file.value()) ? file.value()->content_hash : std::string();
    };

    Batcher batcher(store, options.batch_rows);
    std::unordered_set<std::string> seen;
    std::int64_t done = 0;
    const auto total = static_cast<std::int64_t>(objects.size());
    for (const auto& info : objects) {
        ++done;
        const std::string rel = info.key.substr(prefix.size());
        if (rel.empty() || is_deckcast_name(rel)) {
            continue;
        }
        if (!is_valid_rel_path(rel)) {
            report.warnings.push_back("The key \"" + info.key + "\" is not a valid relative path.");
            continue;
        }
        ++report.files;
        seen.insert(rel);
        const std::int64_t mtime = info.modified_ms / 1000;
        if (auto started = batcher.before(); !started) {
            return started.error();
        }
        const auto it = replicas.find(rel);
        if (it != replicas.end()) {
            const Row& r = it->second;
            if (r.state == ReplicaState::pending || r.state == ReplicaState::copying) {
                continue;
            }
            if (info.size == r.size && mtime == r.mtime) {
                if (r.state == ReplicaState::missing) {
                    if (auto set = store.set_replica_state(r.id, ReplicaState::present); !set) {
                        return set.error();
                    }
                    ++report.restored;
                } else {
                    ++report.unchanged;
                }
            } else if (options.hash) {
                auto hash = hash_object(client, info.key, info.size, nullptr);
                if (!hash) {
                    return hash.error();
                }
                const std::string expected = file_hash(r.file);
                const bool same = expected.empty() || expected == hash.value();
                if (auto set = store.set_replica_state(r.id, same ? ReplicaState::present : ReplicaState::corrupt,
                                                       info.size, mtime, now_ms());
                    !set) {
                    return set.error();
                }
                ++(same ? report.restored : report.corrupt);
            } else {
                if (auto set = store.set_replica_state(r.id, ReplicaState::changed, info.size, mtime); !set) {
                    return set.error();
                }
                ++report.changed;
            }
        } else if (options.register_new) {
            std::string hash;
            if (auto head = client.head_object(info.key); head) {
                hash = metadata_hash(head.value());
            }
            if (hash.empty() && options.hash) {
                auto computed = hash_object(client, info.key, info.size, nullptr);
                if (!computed) {
                    return computed.error();
                }
                hash = computed.value();
            }
            const auto [kind, media_type] = kind_of_path(rel);
            Asset asset;
            asset.kind = kind;
            asset.title = stem_of(rel);
            auto asset_id = store.add_asset(asset);
            if (!asset_id) {
                return asset_id.error();
            }
            AssetFile file;
            file.asset = asset_id.value();
            file.media_type = media_type;
            file.size = info.size;
            file.content_hash = hash;
            auto file_id = store.add_file(file);
            if (!file_id) {
                return file_id.error();
            }
            Replica replica;
            replica.file = file_id.value();
            replica.storage = storage;
            replica.rel_path = rel;
            replica.size = info.size;
            replica.mtime = mtime;
            replica.verified_ms = hash.empty() ? 0 : now_ms();
            if (auto added = store.add_replica(replica); !added) {
                return added.error();
            }
            ++report.registered;
        } else {
            report.new_files.push_back(rel);
            continue;
        }
        auto committed = batcher.after();
        if (!committed) {
            return committed.error();
        }
        if (committed.value() && options.progress && !options.progress(done, total)) {
            report.cancelled = true;
            if (auto finished = batcher.finish(); !finished) {
                return finished.error();
            }
            return report;
        }
    }
    if (auto finished = batcher.finish(); !finished) {
        return finished.error();
    }

    // A second check of the marker before replicas become missing (spec 5.2).
    const auto [state, message] = marker_state(client, online.value().location, online.value().storage);
    if (state != MountState::online) {
        report.warnings.push_back("The storage went offline during the scan; no replica became missing: " + message);
        return report;
    }
    for (const auto& [rel, r] : replicas) {
        if (seen.contains(rel) || (r.state != ReplicaState::present && r.state != ReplicaState::changed &&
                                   r.state != ReplicaState::corrupt)) {
            continue;
        }
        if (auto started = batcher.before(); !started) {
            return started.error();
        }
        if (auto set = store.set_replica_state(r.id, ReplicaState::missing); !set) {
            return set.error();
        }
        ++report.missing;
        if (auto committed = batcher.after(); !committed) {
            return committed.error();
        }
    }
    if (auto finished = batcher.finish(); !finished) {
        return finished.error();
    }
    return report;
}

/// Finds the kind of the target, then uploads, downloads, or calls run_copy().
Result<CopyResult> run_object_copy(AssetStore& store, ObjectAccess& access, ReplicaId replica,
                                   const CopyOptions& options) {
    auto job = copy_job_of(store, replica);
    if (!job) {
        return job.error();
    }
    const auto& [target, file] = job.value();
    auto storage = store.find_storage(target.storage);
    if (!storage) {
        return storage.error();
    }
    if (!storage.value()) {
        return Error{ErrorCode::not_found, "The target storage does not exist."};
    }
    if (storage.value()->kind == StorageKind::object) {
        return copy_to_object(store, access, target, file, options);
    }
    auto disk_sources = store.resolve_all(target.file, access.host());
    if (!disk_sources) {
        return disk_sources.error();
    }
    std::erase_if(disk_sources.value(), [&](const Resolved& r) { return r.storage == target.storage; });
    if (!disk_sources.value().empty()) {
        return run_copy(store, replica, access.host(), options);
    }
    return copy_from_object(store, access, target, file, options);
}

/// Runs each job, and stops only when the cancel flag is set.
Result<CopiesReport> run_object_copies(AssetStore& store, ObjectAccess& access, std::span<const CopyJob> jobs,
                                       const CopyOptions& options) {
    CopiesReport report;
    for (const auto& job : jobs) {
        if (cancelled(options.cancel)) {
            report.cancelled = true;
            break;
        }
        auto copied = run_object_copy(store, access, job.replica, options);
        if (copied) {
            ++report.copied;
            report.bytes += copied.value().bytes;
            report.evicted += copied.value().evicted;
            continue;
        }
        if (copied.error().code == ErrorCode::conflict && cancelled(options.cancel)) {
            report.cancelled = true;
            break;
        }
        ++report.failed;
        report.errors.push_back(job.rel_path + ": " + copied.error().message);
    }
    return report;
}

/// Lists the uploads below the prefix and stops the old ones.
Result<std::int64_t> clean_object_uploads(AssetStore& store, ObjectAccess& access, StorageId storage,
                                          std::int64_t started_before_ms) {
    (void)store;
    auto client = access.client(storage);
    if (!client) {
        return client.error();
    }
    auto location = access.location(storage);
    if (!location) {
        return location.error();
    }
    auto uploads = client.value()->list_multipart_uploads(location.value().prefix);
    if (!uploads) {
        return uploads.error();
    }
    std::int64_t stopped = 0;
    for (const auto& upload : uploads.value()) {
        if (upload.initiated_ms >= started_before_ms) {
            continue;
        }
        if (auto aborted = client.value()->abort_multipart_upload(upload.key, upload.upload_id);
            !aborted && aborted.error().code != ErrorCode::not_found) {
            return aborted.error();
        }
        ++stopped;
    }
    return stopped;
}

/// Checks the replica and its storage, then signs a read URL.
Result<std::string> presign_replica(AssetStore& store, ObjectAccess& access, ReplicaId replica,
                                    std::chrono::seconds expires) {
    auto found = store.find_replica(replica);
    if (!found) {
        return found.error();
    }
    if (!found.value() || found.value()->state != ReplicaState::present) {
        return Error{ErrorCode::not_found, "The replica does not exist or is not present."};
    }
    auto client = access.client(found.value()->storage);
    if (!client) {
        return client.error();
    }
    auto location = access.location(found.value()->storage);
    if (!location) {
        return location.error();
    }
    return client.value()->presign_get(ObjectAccess::key_of(location.value(), found.value()->rel_path), expires);
}

namespace detail {

/// Hashes the file, then uploads it with the steps of a copy.
Result<std::int64_t> put_object_file(AssetStore& store, ObjectAccess& access, StorageId storage,
                                     const std::string& rel_path, const std::filesystem::path& source,
                                     const CopyOptions& options) {
    auto online = online_object(store, access, storage);
    if (!online) {
        return online.error();
    }
    const auto stat = stat_file(source);
    if (!stat) {
        return Error{ErrorCode::not_found, "The file \"" + path_to_utf8(source) + "\" does not exist."};
    }
    HashOptions hash_options;
    hash_options.cancel = options.cancel;
    auto expected = hash_file(source, hash_options);
    if (!expected) {
        return expected.error();
    }
    AssetFile file;
    file.media_type = "application/octet-stream";
    const std::int64_t part_bytes = std::max<std::int64_t>(access.options().part_bytes, std::int64_t{5} << 20U);
    const std::string key = ObjectAccess::key_of(online.value().location, rel_path);
    auto upload = upload_file(*online.value().client, online.value().location, key, source, stat->first,
                              expected.value(), file, options, part_bytes);
    switch (upload.outcome) {
        case Outcome::done: return upload.bytes > 0 ? upload.bytes : stat->first;
        case Outcome::cancelled: return Error{ErrorCode::conflict, "The copy was stopped."};
        case Outcome::corrupt: return Error{ErrorCode::io, upload.message};
        case Outcome::failed: break;
    }
    return Error{ErrorCode::io, upload.message};
}

/// Downloads the object to a part file, compares the hash of its metadata, then renames the part.
Result<std::int64_t> get_object_file(AssetStore& store, ObjectAccess& access, StorageId storage,
                                     const std::string& rel_path, const std::filesystem::path& destination,
                                     const CopyOptions& options) {
    auto online = online_object(store, access, storage);
    if (!online) {
        return online.error();
    }
    const std::string key = ObjectAccess::key_of(online.value().location, rel_path);
    auto info = online.value().client->head_object(key);
    if (!info) {
        return info.error();
    }
    std::error_code ec;
    std::filesystem::create_directories(destination.parent_path(), ec);
    const auto part = part_of(destination);
    std::filesystem::remove(part, ec);
    auto download = download_object(*online.value().client, key, part, options);
    if (download.outcome == Outcome::cancelled) {
        std::filesystem::remove(part, ec);
        return Error{ErrorCode::conflict, "The copy was stopped."};
    }
    if (download.outcome != Outcome::done) {
        std::filesystem::remove(part, ec);
        return Error{ErrorCode::io, download.message};
    }
    const auto expected = metadata_hash(info.value());
    if (!expected.empty() && expected != download.hash) {
        std::filesystem::remove(part, ec);
        return Error{ErrorCode::parse, "The object \"" + key + "\" has a different hash."};
    }
    std::filesystem::remove(destination, ec);
    std::filesystem::rename(part, destination, ec);
    if (ec) {
        std::filesystem::remove(part, ec);
        return Error{ErrorCode::io, "Cannot rename the part file of \"" + path_to_utf8(destination) + "\"."};
    }
    return download.bytes;
}

/// Lists the keys below the folder, page by page, and gives their relative paths.
Result<std::vector<StorageFile>> list_object_files(AssetStore& store, ObjectAccess& access, StorageId storage,
                                                   const std::string& folder) {
    auto online = online_object(store, access, storage);
    if (!online) {
        return online.error();
    }
    const std::string base = ObjectAccess::key_of(online.value().location, "");
    const std::string prefix = base + (folder.empty() ? std::string{} : folder + "/");
    std::vector<StorageFile> out;
    std::string token;
    do {
        auto page = online.value().client->list_objects(prefix, token);
        if (!page) {
            return page.error();
        }
        for (const auto& o : page.value().objects) {
            if (!o.key.starts_with(base)) {
                continue;
            }
            std::string rel = o.key.substr(base.size());
            const auto slash = rel.rfind('/');
            const std::string name = slash == std::string::npos ? rel : rel.substr(slash + 1);
            if (name.starts_with(".deckcast") || name.ends_with(part_suffix)) {
                continue;
            }
            out.push_back({std::move(rel), o.size, o.modified_ms});
        }
        token = page.value().truncated ? page.value().next_token : std::string{};
    } while (!token.empty());
    std::sort(out.begin(), out.end(),
              [](const StorageFile& a, const StorageFile& b) { return a.rel_path < b.rel_path; });
    return out;
}

/// Deletes the object.
Result<void> remove_object_file(AssetStore& store, ObjectAccess& access, StorageId storage,
                                const std::string& rel_path) {
    auto online = online_object(store, access, storage);
    if (!online) {
        return online.error();
    }
    return online.value().client->delete_object(ObjectAccess::key_of(online.value().location, rel_path));
}

/// Reads the head of the object. A missing object gives no value.
Result<std::optional<StorageFile>> stat_object_file(AssetStore& store, ObjectAccess& access, StorageId storage,
                                                    const std::string& rel_path) {
    auto online = online_object(store, access, storage);
    if (!online) {
        return online.error();
    }
    auto info = online.value().client->head_object(ObjectAccess::key_of(online.value().location, rel_path));
    if (!info) {
        if (info.error().code == ErrorCode::not_found) {
            return std::optional<StorageFile>{};
        }
        return info.error();
    }
    return std::optional<StorageFile>{StorageFile{rel_path, info.value().size, info.value().modified_ms}};
}

/// Reads a range of the object with one GET.
Result<std::string> read_object_range(AssetStore& store, ObjectAccess& access, StorageId storage,
                                      const std::string& rel_path, std::int64_t offset, std::int64_t length) {
    auto online = online_object(store, access, storage);
    if (!online) {
        return online.error();
    }
    return online.value().client->get_object(ObjectAccess::key_of(online.value().location, rel_path), offset, length);
}

}  // namespace detail

}  // namespace dc::assets
