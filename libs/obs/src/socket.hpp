// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A TCP socket with timeouts, for Windows (Winsock) and POSIX systems.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include <deckcast/base/result.hpp>

namespace dc::obs::detail {

/// One TCP connection, or one listening socket. It closes the socket when it is destroyed.
class Socket {
public:
    /// Makes a closed socket.
    Socket() = default;
    /// Closes the socket.
    ~Socket();
    /// Takes the socket of other.
    Socket(Socket&& other) noexcept;
    /// Closes this socket and takes the socket of other.
    Socket& operator=(Socket&& other) noexcept;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    /// Connects to a host name or address and a port. It waits up to timeout_ms.
    [[nodiscard]] static Result<Socket> connect(const std::string& host, std::uint16_t port, std::uint32_t timeout_ms);

    /// Listens on 127.0.0.1. Port 0 picks a free port; port() gives it.
    [[nodiscard]] static Result<Socket> listen_local(std::uint16_t port = 0);

    /// Waits up to timeout_ms for a connection to a listening socket.
    [[nodiscard]] Result<Socket> accept(std::uint32_t timeout_ms);

    /// Gives the local port.
    [[nodiscard]] std::uint16_t port() const;

    /// Sends all the bytes.
    [[nodiscard]] Result<void> send_all(std::span<const std::uint8_t> data);

    /// Waits up to timeout_ms for bytes and reads them into buffer. Gives 0 after the timeout.
    /// Gives an io error when the other side closed the connection.
    [[nodiscard]] Result<std::size_t> receive(std::span<std::uint8_t> buffer, std::uint32_t timeout_ms);

    /// Tells if the socket is open.
    [[nodiscard]] bool valid() const noexcept { return handle_ != invalid; }

    /// Closes the socket.
    void close() noexcept;

private:
    /// The value of a closed socket.
    static constexpr std::uintptr_t invalid = ~std::uintptr_t{0};

    /// Closes this socket and takes the socket of other.
    Socket& take(Socket& other) noexcept;

    /// Takes a native socket.
    explicit Socket(std::uintptr_t handle) noexcept : handle_(handle) {}

    std::uintptr_t handle_{invalid};
};

}  // namespace dc::obs::detail
