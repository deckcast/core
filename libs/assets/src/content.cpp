// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/assets/content.hpp"

#include <deckcast/assets/hash.hpp>
#include <deckcast/base/crypto.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <vector>

#include "util.hpp"

namespace dc::assets {

namespace {

/// Removes spaces and tabs at the two ends of a text.
std::string_view trim(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

/// Reads a whole text as a number that is not negative. Other text gives no value.
std::optional<std::int64_t> read_number(std::string_view text) noexcept {
    if (text.empty()) {
        return std::nullopt;
    }
    std::int64_t value = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || value < 0) {
        return std::nullopt;
    }
    return value;
}

/// Gives the value of one hex digit, or -1.
int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

/// Makes the content of a disk replica.
Result<FileContent> content_of(AssetStore& store, const AssetFile& file, ReplicaId replica, bool object) {
    auto found = store.find_replica(replica);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The replica does not exist."};
    }
    FileContent out;
    out.file = file.id;
    out.replica = replica;
    out.storage = found.value()->storage;
    out.rel_path = found.value()->rel_path;
    out.object = object;
    out.size = file.size > 0 ? file.size : found.value()->size;
    out.content_hash = file.content_hash;
    out.media_type = file.media_type;
    return out;
}

}  // namespace

/// Takes the first disk replica of resolve_all(), else a present object replica of a mounted storage.
Result<FileContent> find_content(AssetStore& store, FileId file, HostId host, ObjectAccess* object) {
    auto found = store.find_file(file);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The file does not exist."};
    }
    if (found.value()->is_bundle) {
        return Error{ErrorCode::unsupported, "A bundle is a folder and has no single content."};
    }
    auto disks = store.resolve_all(file, host);
    if (!disks) {
        return disks.error();
    }
    if (!disks.value().empty()) {
        return content_of(store, *found.value(), disks.value().front().replica, false);
    }
    if (object != nullptr) {
        auto sources = store.sources(file);
        if (!sources) {
            return sources.error();
        }
        auto mounts = store.mounts(host);
        if (!mounts) {
            return mounts.error();
        }
        for (const auto& r : sources.value()) {
            if (r.state != ReplicaState::present) {
                continue;
            }
            auto storage = store.find_storage(r.storage);
            if (!storage) {
                return storage.error();
            }
            if (!storage.value() || storage.value()->kind != StorageKind::object) {
                continue;
            }
            const bool mounted = std::any_of(mounts.value().begin(), mounts.value().end(), [&](const Mount& m) {
                return m.storage == r.storage && m.enabled && m.state != MountState::offline &&
                       m.state != MountState::mismatch;
            });
            if (mounted) {
                return content_of(store, *found.value(), r.id, true);
            }
        }
    }
    return Error{ErrorCode::not_found, "The host can read no replica of the file."};
}

/// Reads "bytes=" and one range; refuses lists and bad syntax.
Result<std::optional<ByteRange>> parse_range_header(std::string_view header, std::int64_t size) {
    header = trim(header);
    if (header.empty()) {
        return std::optional<ByteRange>{};
    }
    constexpr std::string_view unit = "bytes=";
    if (header.size() < unit.size() || detail::ascii_lower(header.substr(0, unit.size())) != unit) {
        return Error{ErrorCode::invalid_argument, "The range unit is not bytes."};
    }
    const std::string_view spec = trim(header.substr(unit.size()));
    if (spec.find(',') != std::string_view::npos) {
        return Error{ErrorCode::invalid_argument, "More than one range is not supported."};
    }
    const auto dash = spec.find('-');
    if (dash == std::string_view::npos) {
        return Error{ErrorCode::invalid_argument, "The range has no \"-\"."};
    }
    const std::string_view first_text = trim(spec.substr(0, dash));
    const std::string_view last_text = trim(spec.substr(dash + 1));
    if (first_text.empty()) {
        // A suffix: the last n bytes.
        const auto n = read_number(last_text);
        if (!n) {
            return Error{ErrorCode::invalid_argument, "The suffix range is not a number."};
        }
        if (*n == 0 || size == 0) {
            return Error{ErrorCode::conflict, "The range is not satisfiable."};
        }
        const std::int64_t length = std::min(*n, size);
        return std::optional<ByteRange>{ByteRange{size - length, length}};
    }
    const auto first = read_number(first_text);
    if (!first) {
        return Error{ErrorCode::invalid_argument, "The first byte of the range is not a number."};
    }
    std::int64_t last = size - 1;
    if (!last_text.empty()) {
        const auto value = read_number(last_text);
        if (!value || *value < *first) {
            return Error{ErrorCode::invalid_argument, "The last byte of the range is not valid."};
        }
        last = std::min(*value, size - 1);
    }
    if (*first >= size) {
        return Error{ErrorCode::conflict, "The range is not satisfiable."};
    }
    return std::optional<ByteRange>{ByteRange{*first, last - *first + 1}};
}

/// Writes "bytes <first>-<last>/<size>".
std::string content_range_value(const ByteRange& range, std::int64_t size) {
    return "bytes " + std::to_string(range.offset) + "-" + std::to_string(range.offset + range.length - 1) + "/" +
           std::to_string(size);
}

/// Converts the hex digits of the hash to bytes, then to Base64.
std::string digest_header_value(std::string_view content_hash) {
    if (!is_blake3_text(content_hash)) {
        return {};
    }
    const std::string_view hex = content_hash.substr(blake3_prefix.size());
    std::array<std::uint8_t, 32> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<std::uint8_t>((hex_value(hex[2 * i]) << 4) | hex_value(hex[(2 * i) + 1]));
    }
    return "blake3=" + to_base64(bytes);
}

/// Finds the "blake3=" entry of the list and converts its Base64 value to the hash text.
std::optional<std::string> parse_digest_header(std::string_view header) {
    while (!header.empty()) {
        const auto comma = header.find(',');
        const std::string_view entry = trim(header.substr(0, comma));
        header = comma == std::string_view::npos ? std::string_view{} : header.substr(comma + 1);
        const auto equals = entry.find('=');
        if (equals == std::string_view::npos || detail::ascii_lower(trim(entry.substr(0, equals))) != "blake3") {
            continue;
        }
        auto bytes = from_base64(trim(entry.substr(equals + 1)));
        if (!bytes || bytes->size() != 32) {
            return std::nullopt;
        }
        return std::string(blake3_prefix) + to_hex(*bytes);
    }
    return std::nullopt;
}

}  // namespace dc::assets
