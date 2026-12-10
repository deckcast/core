// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/assets/ingest.hpp"

#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/storage_files.hpp>
#include <deckcast/db/connection.hpp>

#include <utility>

#include "util.hpp"

namespace dc::assets {

namespace {

/// Checks the storage of an ingest: it exists, has the purpose ingest and is writable.
Result<void> check_ingest_storage(AssetStore& store, StorageId storage) {
    auto found = store.find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    if ((found.value()->purposes & purpose_ingest) == 0U) {
        return Error{ErrorCode::invalid_argument,
                     "The storage \"" + found.value()->name + "\" is not an ingest storage."};
    }
    if (found.value()->read_only) {
        return Error{ErrorCode::invalid_argument, "The storage \"" + found.value()->name + "\" is read-only."};
    }
    return {};
}

/// Adds the asset, its original file and the present replica in one transaction.
Result<IngestResult> add_rows(AssetStore& store, StorageId storage, const std::string& rel_path,
                              const IngestRequest& request, const std::string& hash, std::int64_t bytes,
                              std::int64_t mtime_s) {
    auto [kind, media_type] = kind_of_path(rel_path);
    auto transaction = db::Transaction::begin(store.connection());
    if (!transaction) {
        return transaction.error();
    }
    IngestResult out;
    out.bytes = bytes;
    out.content_hash = hash;
    Asset asset;
    asset.kind = request.kind.value_or(kind);
    asset.title = request.title.empty() ? detail::stem_of(rel_path) : request.title;
    auto asset_id = store.add_asset(asset);
    if (!asset_id) {
        return asset_id.error();
    }
    out.asset = asset_id.value();
    AssetFile file;
    file.asset = out.asset;
    file.role = FileRole::original;
    file.media_type = request.media_type.empty() ? std::move(media_type) : request.media_type;
    file.size = bytes;
    file.content_hash = hash;
    file.duration_ms = request.duration_ms;
    auto file_id = store.add_file(file);
    if (!file_id) {
        return file_id.error();
    }
    out.file = file_id.value();
    Replica replica;
    replica.file = out.file;
    replica.storage = storage;
    replica.rel_path = rel_path;
    replica.size = bytes;
    replica.mtime = mtime_s;
    replica.state = ReplicaState::present;
    replica.verified_ms = detail::now_ms();
    auto replica_id = store.add_replica(replica);
    if (!replica_id) {
        return replica_id.error();
    }
    out.replica = replica_id.value();
    if (auto committed = transaction.value().commit(); !committed) {
        return committed.error();
    }
    return out;
}

}  // namespace

/// Checks the request, hashes the source, writes the file, then adds the rows.
Result<IngestResult> ingest_file(AssetStore& store, HostId host, StorageId storage, const std::filesystem::path& source,
                                 const IngestRequest& request, ObjectAccess* object, const CopyOptions& options) {
    auto normal = normalize_rel_path(request.rel_path);
    if (!normal) {
        return Error{ErrorCode::invalid_argument, "The relative path \"" + request.rel_path + "\" is not valid."};
    }
    const std::string rel_path = normal.value();
    if (!request.expected_hash.empty() && !is_blake3_text(request.expected_hash)) {
        return Error{ErrorCode::invalid_argument, "The expected hash is not a BLAKE3 content hash."};
    }
    if (auto checked = check_ingest_storage(store, storage); !checked) {
        return checked.error();
    }
    auto used = store.find_replica(storage, rel_path);
    if (!used) {
        return used.error();
    }
    if (used.value()) {
        return Error{ErrorCode::conflict, "A replica has the path \"" + rel_path + "\" already."};
    }
    auto existing = stat_storage_file(store, host, storage, rel_path, object);
    if (!existing) {
        return existing.error();
    }
    if (existing.value()) {
        return Error{ErrorCode::conflict, "A file has the path \"" + rel_path + "\" already."};
    }
    auto hash = hash_file(source, HashOptions{options.buffer_bytes, options.cancel});
    if (!hash) {
        return hash.error();
    }
    if (!request.expected_hash.empty() && request.expected_hash != hash.value()) {
        return Error{ErrorCode::parse, "The file has a different hash than the uploader sent."};
    }
    auto bytes = put_storage_file(store, host, storage, rel_path, source, object, options);
    if (!bytes) {
        return bytes.error();
    }
    // The time that a scan compares: the time of the file on the storage.
    std::int64_t mtime_s = detail::now_ms() / 1000;
    if (auto stat = stat_storage_file(store, host, storage, rel_path, object); stat && stat.value()) {
        mtime_s = stat.value()->modified_ms / 1000;
    }
    auto rows = add_rows(store, storage, rel_path, request, hash.value(), bytes.value(), mtime_s);
    if (!rows) {
        (void)remove_storage_file(store, host, storage, rel_path, object);
        return rows.error();
    }
    return rows;
}

}  // namespace dc::assets
