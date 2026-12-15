// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/netmd_keys.hpp>

#include <gtest/gtest.h>

namespace dc::minidisc {
namespace {

/// A name that no key file has gives an empty key.
TEST(NetmdKeys, UnknownNameIsEmpty) {
    EXPECT_TRUE(netmd_key("no_such_key").empty());
    EXPECT_TRUE(netmd_key("").empty());
}

}  // namespace
}  // namespace dc::minidisc
