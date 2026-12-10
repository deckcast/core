// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "xml.hpp"

#include <deckcast/object/crypto.hpp>
#include <deckcast/object/s3.hpp>

#include <algorithm>
#include <charconv>
#include <utility>

namespace dc::object {

namespace {

using detail::xml_elements;
using detail::xml_text;

/// Gives text in lower case (ASCII only).
std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; });
    return out;
}

/// Reads a whole number that is 0 or more. Gives -1 for other text.
std::int64_t to_int(std::string_view text) {
    std::int64_t value = -1;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < 0) {
        return -1;
    }
    return value;
}

/// Makes the error of an answer of the service.
Error error_of(const net::HttpResponse& response, std::string_view what) {
    const std::string code = xml_text(response.body, "Code");
    const std::string message = xml_text(response.body, "Message");
    std::string text = std::string(what) + ": HTTP " + std::to_string(response.status);
    if (!code.empty()) {
        text += " " + code;
    }
    if (!message.empty()) {
        text += " (" + message + ")";
    }
    if (response.status == 404 || code == "NoSuchKey" || code == "NoSuchBucket" || code == "NoSuchUpload") {
        return fail(ErrorCode::not_found, text);
    }
    if (response.status == 409 || response.status == 412 || code == "PreconditionFailed") {
        return fail(ErrorCode::conflict, text);
    }
    return fail(ErrorCode::io, text);
}

/// Tells if a body of a 200 answer is an error. CompleteMultipartUpload and CopyObject can fail
/// after the service sent the status.
bool is_error_body(std::string_view body) {
    const auto start = body.find('<', body.find("?>") == std::string_view::npos ? 0 : body.find("?>") + 2);
    return start != std::string_view::npos && body.substr(start, 7) == "<Error>";
}

/// Reads an object of a list or of an answer to a write.
ObjectInfo object_of(std::string_view xml) {
    ObjectInfo info;
    info.key = xml_text(xml, "Key");
    info.size = std::max<std::int64_t>(0, to_int(xml_text(xml, "Size")));
    info.etag = xml_text(xml, "ETag");
    info.storage_class = xml_text(xml, "StorageClass");
    if (auto time = detail::parse_iso_time(xml_text(xml, "LastModified"))) {
        info.modified_ms = *time;
    }
    return info;
}

/// Adds the headers of the settings of a new object.
void add_put_headers(net::HttpRequest& request, const PutOptions& options, bool conditional_writes) {
    if (!options.content_type.empty()) {
        request.headers.emplace_back("Content-Type", options.content_type);
    }
    if (!options.storage_class.empty()) {
        request.headers.emplace_back("x-amz-storage-class", options.storage_class);
    }
    if (options.encryption == "AES256") {
        request.headers.emplace_back("x-amz-server-side-encryption", "AES256");
    } else if (options.encryption.starts_with("aws:kms")) {
        request.headers.emplace_back("x-amz-server-side-encryption", "aws:kms");
        if (options.encryption.size() > 8 && options.encryption[7] == ':') {
            request.headers.emplace_back("x-amz-server-side-encryption-aws-kms-key-id", options.encryption.substr(8));
        }
    }
    for (const auto& [name, value] : options.metadata) {
        request.headers.emplace_back("x-amz-meta-" + lower(name), value);
    }
    if (options.if_none_match && conditional_writes) {
        request.headers.emplace_back("If-None-Match", "*");
    }
}

/// Checks the settings of a new object.
Result<void> check_put_options(const PutOptions& options) {
    if (!options.encryption.empty() && options.encryption != "AES256" && options.encryption != "aws:kms" &&
        !options.encryption.starts_with("aws:kms:")) {
        return fail(ErrorCode::invalid_argument, "The encryption must be empty, AES256 or aws:kms:<key id>");
    }
    return {};
}

/// Checks a key: 1 to 1024 bytes.
Result<void> check_key(std::string_view key) {
    if (key.empty() || key.size() > 1024) {
        return fail(ErrorCode::invalid_argument, "An object key must have 1 to 1024 bytes");
    }
    return {};
}

}  // namespace

/// Makes a client.
S3Client::S3Client(net::HttpClient& http, S3Location location, Credentials credentials, S3Options options)
    : http_(http), location_(std::move(location)), credentials_(std::move(credentials)), options_(std::move(options)) {
    while (!location_.endpoint.empty() && location_.endpoint.back() == '/') {
        location_.endpoint.pop_back();
    }
}

/// Gives the time for a signature.
std::chrono::system_clock::time_point S3Client::now() const {
    return options_.clock ? options_.clock() : std::chrono::system_clock::now();
}

/// Gives the URL of the bucket with a path below it and a query.
std::string S3Client::url_of(std::string_view key, std::string_view query) const {
    std::string url;
    if (location_.path_style) {
        url = location_.endpoint + "/" + encode_path(location_.bucket);
        if (!key.empty()) {
            url += "/" + encode_path(key);
        }
    } else {
        const auto scheme_end = location_.endpoint.find("://");
        const std::size_t host_start = scheme_end == std::string::npos ? 0 : scheme_end + 3;
        url = location_.endpoint.substr(0, host_start) + location_.bucket + "." +
              location_.endpoint.substr(host_start) + "/" + encode_path(key);
    }
    if (!query.empty()) {
        url += "?";
        url += query;
    }
    return url;
}

/// Gives the URL of an object, without a signature.
std::string S3Client::object_url(std::string_view key) const {
    return url_of(key, {});
}

/// Signs and sends a request, with retries.
Result<net::HttpResponse> S3Client::send(net::HttpRequest request, std::string_view body_sha256) {
    request.timeout = options_.timeout;
    auto signed_ok = sign_request(request, credentials_, location_.region, body_sha256, now());
    if (!signed_ok) {
        return signed_ok.error();
    }
    return net::send_with_retry(http_, request, limiter_, options_.retry);
}

/// Makes the bucket.
Result<void> S3Client::create_bucket() {
    net::HttpRequest request;
    request.method = "PUT";
    request.url = url_of({}, {});
    std::string body;
    if (location_.region != "us-east-1") {
        body = "<CreateBucketConfiguration xmlns=\"http://s3.amazonaws.com/doc/2006-03-01/\"><LocationConstraint>" +
               detail::xml_escape(location_.region) + "</LocationConstraint></CreateBucketConfiguration>";
        request.headers.emplace_back("Content-Type", "application/xml");
    }
    request.body = body;
    auto response = send(std::move(request), to_hex(sha256(body)));
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status == 200 || xml_text(r.body, "Code") == "BucketAlreadyOwnedByYou") {
        return {};
    }
    return error_of(r, "Cannot make the bucket " + location_.bucket);
}

/// Reads the size, the ETag, the time and the metadata of an object.
Result<ObjectInfo> S3Client::head_object(std::string_view key) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    net::HttpRequest request;
    request.method = "HEAD";
    request.url = url_of(key, {});
    auto response = send(std::move(request), empty_payload_sha256);
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 200) {
        return error_of(r, "Cannot read the object " + std::string(key));
    }
    ObjectInfo info;
    info.key = std::string(key);
    info.size = to_int(r.header("Content-Length"));
    if (info.size < 0) {
        return fail(ErrorCode::parse, "The object " + std::string(key) + " has no size");
    }
    info.etag = r.header("ETag");
    info.storage_class = r.header("x-amz-storage-class");
    if (auto time = detail::parse_http_date(r.header("Last-Modified"))) {
        info.modified_ms = *time;
    }
    for (const auto& [name, value] : r.headers) {
        const auto lower_name = lower(name);
        if (lower_name.starts_with("x-amz-meta-")) {
            info.metadata.emplace_back(lower_name.substr(11), value);
        }
    }
    return info;
}

/// Reads an object, or a range of it.
Result<std::string> S3Client::get_object(std::string_view key, std::int64_t offset, std::int64_t length) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    if (offset < 0 || length < -1) {
        return fail(ErrorCode::invalid_argument, "A range must not be negative");
    }
    if (length == 0) {
        return std::string();
    }
    net::HttpRequest request;
    request.url = url_of(key, {});
    if (offset > 0 || length > 0) {
        std::string range = "bytes=" + std::to_string(offset) + "-";
        if (length > 0) {
            range += std::to_string(offset + length - 1);
        }
        request.headers.emplace_back("Range", range);
    }
    auto response = send(std::move(request), empty_payload_sha256);
    if (!response) {
        return response.error();
    }
    auto& r = response.value();
    if (r.status == 416) {
        return std::string();
    }
    if (r.status != 200 && r.status != 206) {
        return error_of(r, "Cannot read the object " + std::string(key));
    }
    if (r.status == 200 && offset > 0) {
        // The service ignored the range: give the part that the caller asked for.
        if (static_cast<std::size_t>(offset) >= r.body.size()) {
            return std::string();
        }
        r.body.erase(0, static_cast<std::size_t>(offset));
        if (length > 0 && r.body.size() > static_cast<std::size_t>(length)) {
            r.body.resize(static_cast<std::size_t>(length));
        }
    }
    return std::move(r.body);
}

/// Writes an object in one request.
Result<ObjectInfo> S3Client::put_object(std::string_view key, std::string_view body, const PutOptions& options) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    if (auto valid = check_put_options(options); !valid) {
        return valid.error();
    }
    if (options.if_none_match && !location_.conditional_writes) {
        auto existing = head_object(key);
        if (existing) {
            return fail(ErrorCode::conflict, "The object " + std::string(key) + " exists");
        }
        if (existing.error().code != ErrorCode::not_found) {
            return existing.error();
        }
    }
    const auto digest = sha256(body);
    net::HttpRequest request;
    request.method = "PUT";
    request.url = url_of(key, {});
    request.body = std::string(body);
    add_put_headers(request, options, location_.conditional_writes);
    if (location_.checksums) {
        request.headers.emplace_back("x-amz-checksum-sha256", to_base64(digest));
    }
    auto response = send(std::move(request), to_hex(digest));
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 200) {
        return error_of(r, "Cannot write the object " + std::string(key));
    }
    ObjectInfo info;
    info.key = std::string(key);
    info.size = static_cast<std::int64_t>(body.size());
    info.etag = r.header("ETag");
    info.storage_class = options.storage_class;
    info.metadata = options.metadata;
    return info;
}

/// Starts a multipart upload.
Result<std::string> S3Client::create_multipart_upload(std::string_view key, const PutOptions& options) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    if (auto valid = check_put_options(options); !valid) {
        return valid.error();
    }
    net::HttpRequest request;
    request.method = "POST";
    request.url = url_of(key, "uploads=");
    PutOptions start = options;
    start.if_none_match = false;
    add_put_headers(request, start, false);
    if (location_.checksums) {
        request.headers.emplace_back("x-amz-checksum-algorithm", "SHA256");
    }
    auto response = send(std::move(request), empty_payload_sha256);
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 200) {
        return error_of(r, "Cannot start an upload of " + std::string(key));
    }
    std::string id = xml_text(r.body, "UploadId");
    if (id.empty()) {
        return fail(ErrorCode::parse, "The answer to the start of an upload has no UploadId");
    }
    return id;
}

/// Sends a part of a multipart upload.
Result<UploadedPart> S3Client::upload_part(std::string_view key, std::string_view upload_id, int number,
                                           std::string_view body) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    if (number < 1 || number > s3_max_parts || upload_id.empty()) {
        return fail(ErrorCode::invalid_argument, "A part number must be 1 to 10000, with an upload ID");
    }
    const auto digest = sha256(body);
    UploadedPart part;
    part.number = number;
    if (location_.checksums) {
        part.checksum_sha256 = to_base64(digest);
    }
    part.size = static_cast<std::int64_t>(body.size());
    net::HttpRequest request;
    request.method = "PUT";
    request.url = url_of(key, "partNumber=" + std::to_string(number) + "&uploadId=" + net::url_encode(upload_id));
    request.body = std::string(body);
    request.headers.emplace_back("Content-Type", "application/octet-stream");
    if (location_.checksums) {
        request.headers.emplace_back("x-amz-checksum-sha256", part.checksum_sha256);
    }
    auto response = send(std::move(request), to_hex(digest));
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 200) {
        return error_of(r, "Cannot send part " + std::to_string(number) + " of " + std::string(key));
    }
    part.etag = r.header("ETag");
    return part;
}

/// Gives the parts that the service has for an upload.
Result<std::vector<UploadedPart>> S3Client::list_parts(std::string_view key, std::string_view upload_id) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    std::vector<UploadedPart> parts;
    std::string marker;
    while (true) {
        std::string query = "uploadId=" + net::url_encode(upload_id);
        if (!marker.empty()) {
            query = "part-number-marker=" + net::url_encode(marker) + "&" + query;
        }
        net::HttpRequest request;
        request.url = url_of(key, query);
        auto response = send(std::move(request), empty_payload_sha256);
        if (!response) {
            return response.error();
        }
        const auto& r = response.value();
        if (r.status != 200) {
            return error_of(r, "Cannot list the parts of " + std::string(key));
        }
        for (const auto element : xml_elements(r.body, "Part")) {
            UploadedPart part;
            part.number = static_cast<int>(to_int(xml_text(element, "PartNumber")));
            part.etag = xml_text(element, "ETag");
            part.checksum_sha256 = xml_text(element, "ChecksumSHA256");
            part.size = to_int(xml_text(element, "Size"));
            if (part.number < 1 || part.size < 0) {
                return fail(ErrorCode::parse, "The list of parts has a bad part");
            }
            parts.push_back(std::move(part));
        }
        if (xml_text(r.body, "IsTruncated") != "true") {
            break;
        }
        const std::string next = xml_text(r.body, "NextPartNumberMarker");
        if (next.empty() || next == marker) {
            return fail(ErrorCode::parse, "The list of parts has no next marker");
        }
        marker = next;
    }
    std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.number < b.number; });
    return parts;
}

/// Completes a multipart upload from its parts.
Result<ObjectInfo> S3Client::complete_multipart_upload(std::string_view key, std::string_view upload_id,
                                                       const std::vector<UploadedPart>& parts) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    if (parts.empty()) {
        return fail(ErrorCode::invalid_argument, "An upload needs one part or more");
    }
    auto sorted = parts;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.number < b.number; });
    std::string body = "<CompleteMultipartUpload xmlns=\"http://s3.amazonaws.com/doc/2006-03-01/\">";
    std::int64_t size = 0;
    for (const auto& part : sorted) {
        body += "<Part><PartNumber>" + std::to_string(part.number) + "</PartNumber><ETag>" +
                detail::xml_escape(part.etag) + "</ETag>";
        if (location_.checksums && !part.checksum_sha256.empty()) {
            body += "<ChecksumSHA256>" + part.checksum_sha256 + "</ChecksumSHA256>";
        }
        body += "</Part>";
        size += part.size;
    }
    body += "</CompleteMultipartUpload>";
    net::HttpRequest request;
    request.method = "POST";
    request.url = url_of(key, "uploadId=" + net::url_encode(upload_id));
    request.headers.emplace_back("Content-Type", "application/xml");
    request.body = body;
    auto response = send(std::move(request), to_hex(sha256(body)));
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 200 || is_error_body(r.body)) {
        return error_of(r, "Cannot complete the upload of " + std::string(key));
    }
    ObjectInfo info;
    info.key = std::string(key);
    info.size = size;
    info.etag = xml_text(r.body, "ETag");
    return info;
}

/// Stops a multipart upload.
Result<void> S3Client::abort_multipart_upload(std::string_view key, std::string_view upload_id) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    net::HttpRequest request;
    request.method = "DELETE";
    request.url = url_of(key, "uploadId=" + net::url_encode(upload_id));
    auto response = send(std::move(request), empty_payload_sha256);
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 204 && r.status != 200) {
        return error_of(r, "Cannot stop the upload of " + std::string(key));
    }
    return {};
}

/// Gives the multipart uploads that did not complete.
Result<std::vector<MultipartUpload>> S3Client::list_multipart_uploads(std::string_view prefix) {
    std::vector<MultipartUpload> uploads;
    std::string key_marker;
    std::string id_marker;
    while (true) {
        std::string query;
        if (!key_marker.empty()) {
            query += "key-marker=" + net::url_encode(key_marker) + "&";
        }
        query += "prefix=" + net::url_encode(prefix);
        if (!id_marker.empty()) {
            query += "&upload-id-marker=" + net::url_encode(id_marker);
        }
        query += "&uploads=";
        net::HttpRequest request;
        request.url = url_of({}, query);
        auto response = send(std::move(request), empty_payload_sha256);
        if (!response) {
            return response.error();
        }
        const auto& r = response.value();
        if (r.status != 200) {
            return error_of(r, "Cannot list the uploads of the bucket " + location_.bucket);
        }
        for (const auto element : xml_elements(r.body, "Upload")) {
            MultipartUpload upload;
            upload.key = xml_text(element, "Key");
            upload.upload_id = xml_text(element, "UploadId");
            if (auto time = detail::parse_iso_time(xml_text(element, "Initiated"))) {
                upload.initiated_ms = *time;
            }
            uploads.push_back(std::move(upload));
        }
        if (xml_text(r.body, "IsTruncated") != "true") {
            break;
        }
        const std::string next_key = xml_text(r.body, "NextKeyMarker");
        const std::string next_id = xml_text(r.body, "NextUploadIdMarker");
        if (next_key == key_marker && next_id == id_marker) {
            return fail(ErrorCode::parse, "The list of uploads has no next marker");
        }
        key_marker = next_key;
        id_marker = next_id;
    }
    return uploads;
}

/// Gives one page of the objects with a prefix.
Result<ListPage> S3Client::list_objects(std::string_view prefix, std::string_view token, std::string_view delimiter,
                                        int max_keys) {
    if (max_keys < 1 || max_keys > 1000) {
        return fail(ErrorCode::invalid_argument, "A list page must have 1 to 1000 keys");
    }
    std::string query;
    if (!token.empty()) {
        query += "continuation-token=" + net::url_encode(token) + "&";
    }
    if (!delimiter.empty()) {
        query += "delimiter=" + net::url_encode(delimiter) + "&";
    }
    query += "list-type=2&max-keys=" + std::to_string(max_keys) + "&prefix=" + net::url_encode(prefix);
    net::HttpRequest request;
    request.url = url_of({}, query);
    auto response = send(std::move(request), empty_payload_sha256);
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 200) {
        return error_of(r, "Cannot list the bucket " + location_.bucket);
    }
    ListPage page;
    for (const auto element : xml_elements(r.body, "Contents")) {
        page.objects.push_back(object_of(element));
    }
    for (const auto element : xml_elements(r.body, "CommonPrefixes")) {
        page.prefixes.push_back(xml_text(element, "Prefix"));
    }
    page.truncated = xml_text(r.body, "IsTruncated") == "true";
    page.next_token = xml_text(r.body, "NextContinuationToken");
    if (page.truncated && page.next_token.empty()) {
        return fail(ErrorCode::parse, "The list of the bucket has no continuation token");
    }
    return page;
}

/// Removes an object.
Result<void> S3Client::delete_object(std::string_view key) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    net::HttpRequest request;
    request.method = "DELETE";
    request.url = url_of(key, {});
    auto response = send(std::move(request), empty_payload_sha256);
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 204 && r.status != 200 && r.status != 404) {
        return error_of(r, "Cannot remove the object " + std::string(key));
    }
    return {};
}

/// Copies an object in the bucket, with its metadata.
Result<ObjectInfo> S3Client::copy_object(std::string_view source_key, std::string_view key) {
    if (auto valid = check_key(source_key); !valid) {
        return valid.error();
    }
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    net::HttpRequest request;
    request.method = "PUT";
    request.url = url_of(key, {});
    request.headers.emplace_back("x-amz-copy-source",
                                 "/" + encode_path(location_.bucket) + "/" + encode_path(source_key));
    request.headers.emplace_back("x-amz-metadata-directive", "COPY");
    auto response = send(std::move(request), empty_payload_sha256);
    if (!response) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 200 || is_error_body(r.body)) {
        return error_of(r, "Cannot copy the object " + std::string(source_key) + " to " + std::string(key));
    }
    ObjectInfo info = object_of(r.body);
    info.key = std::string(key);
    return info;
}

/// Makes a URL that reads an object until it expires.
Result<std::string> S3Client::presign_get(std::string_view key, std::chrono::seconds expires) {
    if (auto valid = check_key(key); !valid) {
        return valid.error();
    }
    return presign_url("GET", url_of(key, {}), credentials_, location_.region, expires, now());
}

}  // namespace dc::object
