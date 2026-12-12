// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Copies from DeckCast Keep over HTTP (asset storage spec, section 11, task 2). A host that cannot
/// mount the storages of a file (for example an engine in a different building) gets the file from
/// Keep, and writes it to its own storage with the copy steps of section 7.2. Only when
/// DC_ASSETS_WITH_NET is 1.

#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/net/http.hpp>

#include <chrono>
#include <cstdint>
#include <string>

namespace dc::assets {

/// The size of one range of a remote copy: 8 MiB.
inline constexpr s64 remote_range_bytes = 8LL << 20;

/// Where the content of a file is on Keep.
struct RemoteSource {
    std::string url;                            ///< The complete URL of the content of the file. Keep defines its form.
    net::Fields headers;                        ///< Extra request headers, for example the authorization of the host.
    s64 range_bytes{remote_range_bytes};        ///< The size of one range request.
    std::chrono::milliseconds timeout{120000};  ///< The longest time for one range request.
};

/// Copies a file from Keep to its pending replica on a storage that the host mounts. The replica must
/// be pending (for example from plan_copies()). The steps are:
///
/// 1. On a cache storage, make_room() makes room for the file with the cache policy.
/// 2. GET the URL in ranges with the `Range` header, and append each range to
///    "<rel_path>.deckcast-part". A part file of a stopped copy is kept and continued. A server that
///    sends the whole file (status 200) to the first request is also accepted.
/// 3. When the response has a `Digest` header with a BLAKE3 hash, it must be the content hash of the
///    file. Then the hash of the data must be the content hash.
/// 4. Rename the part file, and set the replica present and verified.
///
/// On failure the replica is pending again. A different hash removes the part file and gives parse.
/// An HTTP status of 400 or more gives io (404 gives not_found). A stop gives conflict.
[[nodiscard]] Result<CopyResult> run_remote_copy(AssetStore& store, ReplicaId replica, HostId host,
                                                 net::HttpClient& http, const RemoteSource& source,
                                                 const CopyOptions& options = {});

}  // namespace dc::assets
