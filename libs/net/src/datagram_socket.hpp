// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A UDP socket for one network interface and one multicast group, and the list of the network interfaces.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace dc::net::detail {

/// An IPv4 address of this computer. All the addresses have their first byte in the highest bits.
struct LocalInterface {
    u32 address{0};  ///< The address.
    u32 mask{0};     ///< The bits that all computers of this network have in common.

    /// Tells if an address is in the network of this interface.
    [[nodiscard]] bool reaches(u32 other) const noexcept { return (other & mask) == (address & mask); }
    /// Compares both members.
    [[nodiscard]] bool operator==(const LocalInterface&) const = default;
};

/// Gives the interfaces that are on. With loopback, it gives only the interface inside this computer, for tests.
[[nodiscard]] std::vector<LocalInterface> local_interfaces(bool loopback);

/// Gives the address that this computer uses for a connection to a different network, or 0 when there is no such way.
/// It sends nothing.
[[nodiscard]] u32 outgoing_address();

/// Writes an address, for example "192.168.1.20".
[[nodiscard]] std::string ipv4_text(u32 address);

/// The sender or the receiver of a message.
struct Endpoint {
    u32 address{0};  ///< The IPv4 address.
    u16 port{0};     ///< The port.
};

/// Sends and receives messages on one interface. It closes the socket when it is destroyed.
class DatagramSocket {
public:
    /// Opens a socket that sends to multicast groups through an interface. It takes a free port.
    [[nodiscard]] static Result<DatagramSocket> open(const LocalInterface& card);

    /// Opens a socket that also receives the messages for a group on its port. More than one program can use the port.
    [[nodiscard]] static Result<DatagramSocket> open_group(const LocalInterface& card, const Endpoint& group);

    /// Closes the socket.
    ~DatagramSocket();
    /// Takes the socket of other.
    DatagramSocket(DatagramSocket&& other) noexcept;
    /// Closes this socket and takes the socket of other.
    DatagramSocket& operator=(DatagramSocket&& other) noexcept;
    DatagramSocket(const DatagramSocket&) = delete;
    DatagramSocket& operator=(const DatagramSocket&) = delete;

    /// Sends one message.
    [[nodiscard]] Result<void> send(const Endpoint& to, std::span<const u8> data) const;

    /// Reads one message that is there, and does not wait. Gives its part of the buffer, which is empty when no message
    /// is there.
    [[nodiscard]] std::span<const u8> receive(std::span<u8> buffer, Endpoint& from) const;

    /// Gives the interface.
    [[nodiscard]] const LocalInterface& card() const noexcept { return card_; }

    /// Waits until one of the sockets has a message, or until the time is over.
    static void wait(std::span<const DatagramSocket> sockets, std::chrono::milliseconds time);

private:
    static constexpr std::uintptr_t invalid = ~std::uintptr_t{0};

    /// Takes a native socket.
    DatagramSocket(std::uintptr_t handle, const LocalInterface& card) noexcept : handle_(handle), card_(card) {}

    /// Makes a socket with no port that sends through the interface.
    [[nodiscard]] static Result<DatagramSocket> make(const LocalInterface& card);

    /// Gives the socket an address and a port of this computer.
    [[nodiscard]] Result<void> bind_to(const Endpoint& local) const;

    std::uintptr_t handle_{invalid};
    LocalInterface card_;
};

}  // namespace dc::net::detail
