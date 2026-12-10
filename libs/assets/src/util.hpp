// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers of the scan, the copier and the cache policy: times of files, the online root of a
/// mount, and transactions of a maximum size. Internal to dc_assets.

#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/db/connection.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

namespace dc::assets::detail {

using db::Value;

/// Gives the time now in milliseconds since 1970.
inline std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives an integer value, or 0 for NULL. Reals are truncated.
inline std::int64_t as_int(const Value& value) noexcept {
    if (const auto* i = std::get_if<std::int64_t>(&value)) {
        return *i;
    }
    if (const auto* d = std::get_if<double>(&value)) {
        return static_cast<std::int64_t>(*d);
    }
    return 0;
}

/// Gives a text value, or empty for NULL and other types.
inline std::string as_text(const Value& value) {
    if (const auto* s = std::get_if<std::string>(&value)) {
        return *s;
    }
    return {};
}

/// Converts the time of a file to seconds since 1970. The epoch of the file clock is different on
/// each system.
inline std::int64_t to_unix_seconds(std::filesystem::file_time_type time) {
#if defined(_MSC_VER)
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
    const auto system = std::chrono::file_clock::to_sys(time);
#endif
    return std::chrono::duration_cast<std::chrono::seconds>(system.time_since_epoch()).count();
}

/// Gives the size and the time (seconds since 1970) of a regular file, or no value when the file
/// does not exist or is not a regular file.
inline std::optional<std::pair<std::int64_t, std::int64_t>> stat_file(const std::filesystem::path& path) {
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
inline std::string ascii_lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

/// Gives the last name of a relative path without its extension, for a title.
inline std::string stem_of(std::string_view rel_path) {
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
inline Result<std::string> online_root(AssetStore& store, StorageId storage, HostId host) {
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

}  // namespace dc::assets::detail
