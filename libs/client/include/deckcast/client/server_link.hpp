// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link of a program to a DeckCast server, for example Keep or Backline. A program continues its work when the
/// server is away: the link only tells the state.

#include <deckcast/base/result.hpp>
#include <deckcast/net/http.hpp>

#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace dc::client {

/// The settings of a link.
struct LinkSettings {
    bool enabled{false};  ///< Use the server.
    std::string url;      ///< The address of the server, for example "https://keep.station.lan:8640".
    std::string token;    ///< The token of this program. It can be empty for a server that needs none.
};

/// The state of a link.
enum class LinkState {
    off,      ///< The link is turned off or has no address.
    online,   ///< The server answered the last check.
    offline,  ///< The server did not answer the last check, or refused it.
};

/// Gives the English name of a state, for example "Online".
[[nodiscard]] std::string_view to_string(LinkState state) noexcept;

/// One request to the API of the server.
struct ApiRequest {
    std::string method{"GET"};                 ///< The method.
    std::string path;                          ///< The path below the prefix of the API, for example "/assets".
    std::string body;                          ///< The body. A body needs a Content-Type in headers.
    net::Fields headers;                       ///< Extra headers. An Authorization header replaces the token.
    std::chrono::milliseconds timeout{20000};  ///< The longest time for the complete request.
};

/// The base class of the links. It adds the address and the token to each request and keeps the state. A derived class
/// adds the requests of its server.
///
/// More than one thread can use a link. The functions that send wait for the network, so call them on a worker thread.
class ServerLink {
public:
    /// Makes a link. The client sends the requests. prefix is the start of all the paths of the API.
    ServerLink(LinkSettings settings, std::shared_ptr<net::HttpClient> client, std::string prefix = "/api/v1");

    /// Releases the link.
    virtual ~ServerLink() = default;

    ServerLink(const ServerLink&) = delete;
    ServerLink& operator=(const ServerLink&) = delete;

    /// Asks the server for its state with GET /status and keeps the result.
    LinkState check();

    /// Gives the result of the last check. Safe on the UI thread.
    [[nodiscard]] LinkState state() const;

    /// Gives a text about the server, or the cause of the last failure. Safe on the UI thread.
    [[nodiscard]] std::string message() const;

    /// Sends a request and gives the response, also for a status of 400 or more. Gives ErrorCode::unsupported when the
    /// link is off, and ErrorCode::io when no response arrives.
    [[nodiscard]] Result<net::HttpResponse> exchange(const ApiRequest& request);

    /// Sends a request and gives a response with a status below 400. A different status gives the error of the server.
    [[nodiscard]] Result<net::HttpResponse> send(const ApiRequest& request);

    /// Writes the body of a GET request to a file, for bodies that are too large for memory. See
    /// net::HttpClient::download() for the options.
    [[nodiscard]] Result<net::DownloadResult> download(const ApiRequest& request, const std::filesystem::path& file,
                                                       const net::DownloadOptions& options = {});

    /// Gives the settings.
    [[nodiscard]] const LinkSettings& settings() const noexcept { return settings_; }

protected:
    /// Reads the body of GET /status and gives a text for people, for example the name and the version of the server.
    /// An error makes the link offline, for example for the wrong kind of server.
    [[nodiscard]] virtual Result<std::string> read_status(const std::string& body);

private:
    /// Tells if the link can send.
    [[nodiscard]] bool usable() const noexcept { return settings_.enabled && client_ != nullptr && !base_.empty(); }

    /// Adds the address and the token to a request. Gives ErrorCode::unsupported when the link is off.
    [[nodiscard]] Result<net::HttpRequest> prepare(const ApiRequest& request) const;

    /// Keeps the state and its text.
    LinkState set(LinkState state, std::string message);

    LinkSettings settings_;
    std::shared_ptr<net::HttpClient> client_;
    std::string base_;  ///< The address and the prefix, with no "/" at the end.
    mutable std::mutex mutex_;
    LinkState state_{LinkState::off};
    std::string message_{"Off"};
};

}  // namespace dc::client
