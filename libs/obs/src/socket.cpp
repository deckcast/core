// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "socket.hpp"

#include <chrono>
#include <cstring>
#include <utility>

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

namespace dc::obs::detail {

namespace {

#if defined(_WIN32)
using Native = SOCKET;
using AddressSize = int;
/// Gives the code of the last socket error.
int last_error() noexcept {
    return WSAGetLastError();
}
/// Waits for events on one socket.
int poll_one(Native s, short events, int timeout_ms) {
    WSAPOLLFD fd{};
    fd.fd = s;
    fd.events = events;
    const int n = WSAPoll(&fd, 1, timeout_ms);
    return n > 0 ? fd.revents : n;
}
/// Closes a native socket.
void close_native(Native s) noexcept {
    closesocket(s);
}
/// Starts Winsock one time.
bool start_sockets() {
    static const bool started = [] {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
}
/// Sets a socket to blocking or non-blocking mode.
void set_blocking(Native s, bool blocking) {
    u_long mode = blocking ? 0 : 1;
    ioctlsocket(s, FIONBIO, &mode);
}
/// Tells if a connect is still in progress.
bool connect_pending(int error) noexcept {
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
}
#else
using Native = int;
using AddressSize = socklen_t;
/// Gives the code of the last socket error.
int last_error() noexcept {
    return errno;
}
/// Waits for events on one socket.
int poll_one(Native s, short events, int timeout_ms) {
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
void close_native(Native s) noexcept {
    ::close(s);
}
/// Sockets need no start on POSIX systems.
bool start_sockets() {
    return true;
}
/// Sets a socket to blocking or non-blocking mode.
void set_blocking(Native s, bool blocking) {
    const int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK));
}
/// Tells if a connect is still in progress.
bool connect_pending(int error) noexcept {
    return error == EINPROGRESS;
}
#endif

/// Converts a stored handle to the native type.
Native native(std::uintptr_t handle) noexcept {
    return static_cast<Native>(handle);
}

/// Converts a native socket to the stored handle.
std::uintptr_t stored(Native s) noexcept {
    return static_cast<std::uintptr_t>(s);
}

/// Tells if a native socket is valid.
bool is_valid(Native s) noexcept {
#if defined(_WIN32)
    return s != INVALID_SOCKET;
#else
    return s >= 0;
#endif
}

/// Converts a timeout to the int of poll.
int to_poll_timeout(std::uint32_t timeout_ms) noexcept {
    return timeout_ms > 0x7fffffffU ? 0x7fffffff : static_cast<int>(timeout_ms);
}

/// Makes a message for a failed socket call.
Error socket_error(const std::string& what) {
    return Error{ErrorCode::io, what + " (error " + std::to_string(last_error()) + ")."};
}

/// Sets the options that every connection uses: no delay, and no SIGPIPE on macOS.
void set_connection_options(Native s) {
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), static_cast<AddressSize>(sizeof one));
#if defined(__APPLE__)
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, static_cast<AddressSize>(sizeof one));
#endif
}

}  // namespace

/// Closes the socket.
Socket::~Socket() {
    close();
}

/// Takes the socket of other.
Socket::Socket(Socket&& other) noexcept : handle_(std::exchange(other.handle_, invalid)) {}

/// Closes this socket and takes the socket of other.
Socket& Socket::operator=(Socket&& other) noexcept {
    return take(other);
}

/// Closes this socket and takes the socket of other.
Socket& Socket::take(Socket& other) noexcept {
    if (this != &other) {
        close();
        handle_ = std::exchange(other.handle_, invalid);
    }
    return *this;
}

/// Closes the socket.
void Socket::close() noexcept {
    if (handle_ != invalid) {
        close_native(native(handle_));
        handle_ = invalid;
    }
}

/// Connects to a host and a port.
Result<Socket> Socket::connect(const std::string& host, std::uint16_t port, std::uint32_t timeout_ms) {
    if (!start_sockets()) {
        return Error{ErrorCode::io, "The sockets of the system did not start."};
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* list = nullptr;
    const std::string service = std::to_string(port);
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &list) != 0 || list == nullptr) {
        return Error{ErrorCode::not_found, "The host \"" + host + "\" is not known."};
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    Error last{ErrorCode::io, "Could not connect to " + host + ":" + service + "."};
    for (addrinfo* a = list; a != nullptr; a = a->ai_next) {
        const Native s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (!is_valid(s)) {
            continue;
        }
        Socket socket(stored(s));
        set_blocking(s, false);
        if (::connect(s, a->ai_addr, static_cast<AddressSize>(a->ai_addrlen)) != 0) {
            if (!connect_pending(last_error())) {
                last = socket_error("Could not connect to " + host + ":" + service);
                continue;
            }
            const auto left =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            const int events =
                poll_one(s, static_cast<short>(POLLOUT), left.count() > 0 ? static_cast<int>(left.count()) : 0);
            if (events <= 0) {
                last = Error{ErrorCode::io, "The connection to " + host + ":" + service + " timed out."};
                continue;
            }
            int error = 0;
            AddressSize size = static_cast<AddressSize>(sizeof error);
            getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size);
            if (error != 0) {
                last = Error{ErrorCode::io, "Could not connect to " + host + ":" + service + " (error " +
                                                std::to_string(error) + ")."};
                continue;
            }
        }
        set_blocking(s, true);
        set_connection_options(s);
        freeaddrinfo(list);
        return socket;
    }
    freeaddrinfo(list);
    return last;
}

/// Listens on 127.0.0.1.
Result<Socket> Socket::listen_local(std::uint16_t port) {
    if (!start_sockets()) {
        return Error{ErrorCode::io, "The sockets of the system did not start."};
    }
    const Native s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (!is_valid(s)) {
        return socket_error("Could not make a socket");
    }
    Socket socket(stored(s));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&address), static_cast<AddressSize>(sizeof address)) != 0 ||
        ::listen(s, 4) != 0) {
        return socket_error("Could not listen on 127.0.0.1");
    }
    return socket;
}

/// Waits for a connection.
Result<Socket> Socket::accept(std::uint32_t timeout_ms) {
    const int events = poll_one(native(handle_), static_cast<short>(POLLIN), to_poll_timeout(timeout_ms));
    if (events <= 0) {
        return Error{ErrorCode::io, "No connection came before the timeout."};
    }
    const Native s = ::accept(native(handle_), nullptr, nullptr);
    if (!is_valid(s)) {
        return socket_error("Could not accept a connection");
    }
    set_connection_options(s);
    return Socket(stored(s));
}

/// Gives the local port.
std::uint16_t Socket::port() const {
    sockaddr_storage address{};
    AddressSize size = static_cast<AddressSize>(sizeof address);
    if (getsockname(native(handle_), reinterpret_cast<sockaddr*>(&address), &size) != 0) {
        return 0;
    }
    if (address.ss_family == AF_INET) {
        return ntohs(reinterpret_cast<const sockaddr_in*>(&address)->sin_port);
    }
    return ntohs(reinterpret_cast<const sockaddr_in6*>(&address)->sin6_port);
}

/// Sends all the bytes.
Result<void> Socket::send_all(std::span<const std::uint8_t> data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const std::size_t left = data.size() - sent;
        const int chunk = left > 0x40000000U ? 0x40000000 : static_cast<int>(left);
#if defined(_WIN32)
        const int n = ::send(native(handle_), reinterpret_cast<const char*>(data.data() + sent), chunk, 0);
#elif defined(MSG_NOSIGNAL)
        const auto n = ::send(native(handle_), data.data() + sent, static_cast<std::size_t>(chunk), MSG_NOSIGNAL);
#else
        const auto n = ::send(native(handle_), data.data() + sent, static_cast<std::size_t>(chunk), 0);
#endif
        if (n <= 0) {
#if !defined(_WIN32)
            if (n < 0 && errno == EINTR) {
                continue;
            }
#endif
            return socket_error("Could not send on the connection");
        }
        sent += static_cast<std::size_t>(n);
    }
    return {};
}

/// Waits for bytes and reads them.
Result<std::size_t> Socket::receive(std::span<std::uint8_t> buffer, std::uint32_t timeout_ms) {
    const int events = poll_one(native(handle_), static_cast<short>(POLLIN), to_poll_timeout(timeout_ms));
    if (events < 0) {
        return socket_error("Could not wait for the connection");
    }
    if (events == 0) {
        return std::size_t{0};
    }
    const int size = buffer.size() > 0x40000000U ? 0x40000000 : static_cast<int>(buffer.size());
#if defined(_WIN32)
    const int n = ::recv(native(handle_), reinterpret_cast<char*>(buffer.data()), size, 0);
#else
    const auto n = ::recv(native(handle_), buffer.data(), static_cast<std::size_t>(size), 0);
#endif
    if (n == 0) {
        return Error{ErrorCode::io, "The other side closed the connection."};
    }
    if (n < 0) {
        return socket_error("Could not read from the connection");
    }
    return static_cast<std::size_t>(n);
}

}  // namespace dc::obs::detail
