// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/roles.hpp>

#include <algorithm>
#include <utility>

namespace dc::server {

/// Copies the permissions of the included roles, so that permits() has one search.
Roles& Roles::add(std::string name, std::initializer_list<std::string_view> permissions,
                  std::initializer_list<std::string_view> includes) {
    Permissions all(permissions.begin(), permissions.end());
    for (const std::string_view other : includes) {
        if (const auto it = roles_.find(other); it != roles_.end()) {
            all.insert(it->second.begin(), it->second.end());
        }
    }
    roles_.insert_or_assign(std::move(name), std::move(all));
    return *this;
}

/// An unknown role has no permission.
bool Roles::permits(std::string_view role, std::string_view permission) const {
    const auto it = roles_.find(role);
    return it != roles_.end() && (permission.empty() || it->second.contains(permission));
}

/// Looks at the general role first.
bool Roles::permits(const Caller& caller, std::string_view permission, s64 channel) const {
    return permits(caller.role, permission) ||
           (channel != all_channels && std::ranges::any_of(caller.channels, [&](const ChannelRole& known) {
                return known.channel == channel && permits(known.role, permission);
            }));
}

}  // namespace dc::server
