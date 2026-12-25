// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/server.hpp>

#include <deckcast/base/clock.hpp>
#include <deckcast/base/log.hpp>
#include <deckcast/client/shared_clock.hpp>

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>
#include <variant>

namespace dc::server {

namespace {

/// The most messages of one connection that wait for a worker.
constexpr usize max_events = 256;

/// Reads the ID of a channel from the query. Gives all_channels when it is not there or not correct.
s64 channel_of(const HttpRequest& request, const std::string& name) {
    HttpRequest values;
    values.params = request.query_values();
    return values.id(name).value_or(all_channels);
}

}  // namespace

/// Starts at the time of the system, so that the time also says something to people.
s64 live_time_ns() noexcept {
    static const s64 start =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count() -
        monotonic_ns();
    return start + monotonic_ns();
}

/// Adds to the list.
void LiveHub::add(LivePtr connection) {
    const std::lock_guard lock(mutex_);
    connections_.push_back(std::move(connection));
}

/// Removes from the list. The order does not matter.
void LiveHub::remove(const LivePtr& connection) {
    const std::lock_guard lock(mutex_);
    std::erase(connections_, connection);
}

/// Sends to a copy of the list.
usize LiveHub::send(std::string_view message) const {
    const auto connections = list();
    for (const LivePtr& connection : connections) {
        connection->send(message);
    }
    return connections.size();
}

/// Asks the filter for each connection.
usize LiveHub::send(std::string_view message, const Filter& filter) const {
    usize count = 0;
    for (const LivePtr& connection : list()) {
        if (filter(*connection)) {
            connection->send(message);
            ++count;
        }
    }
    return count;
}

/// Asks the filter for each connection.
usize LiveHub::close(CloseCode code, std::string_view why, const Filter& filter) const {
    usize count = 0;
    for (const LivePtr& connection : list()) {
        if (filter(*connection)) {
            connection->close(code, why);
            ++count;
        }
    }
    return count;
}

/// Copies the callers.
std::vector<Caller> LiveHub::callers() const {
    std::vector<Caller> out;
    for (const LivePtr& connection : list()) {
        out.push_back(connection->caller());
    }
    return out;
}

/// Copies the pointers.
std::vector<LivePtr> LiveHub::list() const {
    const std::lock_guard lock(mutex_);
    return connections_;
}

/// The first sign of life is the connection itself.
LiveSession::LiveSession(HttpServer& server, const LiveRoute& route, HttpRequest request,
                         std::shared_ptr<LiveTransport> transport)
    : server_(server),
      route_(route),
      request_(std::move(request)),
      transport_(std::move(transport)),
      heard_ns_(monotonic_ns()) {}

/// Copies the pointer under the lock, and sends outside of it.
void LiveSession::send(std::string_view message) {
    if (const auto to = transport()) {
        to->send(message);
    }
}

/// The server does the work, because it counts the sessions.
void LiveSession::close(CloseCode code, std::string_view why) {
    // After the end, the server can be gone.
    if (const auto to = transport()) {
        to->close(static_cast<u16>(code), why);
        server_.live_ended(shared_from_this());
    }
}

/// Reads the pointer.
std::shared_ptr<LiveTransport> LiveSession::transport() const {
    const std::lock_guard lock(mutex_);
    return transport_;
}

/// Finds the route and lets a worker do the sign-in. The messages that arrive before its end wait.
std::shared_ptr<LiveSession> HttpServer::live_opened(HttpRequest request, std::shared_ptr<LiveTransport> transport) {
    const auto route = std::ranges::find(api_.live, request.path, &LiveRoute::path);
    if (route == api_.live.end()) {
        transport->close(static_cast<u16>(CloseCode::normal), "The path is not in the API.");
        return nullptr;
    }
    const auto session = std::make_shared<LiveSession>(*this, *route, std::move(request), transport);
    {
        // stop() changes accepting_ before it takes this lock, so it either sees the session or refuses it here.
        const std::lock_guard lock(live_mutex_);
        if (!accepting_) {
            transport->close(static_cast<u16>(CloseCode::away), "The server is off.");
            return nullptr;
        }
        std::erase_if(sessions_, [](const auto& known) { return known.expired(); });
        sessions_.push_back(session);
    }
    add_event(session, {LiveSession::Event::Kind::open, {}, 0});
    return session;
}

/// Answers the clock here, because the way through a worker would add its waiting time to the comparison.
void HttpServer::live_message(const std::shared_ptr<LiveSession>& session, std::string message) {
    const s64 now = live_time_ns();
    live_heard(session);
    if (session->open_) {
        if (const auto reply = client::clock_reply(message, now, live_time_ns())) {
            session->send(*reply);
            return;
        }
    }
    add_event(session, {LiveSession::Event::Kind::message, std::move(message), now});
}

/// Keeps the time.
void HttpServer::live_heard(const std::shared_ptr<LiveSession>& session) {
    session->heard_ns_ = monotonic_ns();
}

/// Takes the transport away. Only the first call finds one.
void HttpServer::live_ended(const std::shared_ptr<LiveSession>& session) {
    std::shared_ptr<LiveTransport> old;
    {
        const std::lock_guard lock(session->mutex_);
        old = std::exchange(session->transport_, nullptr);
    }
    if (old) {
        add_event(session, {LiveSession::Event::Kind::end, {}, 0});
    }
}

/// Copies the list, because the end of a session can call back into the server.
void HttpServer::close_live(CloseCode code, std::string_view why, std::chrono::nanoseconds silent_for) {
    std::vector<std::shared_ptr<LiveSession>> sessions;
    {
        const std::lock_guard lock(live_mutex_);
        for (const auto& known : sessions_) {
            if (auto session = known.lock()) {
                sessions.push_back(std::move(session));
            }
        }
    }
    const s64 now = monotonic_ns();
    for (const auto& session : sessions) {
        if (now - session->heard_ns_ >= silent_for.count()) {
            session->close(code, why);
        }
    }
}

/// Starts a worker when no worker has the session.
void HttpServer::add_event(const std::shared_ptr<LiveSession>& session, LiveSession::Event event) {
    bool too_many = false;
    {
        const std::lock_guard lock(session->mutex_);
        const bool ends = event.kind == LiveSession::Event::Kind::end;
        if (!ends && !session->transport_) {
            return;
        }
        too_many = !ends && session->events_.size() >= max_events;
        if (!too_many) {
            session->events_.push_back(std::move(event));
            if (session->working_) {
                return;
            }
            session->working_ = true;
            ++active_;  // Under the lock, so that finish_requests() after stop() sees it.
        }
    }
    if (too_many) {
        session->close(CloseCode::too_fast, "The server cannot use the messages so fast.");
        return;
    }
    (void)workers_.submit([this, session] {
        work_on(session);
        --active_;
    });
}

/// Takes one event after the other. working_ makes sure that only one worker is here for a session.
void HttpServer::work_on(const std::shared_ptr<LiveSession>& session) {
    while (true) {
        LiveSession::Event event;
        {
            const std::lock_guard lock(session->mutex_);
            if (session->events_.empty()) {
                session->working_ = false;
                return;
            }
            event = std::move(session->events_.front());
            session->events_.pop_front();
        }
        try {
            use_event(session, std::move(event));
        } catch (const std::exception& e) {
            log::error("A live handler failed: " + std::string(e.what()));
        }
    }
}

/// Signs in, or calls the function of the route.
void HttpServer::use_event(const std::shared_ptr<LiveSession>& session, LiveSession::Event event) {
    const LiveRoute& route = session->route_;
    switch (event.kind) {
        case LiveSession::Event::Kind::open:
            if (route.access != Access::open) {
                auto caller = sign_in(session->request_);
                if (const auto* refused = std::get_if<HttpReply>(&caller)) {
                    session->close(static_cast<CloseCode>(4000 + refused->status), "The sign-in failed.");
                    return;
                }
                session->caller_ = std::get<Caller>(std::move(caller));
                if (!route.channel.empty()) {
                    session->channel_ = channel_of(session->request_, route.channel);
                    if (session->channel_ == all_channels) {
                        session->close(CloseCode::not_permitted, "The query needs the ID of a channel.");
                        return;
                    }
                }
                if (route.access != Access::any_role &&
                    !api_.roles.permits(session->caller_, route.permission, session->channel_)) {
                    session->close(CloseCode::not_permitted, "The role of the caller does not permit this.");
                    return;
                }
            }
            session->open_ = true;
            if (route.on_open) {
                route.on_open(session);
            }
            return;
        case LiveSession::Event::Kind::message:
            if (!session->open_) {
                return;
            }
            if (const auto reply = client::clock_reply(event.message, event.time_ns, live_time_ns())) {
                session->send(*reply);
            } else if (route.on_message) {
                route.on_message(session, std::move(event.message));
            }
            return;
        case LiveSession::Event::Kind::end:
            if (session->open_.exchange(false) && route.on_close) {
                route.on_close(session);
            }
            return;
    }
}

}  // namespace dc::server
