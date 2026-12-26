// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads the address of a server. Internal to the library.

#include <deckcast/base/result.hpp>
#include <deckcast/net/websocket.hpp>

#include <string_view>

namespace dc::client::detail {

/// Makes the options of a WebSocket connection from an address, for example "https://192.168.1.20:8650" and
/// "http://[::1]:80". The path after the port must be empty.
[[nodiscard]] Result<net::WebSocketOptions> websocket_options(std::string_view url);

}  // namespace dc::client::detail
