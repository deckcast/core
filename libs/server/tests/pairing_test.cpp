// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/pairing.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace dc::server {
namespace {

/// A connection that keeps what the desk does with it.
class FakeConnection final : public LiveConnection {
public:
    /// Keeps the message.
    void send(std::string_view message) override { sent.emplace_back(message); }

    /// Keeps the code.
    void close(CloseCode code, std::string_view /*why*/) override { closed = code; }

    /// A waiting screen has not signed in.
    const Caller& caller() const noexcept override { return caller_; }

    std::vector<std::string> sent;        ///< The messages.
    CloseCode closed{CloseCode::normal};  ///< The last code.

private:
    Caller caller_;
};

/// Makes the first message of a screen with a code. server_key is the key that the screen sees.
std::string hello(const std::string& device, const std::string& code, const std::string& server_key = "key") {
    client::PairingHello h{device, "New screen", "nonce of " + device, ""};
    h.proof = client::PairingKey::make(code, h.nonce).value().proof(h, server_key);
    return client::to_message(h);
}

/// A desk with a list of the tokens that it made.
class Pairing : public ::testing::Test {
protected:
    std::vector<std::string> issued_;  ///< The screens that got a token.
    PairingDesk desk_{"Floor", "key",
                      [this](const std::string& device, const std::string& name) -> Result<std::string> {
                          issued_.push_back(device + " " + name);
                          return "token of " + device;
                      }};
    LiveRoute route_{desk_.route()};  ///< The route.
};

/// The code selects its screen, and only this screen gets an answer. The answer proves that the program has the code.
TEST_F(Pairing, SelectsTheScreen) {
    const auto a = std::make_shared<FakeConnection>();
    const auto b = std::make_shared<FakeConnection>();
    route_.on_message(a, hello("a", "AAAA2222"));
    route_.on_message(b, hello("b", "BBBB3333"));
    EXPECT_EQ(desk_.waiting().size(), 2U);
    EXPECT_EQ(desk_.pair("wrong", "Bar").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(desk_.pair("CCCC-4444", "Bar").error().code, ErrorCode::not_found);
    EXPECT_TRUE(issued_.empty());

    const auto paired = desk_.pair("bbbb-3333", "Bar");
    ASSERT_TRUE(paired.ok()) << paired.error().message;
    EXPECT_EQ(paired.value().device, "b");
    EXPECT_EQ(issued_, std::vector<std::string>{"b Bar"});
    EXPECT_TRUE(a->sent.empty());
    ASSERT_EQ(b->sent.size(), 1U);
    const auto reply = client::read_pairing_reply(b->sent[0]).value();
    EXPECT_EQ(reply.token, "token of b");
    EXPECT_EQ(reply.server, "Floor");
    EXPECT_EQ(reply.proof, client::PairingKey::make("BBBB3333", "nonce of b").value().proof(reply, "b", "key"));

    // A code works one time.
    EXPECT_FALSE(desk_.pair("BBBB-3333", "Bar").ok());
}

/// A screen that sees a different key has a computer between it and the program. It gets no token.
TEST_F(Pairing, FalseCertificate) {
    const auto screen = std::make_shared<FakeConnection>();
    route_.on_message(screen, hello("a", "AAAA2222", "false key"));
    EXPECT_EQ(desk_.pair("AAAA-2222", "Bar").error().code, ErrorCode::not_found);
    EXPECT_TRUE(screen->sent.empty());
}

/// A new code replaces the old one, a lost screen goes away, and a wrong message closes the connection.
TEST_F(Pairing, WaitingList) {
    const auto a = std::make_shared<FakeConnection>();
    route_.on_message(a, hello("a", "AAAA2222"));
    route_.on_message(a, hello("a", "DDDD5555"));
    EXPECT_EQ(desk_.waiting().size(), 1U);
    EXPECT_FALSE(desk_.pair("AAAA-2222", "Bar").ok());
    route_.on_close(a);
    EXPECT_TRUE(desk_.waiting().empty());

    std::vector<std::shared_ptr<FakeConnection>> many;
    const std::string message = hello("x", "AAAA2222");
    for (int i = 0; i < 33; ++i) {
        many.push_back(std::make_shared<FakeConnection>());
        route_.on_message(many.back(), message);
    }
    EXPECT_EQ(desk_.waiting().size(), 32U);
    EXPECT_EQ(many.back()->closed, CloseCode::unavailable);
}

}  // namespace
}  // namespace dc::server
