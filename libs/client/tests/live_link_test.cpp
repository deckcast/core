// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/live_link.hpp>

#include <gtest/gtest.h>

#include <future>
#include <string>
#include <vector>

#include "address.hpp"

namespace dc::client {
namespace {

/// The address gives the host, the port and the encryption.
TEST(LiveLink, Addresses) {
    const auto tls = detail::websocket_options("https://screen.lan:8650/");
    ASSERT_TRUE(tls.ok()) << tls.error().message;
    EXPECT_EQ(tls.value().host, "screen.lan");
    EXPECT_EQ(tls.value().port, 8650);
    EXPECT_TRUE(tls.value().tls.enabled);
    const auto ipv6 = detail::websocket_options("http://[::1]");
    ASSERT_TRUE(ipv6.ok()) << ipv6.error().message;
    EXPECT_EQ(ipv6.value().host, "::1");
    EXPECT_EQ(ipv6.value().port, 80);
    EXPECT_FALSE(ipv6.value().tls.enabled);
    for (const char* wrong :
         {"", "screen", "ftp://a", "http://", "http://:80", "http://a:", "http://a:0", "http://a:99999", "http://a:8x",
          "http://[::1", "http://a/b", "http://u@a", "http://[::1]x"}) {
        EXPECT_FALSE(detail::websocket_options(wrong).ok()) << wrong;
    }
}

/// The waits double up to the longest wait, and start again after a connection that worked.
TEST(LiveLink, Waits) {
    using std::chrono::milliseconds;
    RetryTimer timer({milliseconds(100), milliseconds(300)});
    for (const int step : {100, 200, 300, 300}) {
        const auto wait = timer.next();
        EXPECT_GE(wait, milliseconds(step / 2));
        EXPECT_LE(wait, milliseconds(step));
    }
    timer.reset();
    EXPECT_LE(timer.next(), milliseconds(100));
}

/// A link that cannot connect tells the cause, keeps no messages, and stops at once.
TEST(LiveLink, NoServer) {
    std::promise<std::string> failed;
    LiveSettings settings;
    settings.url = "http://127.0.0.1:1";
    settings.waits = {std::chrono::minutes(1), std::chrono::minutes(1)};
    LiveLink link(settings, {{}, [&failed](LinkState state, const std::string& why) {
                                 if (state == LinkState::offline) {
                                     failed.set_value(why);
                                 }
                             }});
    EXPECT_EQ(link.state(), LinkState::off);
    link.start();
    EXPECT_FALSE(failed.get_future().get().empty());
    EXPECT_EQ(link.state(), LinkState::offline);
    EXPECT_FALSE(link.send("x"));
    link.stop();
    EXPECT_EQ(link.state(), LinkState::off);
}

/// A paired screen never uses a connection with no encryption, because its token would be plain text.
TEST(LiveLink, PairedNeedsEncryption) {
    std::promise<std::string> failed;
    LiveSettings settings;
    settings.url = "http://127.0.0.1:1";
    settings.server_key = std::string(64, 'a');
    settings.waits = {std::chrono::minutes(1), std::chrono::minutes(1)};
    LiveLink link(settings, {{}, [&failed](LinkState state, const std::string& why) {
                                 if (state == LinkState::offline) {
                                     failed.set_value(why);
                                 }
                             }});
    link.start();
    EXPECT_NE(failed.get_future().get().find("https://"), std::string::npos);
}

}  // namespace
}  // namespace dc::client
