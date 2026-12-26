// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// HTTP requests: a client interface, a libcurl client, a rate limiter and retries.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::net {

/// A list of header or query fields, in order. Names can repeat.
using Fields = std::vector<std::pair<std::string, std::string>>;

/// An HTTP request.
struct HttpRequest {
    std::string method{"GET"};                 ///< The method, for example "GET" or "POST".
    std::string url;                           ///< The complete URL, with the query string.
    Fields headers;                            ///< Extra request headers.
    std::string body;                          ///< The request body. Empty for GET.
    std::chrono::milliseconds timeout{20000};  ///< The longest time for the complete request.
};

/// An HTTP response. A status of 400 or more is a response, not a failure of send().
struct HttpResponse {
    int status{0};          ///< The HTTP status code, for example 200 or 404.
    Fields headers;         ///< The response headers of the last response (after redirects).
    std::string body;       ///< The response body.
    std::string final_url;  ///< The URL after redirects.

    /// Gives the value of the first header with a name, case ignored, or an empty string.
    [[nodiscard]] std::string header(std::string_view name) const;
};

/// The settings of HttpClient::download().
struct DownloadOptions {
    /// Continue the ".part" file of an earlier download with a Range request. A server that does not
    /// give the range sends the whole file again.
    bool resume{true};
    /// Called after each block of data with the bytes of the file so far and the expected total
    /// (0 when the server does not tell it). Return false to stop the download. The ".part" file
    /// then stays for a later resume.
    std::function<bool(u64 received, u64 total)> progress;
};

/// The result of HttpClient::download().
struct DownloadResult {
    int status{0};          ///< The HTTP status of the last response: 200, or 206 for a resume.
    u64 bytes{0};           ///< The size of the complete file.
    u64 resumed_from{0};    ///< The bytes that came from the ".part" file of an earlier download.
    std::string final_url;  ///< The URL after redirects.
};

/// Sends HTTP requests. The products and the tests can give their own implementation.
class HttpClient {
public:
    /// Releases the client.
    virtual ~HttpClient() = default;

    /// Sends a request and gives the response. It fails with io when no response arrives, for
    /// example for a connection, DNS, TLS or timeout failure.
    [[nodiscard]] virtual Result<HttpResponse> send(const HttpRequest& request) = 0;

    /// Downloads the body of a GET request to a file, for bodies that are too large for memory. The
    /// data goes to the file name with ".part" added, which becomes the file when all data is there.
    /// An existing file is replaced. A status of 404 gives not_found, and another status of 400 or
    /// more gives io; both remove the ".part" file. A stop from the progress callback gives
    /// conflict. This implementation calls send() and writes the body. The libcurl client writes
    /// each block when it arrives, and request.timeout is then the longest time with no data.
    [[nodiscard]] virtual Result<DownloadResult> download(const HttpRequest& request, const std::filesystem::path& file,
                                                          const DownloadOptions& options = {});
};

/// Gives the ".part" file of a download to a file.
[[nodiscard]] std::filesystem::path part_file(const std::filesystem::path& file);

/// The settings of the libcurl client.
struct CurlClientOptions {
    /// The User-Agent header. Metadata services need one that names the product, its version and
    /// a contact, for example "DeckCast-Label/1.2 ( https://example.org/contact )".
    std::string user_agent;
    std::string ca_bundle;       ///< A CA certificate file. Empty uses the default of libcurl.
    int max_redirects{5};        ///< The most redirects to follow.
    usize max_body{64U << 20U};  ///< The largest response body, in bytes. A larger body fails with io.
    /// The fingerprint of the key of the server, as in TlsOptions::pinned_key. When it has a value, an encrypted
    /// connection accepts only this server.
    std::string pinned_key{};
    /// Uses the proxy settings of the environment. A server on the local network needs false, because a proxy cannot
    /// reach it.
    bool use_proxy{true};
};

/// Makes an HTTP client that uses libcurl. One client sends one request at a time; requests from
/// several threads wait for each other. The proxy settings of the environment are http_proxy, https_proxy
/// and no_proxy.
[[nodiscard]] std::unique_ptr<HttpClient> make_curl_client(const CurlClientOptions& options);

/// Encodes text for a URL query or path: letters, digits and "-._~" stay, other bytes become %XX.
[[nodiscard]] std::string url_encode(std::string_view text);

/// Makes a query string from fields: "?a=1&b=2", or an empty string for no fields.
[[nodiscard]] std::string query_string(const Fields& fields);

/// Makes sure that requests start at least an interval apart. Thread-safe.
class RateLimiter {
public:
    /// Makes a limiter with a minimum interval between requests.
    explicit RateLimiter(std::chrono::milliseconds interval) : interval_(interval) {}

    /// Waits until the next request can start, and reserves that time.
    void wait();

    /// Moves the next permitted start to at least a time from now, for example after a 429 response.
    void hold_for(std::chrono::milliseconds duration);

private:
    std::mutex mutex_;
    std::chrono::milliseconds interval_;
    std::chrono::steady_clock::time_point next_{};
};

/// The retry settings of send_with_retry().
struct RetryPolicy {
    int max_attempts{3};                          ///< The most attempts, the first included.
    std::chrono::milliseconds first_delay{1000};  ///< The delay before the second attempt. It doubles each time.
    std::chrono::milliseconds max_delay{30000};   ///< The longest delay, also for a Retry-After header.
};

/// Sends a request through a rate limiter. It tries again after a failure of send(), or a status of
/// 429, 502, 503 or 504. It uses the Retry-After header (in seconds) when the response has one.
[[nodiscard]] Result<HttpResponse> send_with_retry(HttpClient& client, const HttpRequest& request, RateLimiter& limiter,
                                                   const RetryPolicy& policy = {});

}  // namespace dc::net
