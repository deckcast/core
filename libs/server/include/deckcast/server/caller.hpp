// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Who sent a request, and on which channels this caller has which role.

#include <deckcast/base/types.hpp>

#include <string>
#include <vector>

namespace dc::server {

/// The kinds of callers. The ID of a token and the ID of an account can be the same number.
enum class CallerKind {
    nobody,   ///< No sign-in.
    token,    ///< A program or a screen.
    account,  ///< A person.
};

/// The channel number for "all the channels".
inline constexpr s64 all_channels = 0;

/// A role on one channel.
struct ChannelRole {
    s64 channel{all_channels};  ///< The ID of the channel, or all_channels.
    std::string role;           ///< The role, for example "presenter".

    /// Compares both parts.
    [[nodiscard]] bool operator==(const ChannelRole&) const = default;
};

/// The person or the program that sent a request.
struct Caller {
    s64 id{0};         ///< The ID of the token or the account. 0 for a request with no sign-in.
    std::string name;  ///< The name for people and logs.
    std::string role;  ///< The role on all the channels, for example "editor". Can be empty for an account.
    s64 subject{0};    ///< What the token belongs to, for example a Keep host. 0 for nothing.
    CallerKind kind{CallerKind::nobody};  ///< What the ID means.
    std::vector<ChannelRole> channels{};  ///< The roles on single channels, in addition to role.
};

}  // namespace dc::server
