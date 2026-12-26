// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A connection that carries bytes: a TCP socket, or TLS over one.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>

namespace dc::net::detail {

/// The base class of the connections that the WebSocket client can use.
class Stream {
public:
    /// Closes the connection.
    virtual ~Stream() = default;

    /// Sends all the bytes.
    [[nodiscard]] virtual Result<void> send_all(std::span<const u8> data) = 0;

    /// Waits up to timeout_ms for bytes and reads them into buffer. Gives 0 after the timeout.
    /// Gives an io error when the other side closed the connection.
    [[nodiscard]] virtual Result<usize> receive(std::span<u8> buffer, u32 timeout_ms) = 0;

    /// Tells if the connection is open.
    [[nodiscard]] virtual bool valid() const noexcept = 0;

    /// Closes the connection.
    virtual void close() noexcept = 0;

protected:
    /// Makes the base part.
    Stream() = default;
    /// Copies nothing.
    Stream(const Stream&) = default;
    /// Copies nothing.
    Stream& operator=(const Stream&) = default;
};

}  // namespace dc::net::detail
