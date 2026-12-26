// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/net/http.hpp>

#include <deckcast/base/types.hpp>

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

namespace dc::net {

namespace {

/// Starts libcurl one time for the process. libcurl does not stop again before the process ends.
bool global_init() {
    static const bool ok = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    return ok;
}

using text::trim;

/// Collects the response of one transfer.
struct Transfer {
    HttpResponse response;  ///< The response so far.
    usize max_body{0};      ///< The largest body that the client accepts.
    bool too_large{false};  ///< True when the body was larger than max_body.
};

/// Receives body data from libcurl.
usize dc_net_write_body(char* data, usize size, usize count, void* user) {
    auto* transfer = static_cast<Transfer*>(user);
    const usize bytes = size * count;
    if (transfer->response.body.size() + bytes > transfer->max_body) {
        transfer->too_large = true;
        return 0;  // Stops the transfer.
    }
    transfer->response.body.append(data, bytes);
    return bytes;
}

/// Receives one header line from libcurl. A status line starts a new response (after a redirect).
usize dc_net_write_header(char* data, usize size, usize count, void* user) {
    auto* transfer = static_cast<Transfer*>(user);
    const usize bytes = size * count;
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

/// Opens a file with a C mode, also for a path with characters outside ASCII on Windows.
std::FILE* open_c_file(const std::filesystem::path& path, bool append) {
#if defined(_WIN32)
    std::FILE* file = nullptr;
    return ::_wfopen_s(&file, path.c_str(), append ? L"ab" : L"wb") == 0 ? file : nullptr;
#else
    return std::fopen(path.c_str(), append ? "ab" : "wb");
#endif
}

/// The state of one download to a file.
struct FileTransfer {
    CURL* handle{nullptr};                    ///< The libcurl handle, to read the status.
    std::filesystem::path part;               ///< The ".part" file.
    std::FILE* out{nullptr};                  ///< The open ".part" file.
    u64 offset{0};                            ///< The bytes in the ".part" file before this transfer.
    u64 received{0};                          ///< The bytes that this transfer wrote.
    long status{0};                           ///< The status of the response that gives the body.
    bool checked{false};                      ///< True after the first block checked the status.
    bool write_failed{false};                 ///< True when the file write failed.
    bool stopped{false};                      ///< True when the progress callback stopped the transfer.
    const DownloadOptions* options{nullptr};  ///< The download settings.
};

/// Receives body data of a download from libcurl and writes it to the ".part" file. The first block
/// checks the status: an error status writes nothing, and a 200 to a range request starts the file again.
usize dc_net_write_file(char* data, usize size, usize count, void* user) {
    auto* t = static_cast<FileTransfer*>(user);
    const usize bytes = size * count;
    if (!t->checked) {
        t->checked = true;
        curl_easy_getinfo(t->handle, CURLINFO_RESPONSE_CODE, &t->status);
        if (t->status >= 200 && t->status < 300) {
            const bool restart = t->status != 206;
            if (restart && t->offset > 0) {
                t->offset = 0;
            }
            t->out = open_c_file(t->part, !restart);
            if (t->out == nullptr) {
                t->write_failed = true;
                return 0;
            }
        }
    }
    if (t->out == nullptr) {
        return bytes;  // An error page: read it, but do not keep it.
    }
    if (std::fwrite(data, 1, bytes, t->out) != bytes) {
        t->write_failed = true;
        return 0;
    }
    t->received += bytes;
    return bytes;
}

/// Gives the progress of a download to the progress callback. A nonzero result stops the transfer.
int dc_net_download_progress(void* user, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t) {
    auto* t = static_cast<FileTransfer*>(user);
    if (!t->options->progress || now <= 0 || t->out == nullptr) {
        return 0;
    }
    const u64 expected = total > 0 ? t->offset + static_cast<u64>(total) : 0;
    if (!t->options->progress(t->offset + t->received, expected)) {
        t->stopped = true;
        return 1;
    }
    return 0;
}

/// Changes a fingerprint from hexadecimal digits to the form of libcurl. An incorrect fingerprint gives a text that no
/// server matches.
std::string pinned_key_text(std::string_view hex) {
    std::vector<u8> bytes;
    for (usize i = 0; i + 2 <= hex.size(); i += 2) {
        u8 byte = 0;
        const auto [end, error] = std::from_chars(hex.data() + i, hex.data() + i + 2, byte, 16);
        if (error != std::errc{} || end != hex.data() + i + 2) {
            break;
        }
        bytes.push_back(byte);
    }
    return "sha256//" + to_base64(bytes);
}

/// An HttpClient that uses one libcurl easy handle.
class CurlClient final : public HttpClient {
public:
    /// Makes the client and its libcurl handle.
    explicit CurlClient(CurlClientOptions options)
        : options_(std::move(options)), pinned_(pinned_key_text(options_.pinned_key)), handle_(curl_easy_init()) {}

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
        if (!set_identity(h)) {
            return fail(ErrorCode::unsupported, "The TLS library of libcurl cannot check the key of a server");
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

    /// Downloads a body to a file with libcurl, block by block, with a resume of the ".part" file.
    Result<DownloadResult> download(const HttpRequest& request, const std::filesystem::path& file,
                                    const DownloadOptions& options) override {
        bool restart = false;
        auto result = download_once(request, file, options, restart);
        if (restart) {
            DownloadOptions again = options;
            again.resume = false;
            result = download_once(request, file, again, restart);
        }
        return result;
    }

private:
    /// Sets the name of the program, the use of a proxy, and how libcurl checks the server. Gives false when libcurl
    /// cannot check a pinned key. The request must then not start, because nothing would check the server.
    [[nodiscard]] bool set_identity(CURL* h) const {
        if (!options_.user_agent.empty()) {
            curl_easy_setopt(h, CURLOPT_USERAGENT, options_.user_agent.c_str());
        }
        if (!options_.use_proxy) {
            curl_easy_setopt(h, CURLOPT_PROXY, "");  // An empty text turns the settings of the environment off.
        }
        if (!options_.ca_bundle.empty()) {
            curl_easy_setopt(h, CURLOPT_CAINFO, options_.ca_bundle.c_str());
        }
        if (!options_.pinned_key.empty()) {
            if (curl_easy_setopt(h, CURLOPT_PINNEDPUBLICKEY, pinned_.c_str()) != CURLE_OK) {
                return false;
            }
            // The key identifies the server, so the issuer and the name of the certificate do not count.
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 0L);
        }
        return true;
    }

    /// Makes one download attempt. It sets restart when the server refuses the range of the ".part"
    /// file (status 416); the file is then removed, and the caller tries once more from the start.
    Result<DownloadResult> download_once(const HttpRequest& request, const std::filesystem::path& file,
                                         const DownloadOptions& options, bool& restart) {
        restart = false;
        if (handle_ == nullptr) {
            return fail(ErrorCode::internal, "libcurl did not start");
        }
        if (request.url.empty()) {
            return fail(ErrorCode::invalid_argument, "The request has no URL");
        }
        std::error_code ec;
        FileTransfer t;
        t.part = part_file(file);
        t.options = &options;
        if (options.resume) {
            const auto size = std::filesystem::file_size(t.part, ec);
            t.offset = ec ? 0 : static_cast<u64>(size);
        } else {
            std::filesystem::remove(t.part, ec);
        }

        const std::lock_guard lock(mutex_);
        CURL* h = handle_;
        curl_easy_reset(h);
        t.handle = h;
        char error_text[CURL_ERROR_SIZE] = {};
        const auto idle_s = std::max<long>(1, static_cast<long>(request.timeout.count() / 1000));

        curl_easy_setopt(h, CURLOPT_URL, request.url.c_str());
        curl_easy_setopt(h, CURLOPT_ERRORBUFFER, error_text);
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, options_.max_redirects > 0 ? 1L : 0L);
        curl_easy_setopt(h, CURLOPT_MAXREDIRS, static_cast<long>(options_.max_redirects));
        curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, idle_s);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);     // Less than 1 byte per second for idle_s
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, idle_s);  // seconds stops the transfer.
        curl_easy_setopt(h, CURLOPT_HTTPGET, 1L);
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, dc_net_write_file);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &t);
        curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, dc_net_download_progress);
        curl_easy_setopt(h, CURLOPT_XFERINFODATA, &t);
        std::string range;
        if (t.offset > 0) {
            // CURLOPT_RANGE, not CURLOPT_RESUME_FROM_LARGE: libcurl then accepts a 200 response,
            // and the write callback starts the file again.
            range = std::to_string(t.offset) + "-";
            curl_easy_setopt(h, CURLOPT_RANGE, range.c_str());
        }
        if (!set_identity(h)) {
            return fail(ErrorCode::unsupported, "The TLS library of libcurl cannot check the key of a server");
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
        bool closed = true;
        if (t.out != nullptr) {
            closed = std::fclose(t.out) == 0;
            t.out = nullptr;
        }
        long status = t.status;
        if (status == 0) {
            curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
        }
        const char* final_url = nullptr;
        curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &final_url);

        if (t.stopped) {
            return fail(ErrorCode::conflict, "The download of " + request.url + " was stopped");
        }
        if (t.write_failed || !closed) {
            return fail(ErrorCode::io, "Cannot write " + t.part.string());
        }
        if (status == 416 && t.offset > 0) {
            // The ".part" file is not a start of this file, or it is complete: start again.
            std::filesystem::remove(t.part, ec);
            restart = true;
            return fail(ErrorCode::io, "The server refused the range of " + t.part.string());
        }
        if (status >= 400) {
            std::filesystem::remove(t.part, ec);
            return fail(status == 404 ? ErrorCode::not_found : ErrorCode::io,
                        "The download of " + request.url + " gave the status " + std::to_string(status));
        }
        if (code != CURLE_OK) {
            const std::string detail = error_text[0] != '\0' ? error_text : curl_easy_strerror(code);
            return fail(ErrorCode::io, "The download of " + request.url + " failed: " + detail);
        }
        if (t.out == nullptr && !t.checked) {
            // An empty body: make an empty file.
            std::FILE* empty = open_c_file(t.part, false);
            if (empty == nullptr || std::fclose(empty) != 0) {
                return fail(ErrorCode::io, "Cannot write " + t.part.string());
            }
            t.offset = 0;
        }
        std::filesystem::rename(t.part, file, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot rename " + t.part.string() + ": " + ec.message());
        }
        DownloadResult result;
        result.status = static_cast<int>(status);
        result.bytes = t.offset + t.received;
        result.resumed_from = t.offset;
        result.final_url = final_url != nullptr ? final_url : request.url;
        return result;
    }

    CurlClientOptions options_;
    std::string pinned_;  ///< The pinned key in the form of libcurl.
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
