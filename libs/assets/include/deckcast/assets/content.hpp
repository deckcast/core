// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Downloads from DeckCast Keep (asset storage spec, section 11, task 2). Keep finds a replica of a
/// file that its host can read, reads the ranges that the request asks for with
/// read_storage_range(), and sends the hash in the `Digest` header. The host that downloads reads
/// the header and the ranges with run_remote_copy() (remote.hpp).

#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dc::assets {

class ObjectAccess;

/// A replica of a file that Keep can send, from find_content().
struct FileContent {
    FileId file{0};            ///< The file.
    ReplicaId replica{0};      ///< The replica that Keep reads.
    StorageId storage{0};      ///< The storage of the replica.
    std::string rel_path;      ///< The relative path of the replica on its storage.
    bool object{false};        ///< True when the storage is an object storage.
    std::int64_t size{0};      ///< The size of the file in bytes.
    std::string content_hash;  ///< The content hash of the file, or empty.
    std::string media_type;    ///< The MIME type of the file, or empty.
};

/// Finds a present replica of a file that the host can read: first a disk replica in the order of
/// resolve_all(), then, when `object` is set, a replica on an object storage that the host mounts.
/// A bundle gives unsupported, because a folder has no single content. A file with no replica that
/// the host can read gives not_found.
[[nodiscard]] Result<FileContent> find_content(AssetStore& store, FileId file, HostId host,
                                               ObjectAccess* object = nullptr);

/// One range of bytes.
struct ByteRange {
    std::int64_t offset{0};  ///< The first byte.
    std::int64_t length{0};  ///< The number of bytes.

    /// Compares all the fields.
    friend bool operator==(const ByteRange&, const ByteRange&) = default;
};

/// Reads an HTTP `Range` header (RFC 9110, section 14) for a file of `size` bytes. It accepts one
/// range of bytes: "bytes=a-b", "bytes=a-" or "bytes=-n". A last byte after the end is the end. An
/// empty header gives no value: send the whole file. More than one range and a syntax error give
/// invalid_argument: send the whole file (status 200). A first byte at or after the end gives
/// conflict: answer with status 416.
[[nodiscard]] Result<std::optional<ByteRange>> parse_range_header(std::string_view header, std::int64_t size);

/// Gives the value of the `Content-Range` header of a range: "bytes a-b/size".
[[nodiscard]] std::string content_range_value(const ByteRange& range, std::int64_t size);

/// Gives the value of the `Digest` header (RFC 3230) for a BLAKE3 content hash:
/// "blake3=<Base64 of the 32 bytes>". A different hash gives an empty value.
[[nodiscard]] std::string digest_header_value(std::string_view content_hash);

/// Reads the BLAKE3 hash from a `Digest` header, as the content hash text "blake3:<hex>". Other
/// algorithms in the list are ignored. No BLAKE3 entry, or one that is not valid, gives no value.
[[nodiscard]] std::optional<std::string> parse_digest_header(std::string_view header);

}  // namespace dc::assets
