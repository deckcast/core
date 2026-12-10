// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A client for the S3 API of an object store: AWS S3, MinIO, Ceph RGW, Backblaze B2, Wasabi,
/// Cloudflare R2 and others. It has only the operations of docs/specs/asset-storage.md, section 16.

#include <deckcast/base/result.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/object/sigv4.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::object {

/// Where a bucket is.
struct S3Location {
    std::string endpoint;             ///< The URL of the service, for example "https://s3.eu-west-1.amazonaws.com".
    std::string region{"us-east-1"};  ///< The signing region. MinIO and most other services accept "us-east-1".
    std::string bucket;               ///< The bucket name.
    bool path_style{true};            ///< Use endpoint/bucket/key. When false, use bucket.endpoint/key.
    /// Send the x-amz-checksum-sha256 headers. Turn off for a service that refuses them. The
    /// signature still holds the SHA-256 of each body, so the service still finds a damaged body.
    bool checksums{true};
    /// The service supports If-None-Match on a write. When false, put_object() reads the key first
    /// for if_none_match; this check is not atomic.
    bool conditional_writes{true};
};

/// The size of a part of a multipart upload, and of a single PUT at most (64 MiB).
inline constexpr std::int64_t s3_part_bytes = std::int64_t{64} << 20U;

/// The size of the range of a read (8 MiB).
inline constexpr std::int64_t s3_range_bytes = std::int64_t{8} << 20U;

/// The most parts of a multipart upload.
inline constexpr int s3_max_parts = 10000;

/// An object, as a HEAD request or a list gives it.
struct ObjectInfo {
    std::string key;              ///< The key.
    std::int64_t size{0};         ///< The size in bytes.
    std::string etag;             ///< The ETag, with its quotes, as the service gives it.
    std::int64_t modified_ms{0};  ///< The Last-Modified time, in milliseconds since 1970 (UTC).
    std::string storage_class;    ///< The storage class. Empty when the service did not give it.
    net::Fields metadata;         ///< The user metadata (x-amz-meta-*): names in lower case, without the prefix.
};

/// The settings of a new object.
struct PutOptions {
    std::string content_type{"application/octet-stream"};  ///< The Content-Type of the object.
    std::string storage_class;  ///< For example "STANDARD" or "GLACIER_IR". Empty gives the default of the bucket.
    std::string encryption;     ///< Empty, "AES256", or "aws:kms:<key id>".
    net::Fields metadata;       ///< User metadata: names without the x-amz-meta- prefix.
    bool if_none_match{false};  ///< Write only when no object has the key. Else the write fails with conflict.
};

/// A page of a list of objects.
struct ListPage {
    std::vector<ObjectInfo> objects;    ///< The objects of the page, in key order. They have no metadata.
    std::vector<std::string> prefixes;  ///< The common prefixes, when the list used a delimiter.
    std::string next_token;             ///< Give this to the next call to get the next page.
    bool truncated{false};              ///< More pages follow.
};

/// A part of a multipart upload.
struct UploadedPart {
    int number{0};                ///< The part number: 1 to 10000.
    std::string etag;             ///< The ETag of the part, with its quotes.
    std::string checksum_sha256;  ///< The SHA-256 of the part, in Base64.
    std::int64_t size{0};         ///< The size of the part, when list_parts() gives it.
};

/// A multipart upload that did not complete.
struct MultipartUpload {
    std::string key;               ///< The key of the object.
    std::string upload_id;         ///< The upload ID.
    std::int64_t initiated_ms{0};  ///< When the upload started, in milliseconds since 1970 (UTC).
};

/// The settings of an S3Client.
struct S3Options {
    std::chrono::milliseconds timeout{300000};  ///< The longest time for one request.
    net::RetryPolicy retry;  ///< Retries after a failure of the connection or a status of 5xx or 429.
    /// The clock of the signatures. Tests set it; empty uses the system clock.
    std::function<std::chrono::system_clock::time_point()> clock;
};

/// Sends the requests of the S3 API to one bucket. The client does not keep a connection: each call
/// is one request through the HTTP client (or more, for retries). The errors:
/// - not_found: the key, the bucket or the upload does not exist (404).
/// - conflict: a condition failed (412), or the object changed during a request (409).
/// - io: no answer, a refusal of the keys (401, 403) or another error of the service.
/// - parse: the answer is not as the API documents it.
class S3Client {
public:
    /// Makes a client. The HTTP client must stay until the S3Client is released.
    S3Client(net::HttpClient& http, S3Location location, Credentials credentials, S3Options options = {});

    /// Gives the location of the bucket.
    [[nodiscard]] const S3Location& location() const noexcept { return location_; }

    /// Gives the URL of an object, without a signature.
    [[nodiscard]] std::string object_url(std::string_view key) const;

    /// Makes the bucket. For tests and for the setup of a new service. It succeeds when the bucket
    /// is already there and is of this account.
    [[nodiscard]] Result<void> create_bucket();

    /// Reads the size, the ETag, the time and the metadata of an object (HeadObject).
    [[nodiscard]] Result<ObjectInfo> head_object(std::string_view key);

    /// Reads an object, or a range of it (GetObject). length -1 reads to the end. A range after the
    /// end gives an empty result.
    [[nodiscard]] Result<std::string> get_object(std::string_view key, std::int64_t offset = 0,
                                                 std::int64_t length = -1);

    /// Writes an object of at most 5 GiB in one request (PutObject), with its SHA-256 checksum when the
    /// location permits it. It gives the ETag in the result; the other fields of the result are the
    /// ones of the request.
    [[nodiscard]] Result<ObjectInfo> put_object(std::string_view key, std::string_view body,
                                                const PutOptions& options = {});

    /// Starts a multipart upload, with SHA-256 checksums for the parts when the location permits
    /// them. It gives the upload ID.
    [[nodiscard]] Result<std::string> create_multipart_upload(std::string_view key, const PutOptions& options = {});

    /// Sends a part of a multipart upload. Each part except the last must be 5 MiB or more.
    [[nodiscard]] Result<UploadedPart> upload_part(std::string_view key, std::string_view upload_id, int number,
                                                   std::string_view body);

    /// Gives the parts that the service has for an upload, so that a stopped upload can continue.
    [[nodiscard]] Result<std::vector<UploadedPart>> list_parts(std::string_view key, std::string_view upload_id);

    /// Completes a multipart upload from its parts, in the order of their numbers.
    [[nodiscard]] Result<ObjectInfo> complete_multipart_upload(std::string_view key, std::string_view upload_id,
                                                               const std::vector<UploadedPart>& parts);

    /// Stops a multipart upload, and removes its parts.
    [[nodiscard]] Result<void> abort_multipart_upload(std::string_view key, std::string_view upload_id);

    /// Gives the multipart uploads that did not complete, for the keys with a prefix. Some services
    /// (for example MinIO) use the prefix only as a full key.
    [[nodiscard]] Result<std::vector<MultipartUpload>> list_multipart_uploads(std::string_view prefix);

    /// Gives one page of the objects with a prefix (ListObjectsV2). Give the next_token of the last
    /// page to get the next one. With a delimiter, for example "/", the keys below a delimiter after
    /// the prefix are given as common prefixes.
    [[nodiscard]] Result<ListPage> list_objects(std::string_view prefix, std::string_view token = {},
                                                std::string_view delimiter = {}, int max_keys = 1000);

    /// Removes an object. It succeeds also when the object does not exist.
    [[nodiscard]] Result<void> delete_object(std::string_view key);

    /// Copies an object of at most 5 GiB in the bucket, with its metadata (CopyObject).
    [[nodiscard]] Result<ObjectInfo> copy_object(std::string_view source_key, std::string_view key);

    /// Makes a URL that reads an object until it expires (15 minutes by default).
    [[nodiscard]] Result<std::string> presign_get(std::string_view key,
                                                  std::chrono::seconds expires = std::chrono::seconds{900});

private:
    /// Gives the URL of the bucket with a path below it and a query.
    [[nodiscard]] std::string url_of(std::string_view key, std::string_view query) const;

    /// Signs and sends a request, with retries.
    [[nodiscard]] Result<net::HttpResponse> send(net::HttpRequest request, std::string_view body_sha256);

    /// Gives the time for a signature.
    [[nodiscard]] std::chrono::system_clock::time_point now() const;

    net::HttpClient& http_;
    S3Location location_;
    Credentials credentials_;
    S3Options options_;
    net::RateLimiter limiter_{std::chrono::milliseconds{0}};
};

}  // namespace dc::object
