// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/pairing.hpp>
#include <deckcast/client/slow_key.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <vector>

namespace dc::client {
namespace {

/// A code has the form that people read, and its characters are not easy to confuse.
TEST(Pairing, Codes) {
    const std::string code = make_pairing_code();
    ASSERT_EQ(code.size(), 9U);
    EXPECT_EQ(code[4], '-');
    EXPECT_NE(code, make_pairing_code());
    EXPECT_TRUE(read_pairing_code(code).has_value());
    EXPECT_EQ(read_pairing_code("k7qm 3xpd"), "K7QM3XPD");
    EXPECT_EQ(read_pairing_code("K7QM-3XPD"), "K7QM3XPD");
    for (const char* wrong : {"", "K7QM", "K7QM-3XPDA", "K7QM-3XP0", "K7QM-3XPI", "K7QM_3XPD"}) {
        EXPECT_FALSE(read_pairing_code(wrong).has_value()) << wrong;
    }
}

/// The messages go through JSON, and a message that is not complete is refused.
TEST(Pairing, Messages) {
    const auto hello = read_pairing_hello(to_message(PairingHello{"d", "Bar \"1\"", "n", "p"}));
    ASSERT_TRUE(hello.ok());
    EXPECT_EQ(hello.value().name, "Bar \"1\"");
    const auto reply = read_pairing_reply(to_message(PairingReply{"n", "s", "t", "p"}));
    ASSERT_TRUE(reply.ok());
    EXPECT_EQ(reply.value().token, "t");
    for (const char* wrong : {"", "[]", "{}", R"({"type":"hello"})", R"({"type":1})"}) {
        EXPECT_FALSE(read_pairing_hello(wrong).ok()) << wrong;
    }
    EXPECT_FALSE(read_pairing_hello(to_message(PairingReply{"n", "s", "t", "p"})).ok());
    EXPECT_FALSE(read_pairing_hello(to_message(PairingHello{std::string(1001, 'x'), "", "", ""})).ok());
}

/// A proof changes with the code, the nonce, the key of the server and each value.
TEST(Pairing, Proofs) {
    const PairingHello hello{"device", "name", "nonce", ""};
    const auto key = PairingKey::make("K7QM3XPD", "nonce");
    ASSERT_TRUE(key.ok()) << key.error().message;
    const std::string proof = key.value().proof(hello, "server key");
    EXPECT_TRUE(same_secret(proof, PairingKey::make("K7QM3XPD", "nonce").value().proof(hello, "server key")));
    EXPECT_FALSE(same_secret(proof, PairingKey::make("K7QM3XPE", "nonce").value().proof(hello, "server key")));
    EXPECT_FALSE(same_secret(proof, PairingKey::make("K7QM3XPD", "nonce 2").value().proof(hello, "server key")));
    EXPECT_FALSE(same_secret(proof, key.value().proof(hello, "false key")));
    // The border between two values counts.
    EXPECT_FALSE(same_secret(proof, key.value().proof({"devicen", "ame", "nonce", ""}, "server key")));
    EXPECT_FALSE(same_secret("", proof));
    EXPECT_FALSE(PairingKey::make("short", "nonce").ok());
}

/// A new code comes after five wrong answers and at the end of its time.
TEST(Pairing, CodeEnds) {
    std::vector<std::string> shown;
    PairingCode code([&shown](const std::string& c) { shown.push_back(c); });
    const std::string first = code.get();
    for (int i = 0; i < 4; ++i) {
        code.wrong_answer();
        EXPECT_EQ(code.get(), first);
    }
    code.wrong_answer();
    EXPECT_NE(code.get(), first);
    EXPECT_EQ(shown.size(), 2U);

    PairingCode short_code({}, std::chrono::milliseconds(0));
    EXPECT_NE(short_code.get(), short_code.get());
}

/// The pairing refuses an address with no encryption, and stops when the screen asks for it.
TEST(Pairing, StopsAndRefuses) {
    PairingCode code({});
    std::atomic<bool> stop{true};
    EXPECT_EQ(pair_with_server("http://127.0.0.1:1", "d", "n", code, stop).error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(pair_with_server("https://127.0.0.1:1", "d", "n", code, stop).ok());
}

}  // namespace
}  // namespace dc::client
