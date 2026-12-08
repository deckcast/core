// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/http.hpp>

#include <curl/curl.h>

#include <cctype>
#include <mutex>
#include <string>

namespace dc::net {

namespace {

/// Starts libcurl one time for the process. libcurl does not stop again before the process ends.
bool global_init() {
    static const bool ok = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    return ok;
}

/// Removes spaces and tabs at the two ends of text.
std::string_view trim(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    return text;
}

/// Collects the response of one transfer.
struct Transfer {
    HttpResponse response;    ///< The response so far.
    std::size_t max_body{0};  ///< The largest body that the client accepts.
    bool too_large{false};    ///< True when the body was larger than max_body.
};

/// Receives body data from libcurl.
std::size_t dc_net_write_body(char* data, std::size_t size, std::size_t count, void* user) {
    auto* transfer = static_cast<Transfer*>(user);
    const std::size_t bytes = size * count;
    if (transfer->response.body.size() + bytes > transfer->max_body) {
        transfer->too_large = true;
        return 0;  // Stops the transfer.
    }
    transfer->response.body.append(data, bytes);
    return bytes;
}

/// Receives one header line from libcurl. A status line starts a new response (after a redirect).
std::size_t dc_net_write_header(char* data, std::size_t size, std::size_t count, void* user) {
    auto* transfer = static_cast<Transfer*>(user);
    const std::size_t bytes = size * count;
    const std::string_view line(data, bytes);
    if (line.starts_with("HTTP/")) {
        transfer->response.headers.clear();
        return bytes;
    }
    const auto colon = line.find(':');
    if (colon != std::string_view::npos) {
        transfer->response.headers.emplace_back(std::string(trim(line.substr(0, colon))),
                                                std::string(trim(line.substr(colon + 1))));
    }
    return bytes;
}

/// An HttpClient that uses one libcurl easy handle.
class CurlClient final : public HttpClient {
public:
    /// Makes the client and its libcurl handle.
    explicit CurlClient(CurlClientOptions options) : options_(std::move(options)), handle_(curl_easy_init()) {}

    /// Releases the libcurl handle.
    ~CurlClient() override {
        if (handle_ != nullptr) {
            curl_easy_cleanup(handle_);
        }
    }

    CurlClient(const CurlClient&) = delete;
    CurlClient& operator=(const CurlClient&) = delete;

    /// Sends a request with libcurl.
    Result<HttpResponse> send(const HttpRequest& request) override {
        if (handle_ == nullptr) {
            return fail(ErrorCode::internal, "libcurl did not start");
        }
        if (request.url.empty()) {
            return fail(ErrorCode::invalid_argument, "The request has no URL");
        }
        const std::lock_guard lock(mutex_);
        CURL* h = handle_;
        curl_easy_reset(h);

        Transfer transfer;
        transfer.max_body = options_.max_body;
        char error_text[CURL_ERROR_SIZE] = {};

        curl_easy_setopt(h, CURLOPT_URL, request.url.c_str());
        curl_easy_setopt(h, CURLOPT_ERRORBUFFER, error_text);
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, options_.max_redirects > 0 ? 1L : 0L);
        curl_easy_setopt(h, CURLOPT_MAXREDIRS, static_cast<long>(options_.max_redirects));
        curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, static_cast<long>(request.timeout.count()));
        curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");  // Every encoding that libcurl can decode.
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, dc_net_write_body);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &transfer);
        curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, dc_net_write_header);
        curl_easy_setopt(h, CURLOPT_HEADERDATA, &transfer);
        if (!options_.user_agent.empty()) {
            curl_easy_setopt(h, CURLOPT_USERAGENT, options_.user_agent.c_str());
        }
        if (!options_.ca_bundle.empty()) {
            curl_easy_setopt(h, CURLOPT_CAINFO, options_.ca_bundle.c_str());
        }
        if (request.method == "GET") {
            curl_easy_setopt(h, CURLOPT_HTTPGET, 1L);
        } else if (request.method == "HEAD") {
            curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
        } else {
            curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, request.method.c_str());
        }
        if (!request.body.empty() || request.method == "POST" || request.method == "PUT") {
            curl_easy_setopt(h, CURLOPT_POSTFIELDS, request.body.data());
            curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
        }

        curl_slist* headers = nullptr;
        for (const auto& [name, value] : request.headers) {
            const std::string line = name + ": " + value;
            curl_slist* next = curl_slist_append(headers, line.c_str());
            if (next == nullptr) {
                curl_slist_free_all(headers);
                return fail(ErrorCode::internal, "Out of memory for the request headers");
            }
            headers = next;
        }
        curl_easy_setopt(h, CURLOPT_HTTPHEADER, headers);

        const CURLcode code = curl_easy_perform(h);
        curl_slist_free_all(headers);
        curl_easy_setopt(h, CURLOPT_HTTPHEADER, nullptr);

        if (transfer.too_large) {
            return fail(ErrorCode::io, "The response body of " + request.url + " is larger than the limit");
        }
        if (code != CURLE_OK) {
            const std::string detail = error_text[0] != '\0' ? error_text : curl_easy_strerror(code);
            return fail(ErrorCode::io, "The request to " + request.url + " failed: " + detail);
        }
        long status = 0;
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
        transfer.response.status = static_cast<int>(status);
        const char* final_url = nullptr;
        curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &final_url);
        transfer.response.final_url = final_url != nullptr ? final_url : request.url;
        return std::move(transfer.response);
    }

private:
    CurlClientOptions options_;
    CURL* handle_{nullptr};
    std::mutex mutex_;
};

}  // namespace

/// Makes an HTTP client that uses libcurl.
std::unique_ptr<HttpClient> make_curl_client(const CurlClientOptions& options) {
    global_init();
    return std::make_unique<CurlClient>(options);
}

}  // namespace dc::net
