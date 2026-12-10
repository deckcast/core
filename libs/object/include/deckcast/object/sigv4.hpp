// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// AWS Signature Version 4: signs an HTTP request or makes a presigned URL for the S3 API.

#include <deckcast/base/result.hpp>
#include <deckcast/net/http.hpp>

#include <chrono>
#include <string>
#include <string_view>

namespace dc::object {

/// The keys of an account of an object store. Do not write them to a log or to the database.
struct Credentials {
    std::string access_key_id;      ///< The access key ID, for example "AKIAIOSFODNN7EXAMPLE".
    std::string secret_access_key;  ///< The secret access key.
    std::string session_token;      ///< The session token of temporary keys, or empty.
};

/// The SHA-256 of an empty body, in hexadecimal.
inline constexpr std::string_view empty_payload_sha256 =
    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

/// The payload hash of a request that does not sign its body.
inline constexpr std::string_view unsigned_payload = "UNSIGNED-PAYLOAD";

/// The parts of an http or https URL.
struct UrlParts {
    std::string scheme;  ///< "http" or "https", in lower case.
    std::string host;    ///< The host, with ":port" when the port is not the default of the scheme.
    std::string path;    ///< The path, "/" when the URL has none. It stays encoded.
    std::string query;   ///< The query without "?", or empty. It stays encoded.
};

/// Splits an http or https URL into its parts. It fails with invalid_argument for other URLs.
[[nodiscard]] Result<UrlParts> split_url(std::string_view url);

/// Encodes text for a path of the S3 API: letters, digits, "-._~" and "/" stay, other bytes become %XX.
[[nodiscard]] std::string encode_path(std::string_view text);

/// Gives a time in the form of the x-amz-date header, for example "20130524T000000Z" (UTC).
[[nodiscard]] std::string amz_date(std::chrono::system_clock::time_point time);

/// Gives the canonical query of a query string: the fields sorted by name and then by value, each
/// as "name=value". The fields must be encoded as url_encode() of dc_net encodes them.
[[nodiscard]] std::string canonical_query(std::string_view query);

/// Signs a request: it adds the Host, x-amz-date, x-amz-content-sha256 and, for temporary keys,
/// x-amz-security-token headers, and then the Authorization header. Each header of the request is
/// signed, so add the headers before this call. payload_sha256 is the SHA-256 of the body in
/// hexadecimal, or unsigned_payload. It fails with invalid_argument for a bad URL or empty keys.
[[nodiscard]] Result<void> sign_request(net::HttpRequest& request, const Credentials& credentials,
                                        std::string_view region, std::string_view payload_sha256,
                                        std::chrono::system_clock::time_point time, std::string_view service = "s3");

/// Makes a presigned URL: anyone with the URL can send the request until it expires. Only the Host
/// header is signed. expires must be 1 s to 7 days. It fails with invalid_argument for a bad URL,
/// empty keys or a bad time.
[[nodiscard]] Result<std::string> presign_url(std::string_view method, std::string_view url,
                                              const Credentials& credentials, std::string_view region,
                                              std::chrono::seconds expires, std::chrono::system_clock::time_point time,
                                              std::string_view service = "s3");

}  // namespace dc::object
