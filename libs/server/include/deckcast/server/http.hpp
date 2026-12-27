// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The requests and the replies of a DeckCast server. They have no type of the web framework, so a handler can run in a
/// test with no network.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/net/http.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace dc::server {

/// One request that arrived.
struct HttpRequest {
    std::string method{"GET"};          ///< The method in upper-case letters.
    std::string path;                   ///< The path as it arrived, with its % codes and with no query.
    std::string query;                  ///< The query as it arrived, with no "?".
    net::Fields headers;                ///< The headers. The names have lower-case letters.
    std::string_view body;              ///< The body. It is valid as long as owner lives.
    std::shared_ptr<const void> owner;  ///< Keeps the memory of the body.
    std::string address;                ///< The IP address of the caller, or of the proxy before the server.
    bool plain{false};                  ///< It arrived at the second port. Refer to PlainPort.
    net::Fields params;                 ///< The parts of the path that the route names. The router fills them.

    /// Gives the value of a header, or an empty text. Write the name in lower-case letters.
    [[nodiscard]] std::string_view header(std::string_view name) const noexcept;

    /// Gives a named part of the path, or an empty text.
    [[nodiscard]] std::string_view param(std::string_view name) const noexcept;

    /// Reads a named part of the path as an ID, which is a whole number larger than 0.
    [[nodiscard]] Result<s64> id(std::string_view name) const;

    /// Reads the values of the query, in their order. A value with an incorrect % code keeps it.
    [[nodiscard]] net::Fields query_values() const;
};

/// A part of a file that a reply sends.
struct FilePart {
    std::filesystem::path path;  ///< The file.
    u64 offset{0};               ///< The first byte.
    u64 length{0};               ///< The number of bytes. 0 sends all bytes to the end of the file.
};

/// The answer to a request.
struct HttpReply {
    int status{200};                               ///< The HTTP status.
    std::string content_type{"application/json"};  ///< The type of the body or the file.
    net::Fields headers;                           ///< Extra headers.
    std::string body;                              ///< The body. Not used when file has a value.
    std::optional<FilePart> file;                  ///< The file to send in place of the body.

    /// Makes a reply with a JSON text.
    [[nodiscard]] static HttpReply json(std::string body, int status = 200);

    /// Makes the reply with a file, or with the part of it that the header "Range" asks for (status 206).
    [[nodiscard]] static HttpReply of_file(const HttpRequest& request, const std::filesystem::path& file,
                                           std::string content_type = "application/octet-stream");

    /// Makes a reply with no body.
    [[nodiscard]] static HttpReply empty(int status = 204);

    /// Makes the JSON reply of an error, with the status of its code.
    [[nodiscard]] static HttpReply error(const Error& error);

    /// Makes the JSON reply of an error that is only for the API, for example 413 with the code "too_large".
    [[nodiscard]] static HttpReply error(int status, std::string_view code, std::string_view message);
};

/// Gives a time in seconds since 1970 as the date of an HTTP header, for example "Sun, 06 Nov 1994 08:49:37 GMT".
[[nodiscard]] std::string http_date(s64 unix_seconds);

/// Replaces the % codes of a part of a path. "+" stays. Gives no value for an incorrect code and for a zero byte.
[[nodiscard]] std::optional<std::string> decode_percent(std::string_view text);

}  // namespace dc::server
