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

/// A role on one channel has no effect on the other channels. A role on all the channels has.
TEST(Roles, Channels) {
    Roles roles;
    roles.add("reader", {"read"}).add("editor", {"edit"}, {"reader"});
    Caller caller;
    caller.role = "reader";
    caller.channels = {{3, "editor"}, {4, "unknown"}};
    EXPECT_TRUE(roles.permits(caller, "edit", 3));
    EXPECT_FALSE(roles.permits(caller, "edit", 4));
    EXPECT_FALSE(roles.permits(caller, "edit"));
    EXPECT_TRUE(roles.permits(caller, "read", 4));
    EXPECT_TRUE(roles.permits(caller, "read"));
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
