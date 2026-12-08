// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/http.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <thread>

namespace dc::net {

namespace {

/// Tells if two texts are the same, ASCII case ignored.
bool same_ignoring_case(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// Tells if a status asks for a later retry.
bool retry_status(int status) noexcept {
    return status == 429 || status == 502 || status == 503 || status == 504;
}

}  // namespace

/// Gives the value of the first header with a name.
std::string HttpResponse::header(std::string_view name) const {
    for (const auto& [key, value] : headers) {
        if (same_ignoring_case(key, name)) {
            return value;
        }
    }
    return {};
}

/// Encodes text for a URL.
std::string url_encode(std::string_view text) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 3);
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) != 0 || c == '-' || c == '.' || c == '_' || c == '~') {
            out += c;
        } else {
            out += '%';
            out += hex[u >> 4U];
            out += hex[u & 0x0FU];
        }
    }
    return out;
}

/// Makes a query string from fields.
std::string query_string(const Fields& fields) {
    std::string out;
    for (const auto& [name, value] : fields) {
        out += out.empty() ? '?' : '&';
        out += url_encode(name);
        out += '=';
        out += url_encode(value);
    }
    return out;
}

/// Waits until the next request can start.
void RateLimiter::wait() {
    std::chrono::steady_clock::time_point start;
    {
        const std::lock_guard lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        start = std::max(now, next_);
        next_ = start + interval_;
    }
    std::this_thread::sleep_until(start);
}

/// Moves the next permitted start to at least a time from now.
void RateLimiter::hold_for(std::chrono::milliseconds duration) {
    const std::lock_guard lock(mutex_);
    next_ = std::max(next_, std::chrono::steady_clock::now() + duration);
}

/// Sends a request through a rate limiter, with retries.
Result<HttpResponse> send_with_retry(HttpClient& client, const HttpRequest& request, RateLimiter& limiter,
                                     const RetryPolicy& policy) {
    auto delay = policy.first_delay;
    const int attempts = std::max(policy.max_attempts, 1);
    for (int attempt = 1;; ++attempt) {
        limiter.wait();
        auto response = client.send(request);
        const bool retry = !response.ok() || retry_status(response.value().status);
        if (!retry || attempt >= attempts) {
            return response;
        }
        auto wait_for = delay;
        if (response.ok()) {
            const std::string after = response.value().header("Retry-After");
            int seconds = 0;
            const auto [end, ec] = std::from_chars(after.data(), after.data() + after.size(), seconds);
            if (ec == std::errc{} && end == after.data() + after.size() && seconds >= 0) {
                wait_for = std::chrono::seconds(seconds);
            }
        }
        limiter.hold_for(std::min(wait_for, policy.max_delay));
        delay = std::min(delay * 2, policy.max_delay);
    }
}

}  // namespace dc::net
