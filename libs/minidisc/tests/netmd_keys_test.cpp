// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/netmd_download.hpp>
#include <deckcast/minidisc/netmd_keys.hpp>

#include <gtest/gtest.h>

namespace dc::minidisc {
namespace {

/// A name that no key file has gives an empty key.
TEST(NetmdKeys, UnknownNameIsEmpty) {
    EXPECT_TRUE(netmd_key("no_such_key").empty());
    EXPECT_TRUE(netmd_key("").empty());
}

/// A build without keys has no download. A build with a key file loads them or tells which entry is wrong.
TEST(NetmdKeys, BuiltInDownloadKeys) {
    auto keys = built_in_download_keys();
    if (netmd_key("root_key").empty()) {
        ASSERT_FALSE(keys);
        EXPECT_EQ(keys.error().code, ErrorCode::unsupported);
    } else if (!keys) {
        EXPECT_EQ(keys.error().code, ErrorCode::invalid_argument);
    }
}

}  // namespace
}  // namespace dc::minidisc
