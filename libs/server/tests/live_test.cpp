// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/shared_clock.hpp>
#include <deckcast/server/local_server.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "live_api.hpp"

namespace dc::server {
namespace {

using Texts = std::vector<std::string>;

/// A server with one live route and no network.
class Live : public ::testing::Test {
protected:
    /// Starts the server.
    void SetUp() override { ASSERT_TRUE(server_.start().ok()); }

    /// Opens a connection with a token.
    std::shared_ptr<LiveSession> open(const std::string& token, const std::string& path = "/api/v1/live") {
        transport_ = std::make_shared<test::FakeTransport>();
        return server_.live_opened(test::request("GET", path, token), transport_);
    }

    test::TestTokens tokens_;                                     ///< The tokens.
    LiveHub hub_;                                                 ///< The open connections.
    test::Lines events_;                                          ///< What the route saw.
    std::shared_ptr<test::FakeTransport> transport_;              ///< The last connection.
    LocalServer server_{test::live_api(tokens_, hub_, events_)};  ///< The server.
};

/// The messages arrive in their order, also those before the end of the sign-in, and a failure does not stop them.
TEST_F(Live, Messages) {
    const auto session = open(tokens_.reader);
    ASSERT_TRUE(session);
    server_.live_message(session, "throw");
    Texts expected;
    for (int i = 0; i < 100; ++i) {
        server_.live_message(session, std::to_string(i));
        expected.push_back("echo " + std::to_string(i));
    }
    EXPECT_EQ(transport_->sent.wait(100), expected);
    EXPECT_EQ(hub_.send("to all"), 1U);
    EXPECT_EQ(hub_.send("none", [](const LiveConnection& c) { return c.caller().name == "Admin"; }), 0U);
    EXPECT_EQ(transport_->sent.wait(101).back(), "to all");
    server_.live_ended(session);
    server_.live_ended(session);
    EXPECT_EQ(events_.wait(2), (Texts{"open Reader", "close Reader"}));
    EXPECT_EQ(hub_.send("nobody"), 0U);
    session->send("late");
    EXPECT_EQ(transport_->sent.wait(101).size(), 101U);
}

/// A wrong token, a missing permission and a wrong path close the connection with their codes.
TEST_F(Live, Refused) {
    (void)open("test_wrong");
    EXPECT_EQ(transport_->closed.wait(1), Texts{"4401"});
    (void)open("");
    EXPECT_EQ(transport_->closed.wait(1), Texts{"4401"});
    EXPECT_FALSE(open(tokens_.reader, "/api/v1/none"));
    EXPECT_EQ(transport_->closed.wait(1), Texts{"1000"});

    Api api = test::live_api(tokens_, hub_, events_);
    api.live[0].permission = "manage";
    LocalServer strict(std::move(api));
    ASSERT_TRUE(strict.start().ok());
    transport_ = std::make_shared<test::FakeTransport>();
    (void)strict.live_opened(test::request("GET", "/api/v1/live", tokens_.reader), transport_);
    EXPECT_EQ(transport_->closed.wait(1), Texts{"4403"});
    EXPECT_TRUE(events_.wait(0).empty());
}

/// The server answers a clock request, also one that came before the end of the sign-in.
TEST_F(Live, Clock) {
    const auto session = open(tokens_.reader);
    server_.live_message(session, client::clock_request(5));
    const auto reply = client::read_clock_reply(transport_->sent.wait(1).at(0), 6);
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->sent, 5);
    EXPECT_GE(reply->answered, reply->received);
    EXPECT_LE(reply->answered, live_time_ns());
}

/// "Off" closes the open connections and refuses new ones, and "on" accepts again.
TEST_F(Live, StopAndStart) {
    const auto session = open(tokens_.reader);
    (void)events_.wait(1);
    const auto first = transport_;
    server_.stop();
    EXPECT_EQ(first->closed.wait(1), Texts{"1001"});
    EXPECT_EQ(events_.wait(2).size(), 2U);
    EXPECT_FALSE(open(tokens_.reader));
    EXPECT_EQ(transport_->closed.wait(1), Texts{"1001"});
    ASSERT_TRUE(server_.start().ok());
    EXPECT_TRUE(open(tokens_.reader));
    EXPECT_EQ(events_.wait(3).size(), 3U);
}

/// A connection with no sign of life is closed, and a program can close the connections of one caller.
TEST_F(Live, Close) {
    const auto session = open(tokens_.reader);
    (void)events_.wait(1);
    server_.close_live(CloseCode::away, "", std::chrono::hours(1));
    EXPECT_EQ(hub_.callers().size(), 1U);
    EXPECT_EQ(
        hub_.close(CloseCode::signed_out, "", [](const LiveConnection& c) { return c.caller().name == "Reader"; }), 1U);
    EXPECT_EQ(transport_->closed.wait(1), Texts{"4401"});
    (void)events_.wait(2);
    EXPECT_TRUE(hub_.callers().empty());
}

/// A caller that sends faster than the server can work loses its connection.
TEST(LiveQueue, TooFast) {
    test::TestTokens tokens;
    std::mutex gate;
    Api api = test::sample_api(tokens);
    LiveRoute route;
    route.path = "/live";
    route.access = Access::open;
    route.on_message = [&gate](const LivePtr&, const std::string&) { const std::lock_guard wait(gate); };
    api.live.push_back(std::move(route));
    LocalServer server(std::move(api));
    ASSERT_TRUE(server.start().ok());
    const auto transport = std::make_shared<test::FakeTransport>();
    const auto session = server.live_opened(test::request("GET", "/live"), transport);
    {
        const std::lock_guard closed(gate);
        for (int i = 0; i < 300; ++i) {
            server.live_message(session, "x");
        }
        EXPECT_EQ(transport->closed.wait(1), Texts{"1008"});
    }
}

}  // namespace
}  // namespace dc::server
