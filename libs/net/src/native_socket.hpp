// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The differences between Winsock and the sockets of POSIX systems. Only the source files of the sockets include it,
/// because it includes the headers of the system.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// winsock2.h must come before windows.h, which ws2tcpip.h includes.
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace dc::net::detail {

#if defined(_WIN32)
using Native = SOCKET;
using AddressSize = int;
/// Gives the code of the last socket error.
inline int last_error() noexcept {
    return WSAGetLastError();
}
/// Waits for events on one socket.
inline int poll_one(Native s, short events, int timeout_ms) {
    WSAPOLLFD fd{};
    fd.fd = s;
    fd.events = events;
    const int n = WSAPoll(&fd, 1, timeout_ms);
    return n > 0 ? fd.revents : n;
}
/// Closes a native socket.
inline void close_native(Native s) noexcept {
    closesocket(s);
}
/// Starts Winsock one time.
inline bool start_sockets() {
    static const bool started = [] {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
}
/// Sets a socket to blocking or non-blocking mode.
inline void set_blocking(Native s, bool blocking) {
    u_long mode = blocking ? 0 : 1;
    ioctlsocket(s, FIONBIO, &mode);
}
/// Tells if a connect is still in progress.
inline bool connect_pending(int error) noexcept {
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
}
#else
using Native = int;
using AddressSize = socklen_t;
/// Gives the code of the last socket error.
inline int last_error() noexcept {
    return errno;
}
/// Waits for events on one socket.
inline int poll_one(Native s, short events, int timeout_ms) {
    pollfd fd{};
    fd.fd = s;
    fd.events = events;
    int n = 0;
    do {
        n = ::poll(&fd, 1, timeout_ms);
    } while (n < 0 && errno == EINTR);
    return n > 0 ? fd.revents : n;
}
/// Closes a native socket.
inline void close_native(Native s) noexcept {
    ::close(s);
}
/// Sockets need no start on POSIX systems.
inline bool start_sockets() {
    return true;
}
/// Sets a socket to blocking or non-blocking mode.
inline void set_blocking(Native s, bool blocking) {
    const int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK));
}
/// Tells if a connect is still in progress.
inline bool connect_pending(int error) noexcept {
    return error == EINPROGRESS;
}
#endif

/// Converts a stored handle to the native type.
inline Native native(std::uintptr_t handle) noexcept {
    return static_cast<Native>(handle);
}

/// Converts a native socket to the stored handle.
inline std::uintptr_t stored(Native s) noexcept {
    return static_cast<std::uintptr_t>(s);
}

/// Tells if a native socket is valid.
inline bool is_valid(Native s) noexcept {
#if defined(_WIN32)
    return s != INVALID_SOCKET;
#else
    return s >= 0;
#endif
}

/// Converts a timeout to the int of poll.
inline int to_poll_timeout(u32 timeout_ms) noexcept {
    return timeout_ms > 0x7fffffffU ? 0x7fffffff : static_cast<int>(timeout_ms);
}

/// Makes an error for a failed socket call.
inline Error socket_error(const std::string& what) {
    return Error{ErrorCode::io, what + " (error " + std::to_string(last_error()) + ")."};
}

}  // namespace dc::net::detail
