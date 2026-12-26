// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The client side of TLS over a TCP socket.

#include <deckcast/net/tls.hpp>

#include <memory>
#include <string>

#include "socket.hpp"

namespace dc::net::detail {

/// An encrypted connection.
struct TlsConnection {
    std::unique_ptr<Stream> stream;  ///< The connection.
    std::string server_key;          ///< The fingerprint of the key of the server.
};

/// Does the TLS handshake on a connected socket and checks the server. Gives an io error for a server that is not
/// correct, and unsupported in a build with no TLS.
[[nodiscard]] Result<TlsConnection> start_tls(Socket socket, const std::string& host, const TlsOptions& options,
                                              u32 timeout_ms);

}  // namespace dc::net::detail
