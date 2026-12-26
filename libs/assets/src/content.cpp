// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/assets/content.hpp"

#include <deckcast/assets/hash.hpp>
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "util.hpp"

namespace dc::assets {

namespace {

using text::trim;

using text::hex_digit_value;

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

/// Converts the hex digits of the hash to bytes, then to Base64.
std::string digest_header_value(std::string_view content_hash) {
    if (!is_blake3_text(content_hash)) {
        return {};
    }
    const std::string_view hex = content_hash.substr(blake3_prefix.size());
    std::array<u8, 32> bytes{};
    for (usize i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<u8>((hex_digit_value(hex[2 * i]) << 4) | hex_digit_value(hex[(2 * i) + 1]));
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
