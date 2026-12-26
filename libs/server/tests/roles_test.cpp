// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/roles.hpp>

#include <gtest/gtest.h>

namespace dc::server {
namespace {

/// A role has its permissions and those of the roles that it includes.
TEST(Roles, Includes) {
    Roles roles;
    roles.add("reader", {"read"}).add("editor", {"edit"}, {"reader"}).add("admin", {"manage"}, {"editor"});
    EXPECT_TRUE(roles.permits("admin", "read"));
    EXPECT_TRUE(roles.permits("editor", "read"));
    EXPECT_TRUE(roles.permits("reader", ""));
    EXPECT_FALSE(roles.permits("reader", "edit"));
    EXPECT_FALSE(roles.permits("editor", "manage"));
}

/// An unknown role permits nothing, also when a route needs no permission.
TEST(Roles, Unknown) {
    Roles roles;
    roles.add("reader", {"read"});
    EXPECT_FALSE(roles.has("guest"));
    EXPECT_FALSE(roles.permits("guest", ""));
    EXPECT_FALSE(roles.permits("", "read"));
}

}  // namespace
}  // namespace dc::server
