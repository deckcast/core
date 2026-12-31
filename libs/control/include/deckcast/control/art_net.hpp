// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Art-Net 4: DMX in UDP messages on the local network. The messages and the light port.
/// Art-Net™ Designed by and Copyright Artistic Licence.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/control/dmx.hpp>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::control {

/// The UDP port of Art-Net, for the sender and for the receiver.
inline constexpr u16 art_net_port = 6454;

/// The highest number of a universe: 15 bits.
inline constexpr u16 art_net_last_universe = 0x7FFF;

/// A message with the values of one universe: 18 bytes before the values.
using ArtDmxMessage = std::array<u8, 18 + dmx_channels>;

/// Writes the message for a universe. sequence is 1 to 255, and a node drops a message that comes after a newer one.
void write_art_dmx(u16 universe, u8 sequence, const DmxFrame& frame, ArtDmxMessage& out) noexcept;

/// Gives the message that asks all the nodes to tell who they are.
[[nodiscard]] std::array<u8, 14> art_poll() noexcept;

/// The answer of a node.
struct ArtNode {
    std::string name;            ///< The long name of the node, or its short name. It can be empty.
    std::vector<u16> universes;  ///< The universes that the node sends to its lamps.
};

/// Reads the answer of a node to art_poll(). Gives no value for a different message.
[[nodiscard]] std::optional<ArtNode> read_art_poll_reply(std::span<const u8> message);

/// The settings of an Art-Net port.
struct ArtNetOptions {
    std::string address{};  ///< The IPv4 address of one node, or empty to find the nodes.
    u16 first_universe{
        0};  ///< The universe of the first frame. The next frames use the next numbers. Many nodes have 0.
    bool loopback{false};         ///< Use only the interface inside this computer. The tests use it.
    u16 node_port{art_net_port};  ///< The port of the nodes. The tests change it.
    u16 own_port{art_net_port};   ///< The port of this computer. The tests set it to 0 for a free port.
};

/// Makes a light port for Art-Net. With an address it always sends to this node. Without one, it looks for nodes, and
/// sends each universe only to the nodes that use it. Gives invalid_argument for an address that is not IPv4 or a
/// universe that is too high, and unsupported when core has no dc_net.
[[nodiscard]] Result<std::unique_ptr<LightPort>> make_art_net_port(const ArtNetOptions& options = {});

}  // namespace dc::control
