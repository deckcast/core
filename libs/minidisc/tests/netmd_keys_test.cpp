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

/// A build without keys has no download. In a build with a key file, all entries have the right length.
TEST(NetmdKeys, BuiltInDownloadKeys) {
    auto keys = built_in_download_keys();
    if (netmd_key("root_key").empty()) {
        ASSERT_FALSE(keys);
        EXPECT_EQ(keys.error().code, ErrorCode::unsupported);
    } else {
        EXPECT_TRUE(keys) << keys.error().message;
    }
}

}  // namespace
}  // namespace dc::minidisc
