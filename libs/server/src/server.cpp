// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/server.hpp>

#include <algorithm>
#include <exception>
#include <optional>
#include <thread>
#include <utility>

namespace dc::server {

namespace {

/// Gives the reply for a caller that did not sign in. HTTP needs the header with the scheme.
HttpReply unauthorized(std::string_view message) {
    HttpReply reply = HttpReply::error(401, "unauthorized", message);
    reply.headers.emplace_back("WWW-Authenticate", "Bearer");
    return reply;
}

/// Gives the reply for a server that cannot take the request now.
HttpReply unavailable(std::string_view message) {
    HttpReply reply = HttpReply::error(503, "unavailable", message);
    reply.headers.emplace_back("Retry-After", "5");
    return reply;
}

/// Adds the headers of the route to a reply.
HttpReply with_headers(HttpReply reply, const Route& route) {
    reply.headers.insert(reply.headers.end(), route.headers.begin(), route.headers.end());
    return reply;
}

/// Gives the reply for a path with no route, or with no route for the method.
HttpReply no_route(const std::string& method, const std::string& allow) {
    if (allow.empty()) {
        return HttpReply::error(404, "not_found", "The path is not in the API.");
    }
    HttpReply reply = method == "OPTIONS"
                          ? HttpReply::empty()
                          : HttpReply::error(405, "method_not_allowed", "The path does not have this method.");
    reply.headers.emplace_back("Allow", allow);
    return reply;
}

}  // namespace

/// The network threads can call handle() only after start(), so the members are complete.
HttpServer::HttpServer(Api api, ServerOptions options)
    : api_(std::move(api)), options_(std::move(options)), workers_(options_.settings.workers) {}

/// Opens the port the first time.
Result<void> HttpServer::start() {
    if (!open_) {
        if (auto routes = api_.router.check(); !routes) {
            return routes;
        }
        if (auto opened = open(); !opened) {
            return opened;
        }
        open_ = true;
    }
    accepting_ = true;
    return {};
}

/// New live connections test accepting_ under the lock of the list, so none of them stays open.
void HttpServer::stop() {
    accepting_ = false;
    close_live(CloseCode::away, "The server is off.", {});
}

/// Waits on the condition.
bool HttpServer::wait_for(std::chrono::milliseconds time) {
    std::unique_lock lock(mutex_);
    return !ended_condition_.wait_for(lock, time, [this] { return ended_; });
}

/// Sets the mark and wakes the waiting thread.
void HttpServer::end() {
    {
        const std::lock_guard lock(mutex_);
        ended_ = true;
    }
    ended_condition_.notify_all();
}

/// Uses the larger of the general limit and the limits of the routes.
u64 HttpServer::max_body() const noexcept {
    return (std::max)(options_.settings.max_body_bytes, api_.router.max_body());
}

/// Looks at the number each millisecond. It is only for the end of a server, which has no hurry.
void HttpServer::finish_requests() const {
    while (active_ != 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

/// Makes the fast checks here, so that a refused request uses no worker.
void HttpServer::handle(HttpRequest request, Send reply) {
    // Count the request before the test of accepting_, so that finish_requests() after stop() waits for it.
    ++active_;
    Send send = [this, reply = std::move(reply)](HttpReply r) {
        reply(std::move(r));
        --active_;
    };
    if (!accepting_) {
        send(unavailable("The server is off."));
        return;
    }
    Router::Match match = api_.router.find(request.method, request.path);
    if (request.plain && !is_plain(match.route, request.path)) {
        send(no_route(request.method, {}));
        return;
    }
    if (match.route == nullptr) {
        send(no_route(request.method, match.allow));
        return;
    }
    const Route& route = *match.route;
    if (request.body.size() > (route.max_body != 0 ? route.max_body : options_.settings.max_body_bytes)) {
        send(with_headers(HttpReply::error(413, "too_large", "The body is larger than the limit of the server."),
                          route));
        return;
    }
    if (waiting_.fetch_add(1) >= options_.settings.max_waiting) {
        --waiting_;
        send(unavailable("The server has too many requests."));
        return;
    }
    request.params = std::move(match.params);
    (void)workers_.submit([this, &route, request = std::move(request), send = std::move(send)] {
        --waiting_;
        send(with_headers(run(route, request), route));
    });
}

/// The path must end after the prefix or go on with "/", so that "/tonight-admin" is not below "/tonight".
bool HttpServer::is_plain(const Route* route, std::string_view path) const noexcept {
    const std::string& prefix = options_.plain.path;
    return route != nullptr && route->access == Access::open && !prefix.empty() && path.starts_with(prefix) &&
           (path.size() == prefix.size() || path[prefix.size()] == '/');
}

/// An exception of a handler must not end the program or leave the caller with no reply.
HttpReply HttpServer::run(const Route& route, const HttpRequest& request) const {
    try {
        if (route.access == Access::open) {
            return route.handler(Caller{}, request);
        }
        auto caller = sign_in(request);
        if (auto* refused = std::get_if<HttpReply>(&caller)) {
            return std::move(*refused);
        }
        const auto& known = std::get<Caller>(caller);
        s64 channel = all_channels;
        if (!route.channel.empty()) {
            const auto id = request.id(route.channel);
            if (!id) {
                return HttpReply::error(id.error());
            }
            channel = id.value();
        }
        if (route.access != Access::any_role && !api_.roles.permits(known, route.permission, channel)) {
            return HttpReply::error(403, "forbidden", "The role of the caller does not permit this.");
        }
        return route.handler(known, request);
    } catch (const std::exception&) {
        // The text can have internal details, so the caller does not get it.
        return HttpReply::error(500, "internal", "The server had an internal error.");
    }
}

/// The first method that knows the request decides.
std::variant<Caller, HttpReply> HttpServer::sign_in(const HttpRequest& request) const {
    for (const auto& method : api_.sign_in) {
        auto result = method->sign_in(request);
        if (!result) {
            switch (result.error().code) {
                case ErrorCode::not_found: return unauthorized(result.error().message);
                case ErrorCode::conflict: return unavailable("The server is busy.");
                // The caller is not known here, so it does not get the text of the database.
                default: return HttpReply::error(500, "internal", "The server cannot check the sign-in.");
            }
        }
        if (result.value()) {
            return std::move(*result.value());
        }
    }
    return unauthorized("The request needs a sign-in.");
}

}  // namespace dc::server
