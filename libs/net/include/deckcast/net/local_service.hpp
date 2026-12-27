// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Programs that find each other on the local network with no server: multicast DNS (RFC 6762) and DNS-SD (RFC 6763),
/// which printers and media players also use.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/net/http.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dc::net {

/// What a program tells the local network about itself.
struct LocalService {
    std::string name;     ///< The name for people, 63 bytes at most, for example "Vox on BAR-PC". It must be unique.
    std::string type;     ///< The type and the protocol, for example "_deckcast._tcp".
    std::string host;     ///< The name of the computer for this service, with no dot. The address is "<host>.local".
    u16 port{0};          ///< The port of the program.
    Fields texts;         ///< More values. A name and its value have 254 bytes at most together.
    std::string address;  ///< The IPv4 address. Only find_local_services() sets it.

    /// Gives a value of texts, or an empty text.
    [[nodiscard]] std::string text(std::string_view name) const;
};

/// Selects the network. The default values are for normal use.
struct LocalNetwork {
    u16 port{5353};        ///< The UDP port. Tests use a different one, so that they do not see the real network.
    bool loopback{false};  ///< Uses only the interface inside this computer.
};

/// Tells the local network about a service until it is destroyed. It answers the searches of other computers on a
/// thread of its own, and it uses new network connections of the computer after some seconds.
class LocalAnnouncer {
public:
    /// Starts to answer. Gives ErrorCode::invalid_argument for a service that is not correct. A computer with no
    /// network is not an error, because the network can come later.
    [[nodiscard]] static Result<std::unique_ptr<LocalAnnouncer>> start(const LocalService& service,
                                                                       const LocalNetwork& network = {});

    /// Tells the network that the service ends.
    virtual ~LocalAnnouncer() = default;

    LocalAnnouncer(const LocalAnnouncer&) = delete;
    LocalAnnouncer& operator=(const LocalAnnouncer&) = delete;

protected:
    /// Makes the base part.
    LocalAnnouncer() = default;
};

/// Searches for the services of a type on all networks of this computer. It always waits for the complete time, or
/// until stop becomes true, because a service can answer late. The answers come from computers that did not sign in, so
/// use them only as a hint.
[[nodiscard]] std::vector<LocalService> find_local_services(
    std::string_view type, std::chrono::milliseconds time = std::chrono::milliseconds(1500),
    const std::atomic<bool>* stop = nullptr, const LocalNetwork& network = {});

/// Gives the IPv4 address of this computer for the other devices on the local network, for example "192.168.1.20". A
/// computer can have more than one: the address of the way to the internet comes first. Gives an empty text for a
/// computer with no network.
[[nodiscard]] std::string local_address();

}  // namespace dc::net
