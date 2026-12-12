// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Uploads to DeckCast Keep (asset storage spec, section 11, task 3): writes a new file to an ingest
/// storage with the copy steps of section 7.2, and makes the asset, its original file and the
/// replica.

#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace dc::assets {

class ObjectAccess;

/// What ingest_file() makes.
struct IngestRequest {
    std::string rel_path;           ///< The relative path on the ingest storage, for example "news/0900.flac".
    std::string title;              ///< The title of the asset. Empty: the name of the file without its extension.
    std::optional<AssetKind> kind;  ///< The kind. No value: from the extension, as a scan does.
    std::string media_type;         ///< The MIME type. Empty: from the extension, as a scan does.
    std::string expected_hash;      ///< Empty, or the content hash that the uploader sent. A different hash fails.
    s64 duration_ms{0};             ///< The length of audio or video, or 0.
};

/// The result of ingest_file().
struct IngestResult {
    AssetId asset{0};          ///< The new asset.
    FileId file{0};            ///< Its original file.
    ReplicaId replica{0};      ///< The replica on the ingest storage.
    s64 bytes{0};              ///< The size of the file.
    std::string content_hash;  ///< The BLAKE3 hash of the file.
};

/// Adds a local file as a new asset on an ingest storage. The steps are:
///
/// 1. Check the storage (it must have the purpose ingest and must not be read-only) and the relative
///    path (no replica may have it).
/// 2. Compute the hash of the source. When `expected_hash` is set, it must be the same.
/// 3. Write the file with put_storage_file(): through a part file on a disk storage, or as an upload
///    on an object storage (give `object`).
/// 4. In one transaction, add the asset, the original file and a present, verified replica.
///
/// When step 4 fails, the file is removed again. Errors: invalid_argument for a bad request or a
/// storage that is not an ingest storage; conflict for a path in use or a stop; parse for a
/// different hash; and the errors of put_storage_file().
[[nodiscard]] Result<IngestResult> ingest_file(AssetStore& store, HostId host, StorageId storage,
                                               const std::filesystem::path& source, const IngestRequest& request,
                                               ObjectAccess* object = nullptr, const CopyOptions& options = {});

}  // namespace dc::assets
