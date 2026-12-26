// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/server_link.hpp>

#include <deckcast/client/api_error.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <utility>

namespace dc::client {

/// Gives the name that a window shows.
std::string_view to_string(LinkState state) noexcept {
    switch (state) {
        case LinkState::off: return "Off";
        case LinkState::online: return "Online";
        case LinkState::offline: return "Offline";
    }
    return "Off";
}

/// Removes each "/" at the end of the address, because the prefix starts with one.
ServerLink::ServerLink(LinkSettings settings, std::shared_ptr<net::HttpClient> client, std::string prefix)
    : settings_(std::move(settings)), client_(std::move(client)) {
    const usize end = settings_.url.find_last_not_of('/');
    if (end != std::string::npos) {
        base_ = settings_.url.substr(0, end + 1) + prefix;
    }
}

/// Uses a short timeout, so that the state changes soon after the server stops.
LinkState ServerLink::check() {
    if (!usable()) {
        return set(LinkState::off, "Off");
    }
    ApiRequest request;
    request.path = "/status";
    request.timeout = std::chrono::milliseconds(5000);
    const auto response = send(request);
    if (!response) {
        return set(LinkState::offline, response.error().message);
    }
    auto text = read_status(response.value().body);
    if (!text) {
        return set(LinkState::offline, text.error().message);
    }
    return set(LinkState::online, std::move(text).value());
}

/// Reads the state under the lock.
LinkState ServerLink::state() const {
    const std::lock_guard lock(mutex_);
    return state_;
}

/// Copies the text under the lock.
std::string ServerLink::message() const {
    const std::lock_guard lock(mutex_);
    return message_;
}

/// Uses the token only when the request has no Authorization header of its own.
Result<net::HttpRequest> ServerLink::prepare(const ApiRequest& request) const {
    if (!usable()) {
        return fail(ErrorCode::unsupported, "The connection to the server is off.");
    }
    net::HttpRequest out;
    out.method = request.method;
    out.url = base_ + request.path;
    out.headers = request.headers;
    out.body = request.body;
    out.timeout = request.timeout;
    const bool has_own = std::ranges::any_of(out.headers, [](const auto& h) { return h.first == "Authorization"; });
    if (!has_own && !settings_.token.empty()) {
        out.headers.emplace_back("Authorization", "Bearer " + settings_.token);
    }
    return out;
}

/// Sends the prepared request.
Result<net::HttpResponse> ServerLink::exchange(const ApiRequest& request) {
    const auto prepared = prepare(request);
    if (!prepared) {
        return prepared.error();
    }
    return client_->send(prepared.value());
}

/// Turns a status of 400 or more into an error.
Result<net::HttpResponse> ServerLink::send(const ApiRequest& request) {
    auto response = exchange(request);
    if (response && response.value().status >= 400) {
        return read_error(response.value().status, response.value().body);
    }
    return response;
}

/// Leaves the file to the client.
Result<net::DownloadResult> ServerLink::download(const ApiRequest& request, const std::filesystem::path& file,
                                                 const net::DownloadOptions& options) {
    const auto prepared = prepare(request);
    if (!prepared) {
        return prepared.error();
    }
    return client_->download(prepared.value(), file, options);
}

/// Gives the name of the service and its version, when the body has them.
Result<std::string> ServerLink::read_status(const std::string& body) {
    const auto json = nlohmann::json::parse(body, nullptr, false);
    std::string text;
    for (const char* key : {"service", "version"}) {
        if (json.is_object() && json.contains(key) && json[key].is_string()) {
            text += (text.empty() ? "" : " ") + json[key].get<std::string>();
        }
    }
    return text.empty() ? std::string("Online") : text;
}

/// Changes both values together.
LinkState ServerLink::set(LinkState state, std::string message) {
    const std::lock_guard lock(mutex_);
    state_ = state;
    message_ = std::move(message);
    return state;
}

}  // namespace dc::client
