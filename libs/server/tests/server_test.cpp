// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/local_server.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "sample_api.hpp"

namespace dc::server {
namespace {

using namespace std::chrono_literals;
using test::request;

/// A server with no network and its tokens.
class Server : public ::testing::Test {
protected:
    /// Starts the server.
    Server() : server_(test::sample_api(tokens_)) { EXPECT_TRUE(server_.start().ok()); }

    test::TestTokens tokens_;  ///< The tokens.
    LocalServer server_;       ///< The server.
};

/// An open route needs no token. The other routes need one with the permission.
TEST_F(Server, SignInAndPermission) {
    EXPECT_EQ(server_.send(request("GET", "/api/v1/status")).status, 200);
    const HttpReply refused = server_.send(request("GET", "/api/v1/items/3"));
    EXPECT_EQ(refused.status, 401);
    EXPECT_EQ(refused.headers, (net::Fields{{"WWW-Authenticate", "Bearer"}}));
    EXPECT_EQ(server_.send(request("GET", "/api/v1/items/3", "test_wrong")).status, 401);
    EXPECT_EQ(server_.send(request("GET", "/api/v1/items/3", tokens_.reader)).body, "\"Reader 3\"");
    EXPECT_EQ(server_.send(request("POST", "/api/v1/items", tokens_.reader)).status, 403);
    EXPECT_EQ(server_.send(request("POST", "/api/v1/items", tokens_.admin)).body, "0 5");
}

/// The scheme of the header can have each case. A different scheme is not a token.
TEST_F(Server, SchemeOfTheHeader) {
    HttpRequest r = request("GET", "/api/v1/items/3");
    r.headers = {{"authorization", "bearer " + tokens_.reader}};
    EXPECT_EQ(server_.send(r).status, 200);
    r.headers = {{"authorization", "Basic " + tokens_.reader}};
    EXPECT_EQ(server_.send(r).status, 401);
}

/// A wrong path and a wrong method have their own replies, also with no token.
TEST_F(Server, PathsAndMethods) {
    EXPECT_EQ(server_.send(request("GET", "/etc/passwd")).status, 404);
    EXPECT_EQ(server_.send(request("GET", "/api/v1/../status")).status, 404);
    const HttpReply method = server_.send(request("DELETE", "/api/v1/items"));
    EXPECT_EQ(method.status, 405);
    EXPECT_EQ(method.headers, (net::Fields{{"Allow", "POST"}}));
    EXPECT_EQ(server_.send(request("OPTIONS", "/api/v1/items")).status, 204);
    EXPECT_EQ(server_.send(request("GET", "/api/v1/items/x", tokens_.reader)).status, 400);
}

/// A body over the limit gets no worker.
TEST_F(Server, LargeBody) {
    const std::string body((1U << 20U) + 1U, 'x');
    HttpRequest r = request("POST", "/api/v1/items", tokens_.admin);
    r.body = std::string_view(body).substr(1);
    EXPECT_EQ(server_.send(r).status, 201);
    r.body = body;
    EXPECT_EQ(server_.send(r).status, 413);
}

/// An exception gives a reply with no details.
TEST_F(Server, Exception) {
    const HttpReply reply = server_.send(request("GET", "/api/v1/broken", tokens_.reader));
    EXPECT_EQ(reply.status, 500);
    EXPECT_EQ(reply.body.find("secret"), std::string::npos);
}

/// A server that is off refuses all requests, and can start again.
TEST_F(Server, StopAndStart) {
    server_.stop();
    EXPECT_FALSE(server_.running());
    EXPECT_EQ(server_.send(request("GET", "/api/v1/status")).status, 503);
    ASSERT_TRUE(server_.start().ok());
    EXPECT_EQ(server_.send(request("GET", "/api/v1/status")).status, 200);
}

/// end() ends the main loop of a program.
TEST_F(Server, End) {
    EXPECT_TRUE(server_.wait_for(1ms));
    std::thread other([this] { server_.end(); });
    EXPECT_FALSE(server_.wait_for(10s));
    other.join();
}

/// A failure of the database is not a wrong token.
TEST_F(Server, DatabaseFailure) {
    ASSERT_TRUE(tokens_.pool->acquire().value()->execute("DROP TABLE server_token").ok());
    EXPECT_EQ(server_.send(request("GET", "/api/v1/items/3", tokens_.reader)).status, 500);
}

/// When all the workers are busy and the queue is full, the next request gets the status 503.
TEST(ServerQueue, Full) {
    std::promise<void> release;
    const std::shared_future<void> released = release.get_future().share();
    std::promise<void> entered;
    Api api;
    api.router.add({"GET", "/wait", "",
                    [&](const Caller&, const HttpRequest&) {
                        entered.set_value();
                        released.wait();
                        return HttpReply::empty();
                    },
                    Access::open});
    api.router.add(
        {"GET", "/fast", "", [](const Caller&, const HttpRequest&) { return HttpReply::empty(); }, Access::open});
    ServerOptions options;
    options.settings.workers = 1;
    options.settings.max_waiting = 1;
    LocalServer server(std::move(api), options);
    ASSERT_TRUE(server.start().ok());
    auto busy = std::async(std::launch::async, [&] { return server.send(request("GET", "/wait")).status; });
    entered.get_future().wait();
    // One of these two requests waits, and the other one gets the 503.
    auto first = std::async(std::launch::async, [&] { return server.send(request("GET", "/fast")).status; });
    auto second = std::async(std::launch::async, [&] { return server.send(request("GET", "/fast")).status; });
    while (first.wait_for(1ms) != std::future_status::ready && second.wait_for(1ms) != std::future_status::ready) {
    }
    release.set_value();
    EXPECT_EQ(busy.get(), 204);
    EXPECT_EQ(first.get() + second.get(), 204 + 503);
}

/// The headers of a route are in each reply, also when the server refuses the caller.
TEST(ServerRoutes, Headers) {
    Api api;
    Route route{"GET", "/upload", "", [](const Caller&, const HttpRequest&) { return HttpReply::empty(); }};
    route.headers = {{"Tus-Resumable", "1.0.0"}};
    api.router.add(std::move(route));
    LocalServer server(std::move(api));
    ASSERT_TRUE(server.start().ok());
    const HttpReply refused = server.send(request("GET", "/upload"));
    EXPECT_EQ(refused.status, 401);
    EXPECT_EQ(refused.headers.back(), (std::pair<std::string, std::string>("Tus-Resumable", "1.0.0")));
}

/// A mistake in the routes stops the start.
TEST(ServerRoutes, Mistake) {
    Api api;
    api.router.add({"GET", "wrong", "", {}});
    LocalServer server(std::move(api));
    EXPECT_EQ(server.start().error().code, ErrorCode::internal);
}

}  // namespace
}  // namespace dc::server
