// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The settings of an encrypted connection and the fingerprint of a server key.

#include <string>

namespace dc::net {

/// How a client checks the server of an encrypted connection.
struct TlsOptions {
    bool enabled{false};  ///< Use TLS.
    /// The fingerprint of the key of the server: the SHA-256 of its public key, as 64 hexadecimal digits. When it has a
    /// value, only a server with this key is correct, and the name and the issuer of its certificate do not count.
    std::string pinned_key;
    /// Accepts each server. Only for a protocol that checks WebSocket::server_key() itself, such as the pairing.
    bool any_server{false};
    std::string ca_bundle;  ///< A file with the certificates of trusted issuers (PEM). Empty uses those of the system.
};

/// Tells if this build can make encrypted WebSocket connections. It needs OpenSSL.
[[nodiscard]] bool has_tls() noexcept;

}  // namespace dc::net
