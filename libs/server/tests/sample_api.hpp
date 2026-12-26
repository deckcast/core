// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The API that the tests and the benchmarks of dc_server use.

#include <deckcast/db/pool.hpp>
#include <deckcast/server/server.hpp>

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace dc::server::test {

/// A database in memory with one token for each role.
struct TestTokens {
    std::unique_ptr<db::ConnectionPool> pool;  ///< The database.
    std::string reader;                        ///< A token of the role "reader".
    std::string admin;                         ///< A token of the role "admin".

    /// Makes the database and the tokens.
    TestTokens() : pool(db::ConnectionPool::create(db::Config{}, 1).value()) {
        const auto lease = pool->acquire().value();
        const TokenStore store("test");
        (void)install_server_schema(*lease);  // The next lines need the tables.
        reader = store.create(*lease, "Reader", "reader").value();
        admin = store.create(*lease, "Admin", "admin", 5).value();
    }
};

/// Makes an API with each kind of route.
inline Api sample_api(TestTokens& tokens) {
    Api api;
    api.roles.add("reader", {"read"}).add("admin", {"manage"}, {"reader"});
    api.sign_in.push_back(std::make_unique<TokenSignIn>(TokenStore("test"), connections_of(*tokens.pool)));
    api.router
        .add({"GET", "/api/v1/status", "",
              [](const Caller&, const HttpRequest&) { return HttpReply::json(R"({"service":"test","version":"1"})"); },
              Access::open})
        .add({"GET", "/api/v1/items/{id}", "read",
              [](const Caller& caller, const HttpRequest& request) {
                  const auto id = request.id("id");
                  return id ? HttpReply::json("\"" + caller.name + " " + std::to_string(id.value()) + "\"")
                            : HttpReply::error(id.error());
              }})
        .add({"POST", "/api/v1/items", "manage",
              [](const Caller& caller, const HttpRequest& request) {
                  return HttpReply::json(std::to_string(request.body.size()) + " " + std::to_string(caller.subject),
                                         201);
              }})
        .add({"GET", "/api/v1/broken", "read",
              [](const Caller&, const HttpRequest&) -> HttpReply { throw std::runtime_error("secret detail"); }});
    return api;
}

/// Makes a request with a token.
inline HttpRequest request(std::string method, std::string path, const std::string& token = {}) {
    HttpRequest r;
    r.method = std::move(method);
    r.path = std::move(path);
    if (!token.empty()) {
        r.headers.emplace_back("authorization", "Bearer " + token);
    }
    return r;
}

}  // namespace dc::server::test
