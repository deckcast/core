// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An HttpClient for tests: it gives prepared responses and records the requests.

#include <deckcast/net/http.hpp>

#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace dc::net::test {

/// Gives prepared responses in order and records each request. When no response is left, it gives
/// a status of 404.
class FakeHttpClient final : public HttpClient {
public:
    /// Adds a response with a status, a body and headers.
    void add(int status, std::string body, Fields headers = {}) {
        HttpResponse response;
        response.status = status;
        response.body = std::move(body);
        response.headers = std::move(headers);
        const std::lock_guard lock(mutex_);
        responses_.emplace_back(std::move(response));
    }

    /// Adds a failure of send(), as for a connection failure.
    void add_failure() {
        const std::lock_guard lock(mutex_);
        responses_.emplace_back(fail(ErrorCode::io, "The fake connection failed"));
    }

    /// Records the request and gives the next prepared response.
    Result<HttpResponse> send(const HttpRequest& request) override {
        const std::lock_guard lock(mutex_);
        requests.push_back(request);
        if (responses_.empty()) {
            HttpResponse missing;
            missing.status = 404;
            return missing;
        }
        auto next = std::move(responses_.front());
        responses_.pop_front();
        if (next.ok()) {
            next.value().final_url = request.url;
        }
        return next;
    }

    std::vector<HttpRequest> requests;  ///< The requests, in order.

private:
    std::mutex mutex_;
    std::deque<Result<HttpResponse>> responses_;
};

/// Gives the value of the first request header with a name, or an empty string.
inline std::string request_header(const HttpRequest& request, const std::string& name) {
    for (const auto& [key, value] : request.headers) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

}  // namespace dc::net::test
