// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A WebSocket client (RFC 6455) for text messages over TCP, without TLS (ws:// only).

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/net/tls.hpp>

namespace dc::net {

/// A connection that sends and receives text messages.
class WebSocket {
public:
    /// Closes the connection.
    virtual ~WebSocket() = default;
    /// Sends one text message.
    [[nodiscard]] virtual Result<void> send_text(std::string_view text) = 0;
    /// Waits up to timeout_ms for one message. Gives nothing after the timeout.
    /// Gives an io error when the connection closed. close_code() then gives the code of the other side.
    [[nodiscard]] virtual Result<std::optional<std::string>> receive(u32 timeout_ms) = 0;
    /// Sends a close frame with a code and closes the connection.
    virtual void close(u16 code = 1000) = 0;
    /// Gives the close code that the other side sent, or 0.
    [[nodiscard]] virtual u16 close_code() const noexcept = 0;
    /// Gives the fingerprint of the key of the server, or an empty text for a connection with no TLS. See TlsOptions.
    [[nodiscard]] virtual std::string server_key() const { return {}; }
};

/// The settings of a WebSocket connection.
struct WebSocketOptions {
    std::string host{"127.0.0.1"};  ///< The host name or address.
    u16 port{80};                   ///< The TCP port.
    std::string path{"/"};          ///< The path of the request.
    std::string protocol;           ///< The subprotocol to ask for. It can be empty.
    u32 timeout_ms{3000};           ///< The time for the connection, and the time for each handshake.
    Fields headers;                 ///< Extra headers of the request, for example Authorization.
    TlsOptions tls;                 ///< The encryption (wss).
};

/// Connects and does the opening handshake.
/// Gives not_found for an unknown host, io when the connection or the handshake fails, and parse when the
/// server does not answer as a WebSocket server.
[[nodiscard]] Result<std::unique_ptr<WebSocket>> connect_websocket(const WebSocketOptions& options);

}  // namespace dc::net
