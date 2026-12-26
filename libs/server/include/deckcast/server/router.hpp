// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Finds the handler of a request from its method and its path.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/server/http.hpp>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::server {

/// The person or the program that sent a request.
struct Caller {
    s64 id{0};         ///< The ID of the token or the account. 0 for a request with no sign-in.
    std::string name;  ///< The name for people and logs.
    std::string role;  ///< The role, for example "editor".
    s64 subject{0};    ///< What the token belongs to, for example a Keep host. 0 for nothing.
};

/// Makes the reply of a request. It runs on a worker thread, so it can wait for a database. More than one thread can
/// call it at the same time.
using Handler = std::function<HttpReply(const Caller&, const HttpRequest&)>;

/// Who can use a route.
enum class Access {
    signed_in,  ///< A caller with the permission of the route.
    open,       ///< Each caller, with no sign-in.
};

/// One method of one path.
struct Route {
    std::string method;      ///< For example "GET". A GET route also gets the HEAD requests.
    std::string pattern;     ///< The path. "{name}" matches one part, for example "/api/v1/files/{id}/content".
    std::string permission;  ///< The permission that the caller needs. Empty permits each signed-in caller.
    Handler handler;         ///< Makes the reply.
    Access access{Access::signed_in};  ///< Who can use the route.
    u64 max_body{0};                   ///< The largest body in bytes. 0 uses the limit of the server.
    net::Fields headers{};  ///< Headers for each reply of the route, also when it refuses the caller or the body.
};

/// Keeps the routes in a tree of path parts. A part with text has priority over a part with a name.
class Router {
public:
    /// The result of a search.
    struct Match {
        const Route* route{nullptr};  ///< The route, or null.
        net::Fields params;           ///< The named parts of the path, without % codes.
        std::string allow;            ///< When only the method is wrong: the methods of the path, such as "GET, HEAD".
    };

    /// Makes an empty router.
    Router();

    /// Releases the routes.
    ~Router();

    /// Moves the routes. Pointers from find() stay correct.
    Router(Router&& other) noexcept;

    /// Moves the routes. Pointers from find() stay correct.
    Router& operator=(Router&& other) noexcept;

    /// Adds a route. An incorrect route, or the same method and path two times, makes check() fail.
    Router& add(Route route);

    /// Gives the first mistake in the routes. The server calls it when it starts.
    [[nodiscard]] Result<void> check() const;

    /// Finds the route of a request.
    [[nodiscard]] Match find(std::string_view method, std::string_view path) const;

    /// Gives the largest max_body of the routes.
    [[nodiscard]] u64 max_body() const noexcept { return max_body_; }

private:
    struct Node;

    std::unique_ptr<Node> root_;
    std::string problem_;
    u64 max_body_{0};
};

}  // namespace dc::server
