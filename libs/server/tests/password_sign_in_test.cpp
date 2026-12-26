// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/local_server.hpp>
#include <deckcast/server/password_sign_in.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "live_api.hpp"

namespace dc::server {
namespace {

using nlohmann::json;
using std::chrono::seconds;

/// A server with two channels and one presenter.
class PasswordSignInTest : public ::testing::Test {
protected:
    /// Adds the account, the routes and the server.
    void SetUp() override {
        {
            const auto lease = tokens_.pool->acquire().value();
            const AccountStore accounts("test");
            anna_ = accounts.create(*lease, "anna", "Anna", PasswordHash::make("correct horse").value()).value();
            ASSERT_TRUE(accounts.set_role(*lease, anna_, 3, "presenter").ok());
        }
        Api api = test::live_api(tokens_, hub_, events_);
        api.roles.add("presenter", {"edit"}, {"reader"});
        api.live[0].channel = "channel";
        Route edit{"PUT", "/api/v1/channels/{channel}/title", "edit",
                   [](const Caller&, const HttpRequest&) { return HttpReply::empty(); }};
        edit.channel = "channel";
        api.router.add(std::move(edit));
        auto sign_in =
            std::make_unique<PasswordSignIn>("test", connections_of(*tokens_.pool), [this](const SignInEvent& e) {
                log_.push_back(e.login + " " + e.address + " " + std::to_string(static_cast<int>(e.result)));
            });
        sign_in->add_routes(api.router);
        api.sign_in.insert(api.sign_in.begin(), std::move(sign_in));
        server_ = std::make_unique<LocalServer>(std::move(api));
        ASSERT_TRUE(server_->start().ok());
    }

    /// Sends a request with a JSON body.
    HttpReply send(const std::string& method, const std::string& path, const std::string& token,
                   const std::string& body = {}, const std::string& address = "10.0.0.1") {
        HttpRequest r = test::request(method, path, token);
        r.body = body;
        r.address = address;
        return server_->send(std::move(r));
    }

    /// Tries to sign in.
    HttpReply sign_in(const std::string& login, const std::string& password, const std::string& address = "10.0.0.1") {
        return send("POST", "/api/v1/session", "", json{{"login", login}, {"password", password}}.dump(), address);
    }

    /// Signs in with the correct password and gives the session.
    std::string session() {
        const HttpReply reply = sign_in("Anna", "correct horse");
        EXPECT_EQ(reply.status, 201) << reply.body;
        return json::parse(reply.body).value("session", "");
    }

    test::TestTokens tokens_;              ///< The database.
    LiveHub hub_;                          ///< The live connections.
    test::Lines events_;                   ///< What the live route saw.
    std::vector<std::string> log_;         ///< The sign-in log.
    s64 anna_{0};                          ///< The account.
    std::unique_ptr<LocalServer> server_;  ///< The server.
};

/// A presenter on one channel cannot change another one.
TEST_F(PasswordSignInTest, OneChannel) {
    const std::string anna = session();
    EXPECT_EQ(send("PUT", "/api/v1/channels/3/title", anna).status, 204);
    EXPECT_EQ(send("PUT", "/api/v1/channels/4/title", anna).status, 403);
    EXPECT_EQ(send("PUT", "/api/v1/channels/0/title", anna).status, 400);
    EXPECT_EQ(send("PUT", "/api/v1/channels/x/title", anna).status, 400);
    // A route with no channel needs a role on all the channels.
    EXPECT_EQ(send("GET", "/api/v1/items/1", anna).status, 403);
    // The tokens of programs still work.
    EXPECT_EQ(send("GET", "/api/v1/items/1", tokens_.reader).status, 200);
    EXPECT_EQ(send("PUT", "/api/v1/channels/3/title", tokens_.reader).status, 403);
}

/// A live connection has the same rule, and the program can select the connections of one channel.
TEST_F(PasswordSignInTest, LiveChannel) {
    const auto open = [this](const std::string& query) {
        HttpRequest r = test::request("GET", "/api/v1/live", session());
        r.query = query;
        const auto transport = std::make_shared<test::FakeTransport>();
        return std::pair(server_->live_opened(std::move(r), transport), transport);
    };
    const auto right = open("channel=3");
    EXPECT_EQ(events_.wait(1).size(), 1U);
    for (const char* wrong : {"channel=4", "channel=0", "channel=x", ""}) {
        EXPECT_EQ(open(wrong).second->closed.wait(1), std::vector<std::string>{"4403"}) << wrong;
    }
    EXPECT_EQ(hub_.send("x", [](const LiveConnection& c) { return c.channel() == 3; }), 1U);
    EXPECT_EQ(hub_.send("x", [](const LiveConnection& c) { return c.channel() == 4; }), 0U);
}

/// The session tells who the caller is, and the sign-out ends it.
TEST_F(PasswordSignInTest, Session) {
    const std::string anna = session();
    const json who = json::parse(send("GET", "/api/v1/session", anna).body);
    EXPECT_EQ(who["name"], "Anna");
    EXPECT_EQ(who["role"], "");
    EXPECT_EQ(who["channels"], json::parse(R"([{"channel":3,"role":"presenter"}])"));
    EXPECT_EQ(send("DELETE", "/api/v1/session", anna).status, 204);
    EXPECT_EQ(send("GET", "/api/v1/session", anna).status, 401);
    EXPECT_EQ(send("GET", "/api/v1/session", "").status, 401);
    EXPECT_EQ(log_, std::vector<std::string>{"anna 10.0.0.1 0"});
}

/// An unknown login and a wrong password give the same answer. Many tries must wait, but only from this address.
TEST_F(PasswordSignInTest, WrongPasswords) {
    const std::string unknown = sign_in("nobody", "correct horse").body;
    for (int i = 0; i < 5; ++i) {
        const HttpReply reply = sign_in("anna", "wrong password");
        EXPECT_EQ(reply.status, 401);
        EXPECT_EQ(reply.body, unknown);
    }
    const HttpReply limited = sign_in("ANNA", "correct horse");
    EXPECT_EQ(limited.status, 429);
    EXPECT_EQ(limited.headers.back(), (std::pair<std::string, std::string>("Retry-After", "1")));
    EXPECT_EQ(log_.back(), "anna 10.0.0.1 2");
    EXPECT_EQ(sign_in("anna", "correct horse", "10.0.0.2").status, 201);
    for (const char* body : {"", "[]", "{}", R"({"login":1,"password":2})"}) {
        EXPECT_EQ(send("POST", "/api/v1/session", "", body).status, 400) << body;
    }
}

/// A person changes the password with the old one. All the sessions then end.
TEST_F(PasswordSignInTest, ChangePassword) {
    const std::string anna = session();
    const auto change = [&](const std::string& token, const char* old_one, const char* new_one) {
        return send("POST", "/api/v1/session/password", token,
                    json{{"password", old_one}, {"new_password", new_one}}.dump())
            .status;
    };
    EXPECT_EQ(change(anna, "wrong password", "a new password"), 403);
    EXPECT_EQ(change(anna, "correct horse", "short"), 400);
    EXPECT_EQ(change(tokens_.admin, "correct horse", "a new password"), 403);
    EXPECT_EQ(change(anna, "correct horse", "a new password"), 204);
    EXPECT_EQ(send("GET", "/api/v1/session", anna).status, 401);
    EXPECT_EQ(sign_in("anna", "correct horse").status, 401);
    EXPECT_EQ(sign_in("anna", "a new password").status, 201);
}

/// The waits double up to 5 minutes, and a correct password removes them.
TEST(TryLimit, Waits) {
    TryLimit limit;
    TryLimit::Clock::time_point now{};
    for (int i = 0; i < 5; ++i) {
        EXPECT_FALSE(limit.begin("a", now).has_value());
    }
    for (const int wait : {1, 2, 4, 8, 16, 32, 64, 128, 256, 300, 300}) {
        EXPECT_EQ(limit.begin("a", now), seconds(wait));
        EXPECT_FALSE(limit.begin("b" + std::to_string(wait), now).has_value());
        now += seconds(wait);
        EXPECT_FALSE(limit.begin("a", now).has_value());
    }
    limit.succeeded("a");
    EXPECT_FALSE(limit.begin("a", now).has_value());
    // Very many callers do not use up the memory.
    for (int i = 0; i < 10100; ++i) {
        now += seconds(1);
        EXPECT_FALSE(limit.begin(std::to_string(i), now).has_value());
    }
}

}  // namespace
}  // namespace dc::server
