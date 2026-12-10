// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/assets/remote.hpp"

#include <deckcast/assets/content.hpp>
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <optional>
#include <system_error>
#include <vector>

#include "util.hpp"

namespace dc::assets {

namespace {

/// The suffix of a part file (spec 7.2).
constexpr std::string_view kPartSuffix = ".deckcast-part";

/// The first byte and the total size of a `Content-Range` header ("bytes a-b/total").
struct ContentRange {
    std::int64_t first{0};   ///< The first byte of the body.
    std::int64_t total{-1};  ///< The size of the file, or -1 for "*".
};

/// Reads a number from the start of a text and moves the text after it.
std::optional<std::int64_t> take_number(std::string_view& text) noexcept {
    std::int64_t value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || value < 0) {
        return std::nullopt;
    }
    text.remove_prefix(static_cast<std::size_t>(ptr - text.data()));
    return value;
}

/// Reads a `Content-Range` header. A header in a different form gives no value.
std::optional<ContentRange> parse_content_range(std::string_view header) {
    constexpr std::string_view unit = "bytes ";
    if (!header.starts_with(unit)) {
        return std::nullopt;
    }
    header.remove_prefix(unit.size());
    ContentRange out;
    const auto first = take_number(header);
    if (!first || !header.starts_with('-')) {
        return std::nullopt;
    }
    header.remove_prefix(1);
    if (!take_number(header) || !header.starts_with('/')) {
        return std::nullopt;
    }
    header.remove_prefix(1);
    out.first = *first;
    if (header == "*") {
        return out;
    }
    const auto total = take_number(header);
    if (!total || !header.empty()) {
        return std::nullopt;
    }
    out.total = *total;
    return out;
}

/// Hashes the bytes that a part file has. Gives its size, or no value when it cannot be read.
std::optional<std::int64_t> hash_part(const std::filesystem::path& part, Blake3& hash) {
    std::ifstream in(part, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::vector<char> buffer(1U << 20U);
    std::int64_t size = 0;
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto n = in.gcount();
        if (n <= 0) {
            break;
        }
        hash.update(std::string_view(buffer.data(), static_cast<std::size_t>(n)));
        size += n;
    }
    if (in.bad()) {
        return std::nullopt;
    }
    return size;
}

/// Tells if the cancel flag or the progress callback stops the copy.
bool stop_requested(const CopyOptions& options, std::int64_t done, std::int64_t total) {
    if (options.cancel != nullptr && options.cancel->load()) {
        return true;
    }
    return options.progress && !options.progress(done, total);
}

}  // namespace

/// Checks the job, makes room, downloads the ranges into the part file, checks the hash, renames.
Result<CopyResult> run_remote_copy(AssetStore& store, ReplicaId replica, HostId host, net::HttpClient& http,
                                   const RemoteSource& source, const CopyOptions& options) {
    if (source.url.empty() || source.range_bytes <= 0) {
        return Error{ErrorCode::invalid_argument, "The remote source needs a URL and a range size."};
    }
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
    if (file.value()->is_bundle) {
        return Error{ErrorCode::unsupported, "A bundle cannot be copied from Keep in this version."};
    }
    auto storage = store.find_storage(target.storage);
    if (!storage) {
        return storage.error();
    }
    if (!storage.value() || storage.value()->read_only) {
        return Error{ErrorCode::invalid_argument, "The target storage is missing or read-only."};
    }
    auto root = detail::online_root(store, target.storage, host);
    if (!root) {
        return root.error();
    }
    const std::filesystem::path destination = join_root(root.value(), target.rel_path);
    std::filesystem::path part = destination;
    part += path_from_utf8(kPartSuffix);
    const std::string& expected = file.value()->content_hash;
    std::int64_t total = file.value()->size > 0 ? file.value()->size : -1;

    CopyResult result;
    if ((storage.value()->purposes & purpose_cache) != 0U && total > 0) {
        auto room = make_room(store, target.storage, host, total, options.cache);
        if (!room) {
            return room.error();
        }
        result.evicted = room.value().removed;
        if (!room.value().enough) {
            return Error{ErrorCode::conflict,
                         "The cache has no room for the file, and it cannot remove more replicas."};
        }
    }
    if (auto set = store.set_replica_state(replica, ReplicaState::copying); !set) {
        return set.error();
    }
    // Sets the replica pending again after a failure. The part file stays for a later copy, unless
    // `drop_part` is true.
    auto back_to_pending = [&](Error error, bool drop_part) -> Result<CopyResult> {
        if (drop_part) {
            std::error_code ec;
            std::filesystem::remove(part, ec);
        }
        (void)store.set_replica_state(replica, ReplicaState::pending);
        return error;
    };
    std::error_code ec;
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec) {
        return back_to_pending(
            Error{ErrorCode::io, "Cannot make the folder of \"" + target.rel_path + "\": " + ec.message()}, false);
    }

    // Continue a part file of a stopped copy.
    Blake3 hash;
    std::int64_t offset = 0;
    if (const auto stat = detail::stat_file(part); stat && (total < 0 || stat->first <= total)) {
        if (const auto had = hash_part(part, hash)) {
            offset = *had;
        } else {
            hash.reset();
        }
    }
    if (offset == 0) {
        std::filesystem::remove(part, ec);
    }
    std::ofstream out(part, std::ios::binary | std::ios::app);
    if (!out) {
        return back_to_pending(Error{ErrorCode::io, "Cannot write \"" + path_to_utf8(part) + "\"."}, false);
    }

    bool checked_digest = false;
    while (total < 0 || offset < total) {
        if (stop_requested(options, offset, total)) {
            out.close();
            return back_to_pending(Error{ErrorCode::conflict, "The copy was stopped."}, false);
        }
        net::HttpRequest request;
        request.url = source.url;
        request.headers = source.headers;
        request.headers.emplace_back(
            "Range", "bytes=" + std::to_string(offset) + "-" + std::to_string(offset + source.range_bytes - 1));
        request.timeout = source.timeout;
        auto response = http.send(request);
        if (!response) {
            out.close();
            return back_to_pending(response.error(), false);
        }
        const auto& r = response.value();
        if (r.status == 416 && total < 0 && offset > 0) {
            break;  // The size was not known, and the part file has all of the file.
        }
        if (r.status == 404) {
            out.close();
            return back_to_pending(Error{ErrorCode::not_found, "Keep does not have the file."}, true);
        }
        if (r.status != 200 && r.status != 206) {
            out.close();
            return back_to_pending(
                Error{ErrorCode::io, "Keep answered with HTTP status " + std::to_string(r.status) + "."}, false);
        }
        if (!checked_digest) {
            if (const auto digest = parse_digest_header(r.header("Digest"));
                digest && !expected.empty() && *digest != expected) {
                out.close();
                return back_to_pending(Error{ErrorCode::parse, "Keep has a different version of the file."}, true);
            }
            checked_digest = true;
        }
        if (r.status == 200) {
            // The server sent the whole file: start again with this body.
            out.close();
            out.open(part, std::ios::binary | std::ios::trunc);
            hash.reset();
            offset = 0;
            total = static_cast<std::int64_t>(r.body.size());
        } else {
            const auto range = parse_content_range(r.header("Content-Range"));
            if (!range || range->first != offset) {
                out.close();
                return back_to_pending(Error{ErrorCode::parse, "Keep sent a range that was not asked for."}, false);
            }
            if (range->total >= 0) {
                total = range->total;
            }
            if (r.body.empty()) {
                out.close();
                return back_to_pending(Error{ErrorCode::parse, "Keep sent an empty range."}, false);
            }
        }
        out.write(r.body.data(), static_cast<std::streamsize>(r.body.size()));
        if (!out) {
            out.close();
            return back_to_pending(Error{ErrorCode::io, "Cannot write \"" + path_to_utf8(part) + "\"."}, false);
        }
        hash.update(std::string_view(r.body));
        offset += static_cast<std::int64_t>(r.body.size());
        if (r.status == 200) {
            break;
        }
    }
    out.close();
    if (!out) {
        return back_to_pending(Error{ErrorCode::io, "Cannot write \"" + path_to_utf8(part) + "\"."}, false);
    }
    if (total >= 0 && offset != total) {
        return back_to_pending(Error{ErrorCode::parse, "Keep sent more bytes than the size of the file."}, true);
    }
    const std::string got = hash.text();
    if (!expected.empty() && got != expected) {
        return back_to_pending(Error{ErrorCode::parse, "The copy from Keep has a different hash."}, true);
    }
    if (std::filesystem::is_directory(destination, ec)) {
        std::filesystem::remove_all(destination, ec);
    }
    std::filesystem::rename(part, destination, ec);
    if (ec) {
        return back_to_pending(Error{ErrorCode::io, "Cannot rename \"" + path_to_utf8(part) + "\": " + ec.message()},
                               true);
    }
    if (expected.empty()) {
        AssetFile updated = *file.value();
        updated.content_hash = got;
        updated.size = offset;
        if (auto written = store.update_file(updated); !written) {
            return back_to_pending(written.error(), false);
        }
    }
    const auto stat = detail::stat_file(destination);
    const std::int64_t mtime = stat ? stat->second : detail::now_ms() / 1000;
    if (auto set = store.set_replica_state(replica, ReplicaState::present, offset, mtime, detail::now_ms()); !set) {
        return set.error();
    }
    if (auto used = store.touch_replica(replica, detail::now_ms()); !used) {
        return used.error();
    }
    result.bytes = offset;
    return result;
}

}  // namespace dc::assets
