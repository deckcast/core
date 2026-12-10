// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An S3 service in memory for the tests of object storages. It answers the requests of
/// object::S3Client as a service does, for one bucket with path-style URLs. It does not check the
/// signatures; the dc_object tests and the MinIO tests do.

#include <deckcast/net/http.hpp>
#include <deckcast/object/crypto.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::assets::test {

/// One object of the fake service.
struct FakeObject {
    std::string body;          ///< The content.
    net::Fields metadata;      ///< The x-amz-meta-* headers, names in lower case without the prefix.
    std::int64_t modified_ms;  ///< The Last-Modified time.
    std::string etag;          ///< The ETag with quotes.
};

/// An S3 service in memory. Each write gets a time one second after the last one.
class FakeS3 final : public net::HttpClient {
public:
    std::map<std::string, FakeObject> objects;  ///< The objects, by key.
    bool offline{false};                        ///< When true, each request fails as a connection does.
    int requests{0};                            ///< The count of requests.
    int part_uploads{0};                        ///< The count of UploadPart requests.
    std::int64_t clock_ms{1'700'000'000'000};   ///< The time of the next write.

    /// Answers one request.
    Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        ++requests;
        if (offline) {
            return fail(ErrorCode::io, "The fake service cannot be reached");
        }
        const auto scheme_end = request.url.find("://");
        const auto path_start = request.url.find('/', scheme_end + 3);
        std::string path = path_start == std::string::npos ? "/" : request.url.substr(path_start);
        std::string query;
        if (const auto q = path.find('?'); q != std::string::npos) {
            query = path.substr(q + 1);
            path.resize(q);
        }
        // "/bucket/key": the key is after the second slash.
        const auto key_start = path.find('/', 1);
        const std::string key = key_start == std::string::npos ? std::string() : decode(path.substr(key_start + 1));
        const auto fields = parse_query(query);
        if (key.empty()) {
            return bucket_request(request, fields);
        }
        if (fields.contains("uploads")) {
            return start_upload(request, key);
        }
        if (fields.contains("uploadId")) {
            return upload_request(request, key, fields);
        }
        if (request.method == "PUT") {
            return put(request, key);
        }
        const auto it = objects.find(key);
        if (request.method == "DELETE") {
            if (it != objects.end()) {
                objects.erase(it);
            }
            return answer(204);
        }
        if (it == objects.end()) {
            return answer(404, request.method == "HEAD" ? "" : "<Error><Code>NoSuchKey</Code></Error>");
        }
        if (request.method == "HEAD") {
            net::HttpResponse response = answer(200);
            response.headers = {{"Content-Length", std::to_string(it->second.body.size())},
                                {"ETag", it->second.etag},
                                {"Last-Modified", http_date(it->second.modified_ms)}};
            for (const auto& [name, value] : it->second.metadata) {
                response.headers.emplace_back("x-amz-meta-" + name, value);
            }
            return response;
        }
        const std::string range = header(request, "Range");
        if (range.empty()) {
            return answer(200, it->second.body);
        }
        const auto dash = range.find('-');
        const auto first = static_cast<std::size_t>(std::stoull(range.substr(6, dash - 6)));
        if (first >= it->second.body.size()) {
            return answer(416);
        }
        std::size_t last = it->second.body.size() - 1;
        if (dash + 1 < range.size()) {
            last = std::min<std::size_t>(last, static_cast<std::size_t>(std::stoull(range.substr(dash + 1))));
        }
        return answer(206, it->second.body.substr(first, last - first + 1));
    }

private:
    /// A multipart upload that did not complete.
    struct Upload {
        std::string key;
        net::Fields metadata;
        std::int64_t initiated_ms;
        std::map<int, std::string> parts;
    };

    std::map<std::string, Upload> uploads_;
    int next_upload_{1};

    /// Makes an answer.
    static net::HttpResponse answer(int status, std::string body = {}) {
        net::HttpResponse response;
        response.status = status;
        response.body = std::move(body);
        return response;
    }

    /// Gives the value of a request header, case ignored.
    static std::string header(const net::HttpRequest& request, std::string_view name) {
        for (const auto& [n, v] : request.headers) {
            if (n.size() == name.size() && std::equal(n.begin(), n.end(), name.begin(), [](char a, char b) {
                    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                })) {
                return v;
            }
        }
        return {};
    }

    /// Decodes %XX in a URL part.
    static std::string decode(std::string_view text) {
        std::string out;
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '%' && i + 2 < text.size()) {
                out += static_cast<char>(std::stoi(std::string(text.substr(i + 1, 2)), nullptr, 16));
                i += 2;
            } else {
                out += text[i];
            }
        }
        return out;
    }

    /// Reads the fields of a query.
    static std::map<std::string, std::string> parse_query(std::string_view query) {
        std::map<std::string, std::string> out;
        std::size_t pos = 0;
        while (pos < query.size()) {
            const auto end = std::min(query.find('&', pos), query.size());
            const std::string_view field = query.substr(pos, end - pos);
            const auto eq = field.find('=');
            out[std::string(field.substr(0, eq))] = eq == std::string_view::npos ? "" : decode(field.substr(eq + 1));
            pos = end + 1;
        }
        return out;
    }

    /// Gives an HTTP date. The day of the week is not checked by the client.
    static std::string http_date(std::int64_t ms) {
        static constexpr const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        const auto seconds = std::chrono::sys_seconds{std::chrono::seconds{ms / 1000}};
        const auto days = std::chrono::floor<std::chrono::days>(seconds);
        const std::chrono::year_month_day ymd{days};
        const std::chrono::hh_mm_ss hms{seconds - days};
        char text[64];
        std::snprintf(text, sizeof(text), "Mon, %02u %s %04d %02d:%02d:%02d GMT", static_cast<unsigned>(ymd.day()),
                      months[static_cast<unsigned>(ymd.month()) - 1], static_cast<int>(ymd.year()),
                      static_cast<int>(hms.hours().count()), static_cast<int>(hms.minutes().count()),
                      static_cast<int>(hms.seconds().count()));
        return text;
    }

    /// Gives an ISO 8601 time.
    static std::string iso_time(std::int64_t ms) {
        const auto seconds = std::chrono::sys_seconds{std::chrono::seconds{ms / 1000}};
        const auto days = std::chrono::floor<std::chrono::days>(seconds);
        const std::chrono::year_month_day ymd{days};
        const std::chrono::hh_mm_ss hms{seconds - days};
        char text[64];
        std::snprintf(text, sizeof(text), "%04d-%02u-%02uT%02d:%02d:%02d.000Z", static_cast<int>(ymd.year()),
                      static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()),
                      static_cast<int>(hms.hours().count()), static_cast<int>(hms.minutes().count()),
                      static_cast<int>(hms.seconds().count()));
        return text;
    }

    /// Encodes text for XML.
    static std::string escape(std::string_view text) {
        std::string out;
        for (const char c : text) {
            switch (c) {
                case '&': out += "&amp;"; break;
                case '<': out += "&lt;"; break;
                case '>': out += "&gt;"; break;
                default: out += c; break;
            }
        }
        return out;
    }

    /// Reads the x-amz-meta-* headers.
    static net::Fields metadata_of(const net::HttpRequest& request) {
        net::Fields out;
        for (const auto& [name, value] : request.headers) {
            std::string lower = name;
            for (auto& c : lower) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if (lower.starts_with("x-amz-meta-")) {
                out.emplace_back(lower.substr(11), value);
            }
        }
        return out;
    }

    /// Tells if the checksum header of a body is wrong.
    static bool bad_checksum(const net::HttpRequest& request) {
        const std::string sent = header(request, "x-amz-checksum-sha256");
        return !sent.empty() && sent != object::to_base64(object::sha256(request.body));
    }

    /// Keeps an object, with the next time.
    void keep(const std::string& key, std::string body, net::Fields metadata) {
        clock_ms += 1000;
        objects[key] =
            FakeObject{std::move(body), std::move(metadata), clock_ms, "\"" + std::to_string(clock_ms) + "\""};
    }

    /// Answers a write or a copy of an object.
    net::HttpResponse put(const net::HttpRequest& request, const std::string& key) {
        if (header(request, "If-None-Match") == "*" && objects.contains(key)) {
            return answer(412, "<Error><Code>PreconditionFailed</Code></Error>");
        }
        const std::string source = header(request, "x-amz-copy-source");
        if (!source.empty()) {
            const std::string source_key = decode(source.substr(source.find('/', 1) + 1));
            const auto it = objects.find(source_key);
            if (it == objects.end()) {
                return answer(404, "<Error><Code>NoSuchKey</Code></Error>");
            }
            keep(key, it->second.body, it->second.metadata);
            return answer(200, "<CopyObjectResult><ETag>" + objects[key].etag + "</ETag></CopyObjectResult>");
        }
        if (bad_checksum(request)) {
            return answer(400, "<Error><Code>BadDigest</Code></Error>");
        }
        keep(key, request.body, metadata_of(request));
        net::HttpResponse response = answer(200);
        response.headers = {{"ETag", objects[key].etag}};
        return response;
    }

    /// Answers a request on the bucket: create, list objects, list uploads.
    net::HttpResponse bucket_request(const net::HttpRequest& request,
                                     const std::map<std::string, std::string>& fields) {
        if (request.method == "PUT") {
            return answer(200);
        }
        const std::string prefix = fields.contains("prefix") ? fields.at("prefix") : std::string();
        if (fields.contains("uploads")) {
            std::string body = "<ListMultipartUploadsResult><IsTruncated>false</IsTruncated>";
            for (const auto& [id, upload] : uploads_) {
                if (upload.key.starts_with(prefix)) {
                    body += "<Upload><Key>" + escape(upload.key) + "</Key><UploadId>" + id + "</UploadId><Initiated>" +
                            iso_time(upload.initiated_ms) + "</Initiated></Upload>";
                }
            }
            return answer(200, body + "</ListMultipartUploadsResult>");
        }
        const std::size_t max_keys = fields.contains("max-keys") ? std::stoul(fields.at("max-keys")) : 1000;
        const std::string after = fields.contains("continuation-token") ? fields.at("continuation-token") : "";
        std::string body = "<ListBucketResult>";
        std::size_t count = 0;
        std::string last;
        bool truncated = false;
        for (auto it = after.empty() ? objects.begin() : objects.upper_bound(after); it != objects.end(); ++it) {
            if (!it->first.starts_with(prefix)) {
                continue;
            }
            if (count == max_keys) {
                truncated = true;
                break;
            }
            body += "<Contents><Key>" + escape(it->first) + "</Key><LastModified>" + iso_time(it->second.modified_ms) +
                    "</LastModified><ETag>" + it->second.etag + "</ETag><Size>" +
                    std::to_string(it->second.body.size()) + "</Size></Contents>";
            last = it->first;
            ++count;
        }
        body += std::string("<IsTruncated>") + (truncated ? "true" : "false") + "</IsTruncated>";
        if (truncated) {
            body += "<NextContinuationToken>" + escape(last) + "</NextContinuationToken>";
        }
        return answer(200, body + "</ListBucketResult>");
    }

    /// Starts a multipart upload.
    net::HttpResponse start_upload(const net::HttpRequest& request, const std::string& key) {
        const std::string id = "upload-" + std::to_string(next_upload_++);
        uploads_[id] = Upload{key, metadata_of(request), clock_ms, {}};
        return answer(200,
                      "<InitiateMultipartUploadResult><UploadId>" + id + "</UploadId></InitiateMultipartUploadResult>");
    }

    /// Answers a part, a list of parts, a completion or an abort.
    net::HttpResponse upload_request(const net::HttpRequest& request, const std::string& key,
                                     const std::map<std::string, std::string>& fields) {
        const auto it = uploads_.find(fields.at("uploadId"));
        if (it == uploads_.end() || it->second.key != key) {
            return answer(404, "<Error><Code>NoSuchUpload</Code></Error>");
        }
        if (request.method == "PUT") {
            if (bad_checksum(request)) {
                return answer(400, "<Error><Code>BadDigest</Code></Error>");
            }
            ++part_uploads;
            const int number = std::stoi(fields.at("partNumber"));
            it->second.parts[number] = request.body;
            net::HttpResponse response = answer(200);
            response.headers = {{"ETag", "\"part-" + std::to_string(number) + "\""}};
            return response;
        }
        if (request.method == "DELETE") {
            uploads_.erase(it);
            return answer(204);
        }
        if (request.method == "GET") {
            std::string body = "<ListPartsResult><IsTruncated>false</IsTruncated>";
            for (const auto& [number, data] : it->second.parts) {
                body += "<Part><PartNumber>" + std::to_string(number) + "</PartNumber><ETag>\"part-" +
                        std::to_string(number) + "\"</ETag><Size>" + std::to_string(data.size()) +
                        "</Size><ChecksumSHA256>" + object::to_base64(object::sha256(data)) +
                        "</ChecksumSHA256></Part>";
            }
            return answer(200, body + "</ListPartsResult>");
        }
        std::string body;
        for (const auto& [number, data] : it->second.parts) {
            body += data;
        }
        keep(key, std::move(body), it->second.metadata);
        uploads_.erase(it);
        return answer(200, "<CompleteMultipartUploadResult><ETag>" + objects[key].etag +
                               "</ETag></CompleteMultipartUploadResult>");
    }
};

}  // namespace dc::assets::test
