// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/settings.hpp>

#include <gtest/gtest.h>

namespace dc::server {
namespace {

/// Tells if an address needs TLS or the special permission.
bool needs_tls(const char* listen) {
    ServerSettings s;
    s.listen = listen;
    return !check_settings(s).ok();
}

/// Plain HTTP is only for this computer, unless the settings permit it.
TEST(ServerSettings, PlainHttp) {
    EXPECT_FALSE(needs_tls("127.0.0.1"));
    EXPECT_FALSE(needs_tls("::1"));
    EXPECT_FALSE(needs_tls("localhost"));
    EXPECT_TRUE(needs_tls("0.0.0.0"));
    EXPECT_TRUE(needs_tls("::"));
    EXPECT_TRUE(needs_tls("192.168.1.20"));
    ServerSettings s;
    s.listen = "0.0.0.0";
    s.allow_plain_http = true;
    EXPECT_TRUE(check_settings(s).ok());
}

/// TLS needs both files.
TEST(ServerSettings, BothTlsFiles) {
    ServerSettings s;
    s.tls_cert = "cert.pem";
    EXPECT_FALSE(check_settings(s).ok());
    s.tls_key = "key.pem";
    s.listen = "0.0.0.0";
    EXPECT_TRUE(check_settings(s).ok());
}

/// The keys have a prefix, and an incorrect value gives a message for people.
TEST(ServerSettings, Bind) {
    ServerSettings s;
    SettingsMap map;
    s.bind(map, "server.");
    const auto file =
        Settings::parse(R"({"server": {"listen": "::1", "port": 8640, "tls": {"cert": "c", "key": "k"}}})");
    ASSERT_TRUE(map.check(file.value()).ok());
    map.load(file.value());
    EXPECT_EQ(s.listen, "::1");
    EXPECT_EQ(s.port, 8640);
    EXPECT_EQ(s.tls_key, "k");
    EXPECT_EQ(s.workers, 8U);
    EXPECT_EQ(map.check(Settings::parse(R"({"server": {"port": 0}})").value()).error().message,
              "The setting \"server.port\" must be a whole number from 1 to 65535.");
}

}  // namespace
}  // namespace dc::server
