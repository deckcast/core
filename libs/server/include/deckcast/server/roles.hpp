// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The roles of a server. Each program gives its own roles and permissions, because core does not know them.

#include <deckcast/base/types.hpp>
#include <deckcast/server/caller.hpp>

#include <functional>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace dc::server {

/// Tells which role has which permission.
class Roles {
public:
    /// Adds a role. It has the permissions, and all the permissions of the roles in includes. Add those roles first.
    Roles& add(std::string name, std::initializer_list<std::string_view> permissions,
               std::initializer_list<std::string_view> includes = {});

    /// Tells if a role is known.
    [[nodiscard]] bool has(std::string_view role) const { return roles_.contains(role); }

    /// Tells if a role has a permission. An empty permission needs only a known role.
    [[nodiscard]] bool permits(std::string_view role, std::string_view permission) const;

    /// Tells if a caller has a permission on a channel: from the role on all the channels, or from the role on this
    /// channel. all_channels needs the role on all the channels. A handler uses it when the channel is in the body.
    [[nodiscard]] bool permits(const Caller& caller, std::string_view permission, s64 channel = all_channels) const;

private:
    using Permissions = std::set<std::string, std::less<>>;

    std::map<std::string, Permissions, std::less<>> roles_;
};

}  // namespace dc::server
