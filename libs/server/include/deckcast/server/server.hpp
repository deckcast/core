// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The web server of the DeckCast programs. A program gives the routes, the roles and the ways to sign in. The server
/// checks each request and runs its handler on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/thread_pool.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/server/http.hpp>
#include <deckcast/server/live.hpp>
#include <deckcast/server/live_session.hpp>
#include <deckcast/server/roles.hpp>
#include <deckcast/server/router.hpp>
#include <deckcast/server/settings.hpp>
#include <deckcast/server/sign_in.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace dc::server {

/// What a program gives to its server.
struct Api {
    Router router;                                       ///< The routes.
    std::vector<LiveRoute> live;                         ///< The paths for live connections.
    Roles roles;                                         ///< The roles and their permissions.
    std::vector<std::unique_ptr<SignInMethod>> sign_in;  ///< The ways to sign in, in their order.
};

/// A second port with plain HTTP, for a page that each person on the local network can open. A phone shows a warning
/// for the certificate that a program makes for itself, so such a page cannot use the main port. Only the routes with
/// Access::open below the path answer on it. All the other routes and the live connections give the status 404.
struct PlainPort {
    std::string path;  ///< The first part of the paths, for example "/tonight". Empty opens no second port.
    u16 port{0};       ///< The TCP port. When it is not free, the system selects a different one.
};

/// The options of a server.
struct ServerOptions {
    ServerSettings settings;       ///< The settings from the file.
    std::string name{"DeckCast"};  ///< The value of the Server header.
    bool end_on_signals{false};    ///< SIGINT and SIGTERM end wait_for(). For a program with no window.
    PlainPort plain{};             ///< The second port.
};

/// The base class of the servers. It has all the rules and no network. A derived class moves the requests.
///
/// Each check happens before the work that it protects: the state of the server, the route, the size of the body and
/// the number of waiting requests on the network thread, then the sign-in and the permission on the worker.
class HttpServer {
public:
    /// Closes the server.
    virtual ~HttpServer() = default;

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    /// Opens the port when necessary and accepts requests.
    [[nodiscard]] Result<void> start();

    /// Refuses new connections and requests, and closes the live connections. Requests that run get their replies.
    /// start() accepts requests again.
    void stop();

    /// Tells if the server accepts requests.
    [[nodiscard]] bool running() const noexcept { return accepting_; }

    /// Gives the TCP port, or 0 when no port is open.
    [[nodiscard]] virtual u16 port() const noexcept = 0;

    /// Gives the port of ServerOptions::plain, or 0 when it is not open.
    [[nodiscard]] virtual u16 plain_port() const noexcept { return 0; }

    /// Waits for a time. Gives false when the program must end, because of end() or a signal. A program with no window
    /// can use it for its main loop and do its regular work between the calls.
    [[nodiscard]] bool wait_for(std::chrono::milliseconds time);

    /// Makes wait_for() give false.
    void end();

protected:
    /// Sends a reply. Any thread can call it, one time for each request.
    using Send = std::function<void(HttpReply)>;

    /// Keeps the API and starts the workers.
    HttpServer(Api api, ServerOptions options);

    /// Opens the port. start() calls it until it succeeds one time.
    [[nodiscard]] virtual Result<void> open() = 0;

    /// Answers a request. It does not wait: the reply comes from this thread for a refused request, and from a worker
    /// for a handler.
    void handle(HttpRequest request, Send send);

    /// Waits until each accepted request has its reply. A derived class calls it in its destructor, after stop(), while
    /// it can still send the replies.
    void finish_requests() const;

    /// Gives the largest body that a route permits.
    [[nodiscard]] u64 max_body() const noexcept;

    /// Starts a live connection. The transport must work until its close() or until live_ended(). Gives null when the
    /// server refuses the connection; the transport is then closed.
    [[nodiscard]] std::shared_ptr<LiveSession> live_opened(HttpRequest request,
                                                           std::shared_ptr<LiveTransport> transport);

    /// Takes a message of a live connection. Call it from one thread for each connection, in the order of arrival.
    void live_message(const std::shared_ptr<LiveSession>& session, std::string message);

    /// Notes a sign of life with no message, for example a pong.
    static void live_heard(const std::shared_ptr<LiveSession>& session);

    /// Ends a live connection that the other side closed. More than one call is permitted.
    void live_ended(const std::shared_ptr<LiveSession>& session);

    /// Closes the live connections that gave no sign of life for a time. 0 closes all.
    void close_live(CloseCode code, std::string_view why, std::chrono::nanoseconds silent_for);

    /// Gives the paths of the live routes.
    [[nodiscard]] const std::vector<LiveRoute>& live_routes() const noexcept { return api_.live; }

    /// Gives the options.
    [[nodiscard]] const ServerOptions& options() const noexcept { return options_; }

private:
    friend class LiveSession;

    /// Tells if a route can answer a request that arrived at the second port.
    [[nodiscard]] bool is_plain(const Route* route, std::string_view path) const noexcept;

    /// Adds an event of a live connection for the workers.
    void add_event(const std::shared_ptr<LiveSession>& session, LiveSession::Event event);

    /// Works on the events of a live connection until none waits.
    void work_on(const std::shared_ptr<LiveSession>& session);

    /// Does the work of one event.
    void use_event(const std::shared_ptr<LiveSession>& session, LiveSession::Event event);

    /// Signs in, checks the permission and runs the handler.
    [[nodiscard]] HttpReply run(const Route& route, const HttpRequest& request) const;

    /// Asks the sign-in methods. Gives the caller, or the reply that refuses it.
    [[nodiscard]] std::variant<Caller, HttpReply> sign_in(const HttpRequest& request) const;

    Api api_;
    ServerOptions options_;
    bool open_{false};
    std::atomic<bool> accepting_{false};
    std::atomic<u32> waiting_{0};  ///< The requests that wait for a worker.
    std::atomic<u32> active_{0};   ///< The requests with no reply, and the live connections with a worker.
    std::mutex mutex_;
    std::condition_variable ended_condition_;
    bool ended_{false};
    std::mutex live_mutex_;
    std::vector<std::weak_ptr<LiveSession>> sessions_;
    ThreadPool workers_;  ///< The last member, so that the workers end before the other members.
};

/// Tells if this build has a web server (the build option DC_WITH_SERVER).
[[nodiscard]] bool has_web_server() noexcept;

/// Makes the web server. It checks the settings and the routes, and opens no port before start(). A process can make
/// one web server, because the framework permits only one. Gives ErrorCode::unsupported in a build with no web server.
[[nodiscard]] Result<std::unique_ptr<HttpServer>> make_web_server(Api api, ServerOptions options);

}  // namespace dc::server
