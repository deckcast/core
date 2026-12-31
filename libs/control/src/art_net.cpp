// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/art_net.hpp>

#include <algorithm>
#include <string_view>

namespace dc::control {

namespace {

/// The text at the start of each message, with the 0 at its end.
constexpr std::array<u8, 8> art_net_id{'A', 'r', 't', '-', 'N', 'e', 't', 0};
constexpr u8 protocol_version = 14;

/// The types of messages.
enum class OpCode : u16 { poll = 0x2000, poll_reply = 0x2100, dmx = 0x5000 };

/// The places of the values in the answer of a node.
namespace reply {
constexpr usize net = 18;
constexpr usize sub_net = 19;
constexpr usize short_name = 26;
constexpr usize short_name_bytes = 18;
constexpr usize long_name = 44;
constexpr usize long_name_bytes = 64;
constexpr usize port_types = 174;
constexpr usize output_universes = 190;
constexpr usize ports = 4;
constexpr usize min_bytes = 207;
}  // namespace reply

/// Writes the first 10 bytes: the text and the type, low byte first.
void write_head(OpCode type, std::span<u8> out) noexcept {
    std::ranges::copy(art_net_id, out.begin());
    out[8] = static_cast<u8>(static_cast<u16>(type) & 0xFFU);
    out[9] = static_cast<u8>(static_cast<u16>(type) >> 8U);
}

/// Tells if a message has the text and the type.
bool has_head(OpCode type, std::span<const u8> message) noexcept {
    std::array<u8, 10> head{};
    write_head(type, head);
    return message.size() >= head.size() && std::ranges::equal(message.first(head.size()), head);
}

/// Reads a text that ends at a 0 or at the end of its field. Control characters become spaces, because the text comes
/// from the network and the user sees it.
std::string text_field(std::span<const u8> field) {
    std::string out(field.begin(), std::ranges::find(field, u8{0}));
    std::ranges::replace_if(out, [](char c) { return static_cast<u8>(c) < 0x20 || static_cast<u8>(c) > 0x7E; }, ' ');
    return out;
}

}  // namespace

/// The length has its high byte first, but the universe has its low byte first.
void write_art_dmx(u16 universe, u8 sequence, const DmxFrame& frame, ArtDmxMessage& out) noexcept {
    write_head(OpCode::dmx, out);
    out[10] = 0;
    out[11] = protocol_version;
    out[12] = sequence;
    out[13] = 0;  // The input of the sender, only for information.
    out[14] = static_cast<u8>(universe & 0xFFU);
    out[15] = static_cast<u8>(universe >> 8U);
    out[16] = static_cast<u8>(dmx_channels >> 8U);
    out[17] = static_cast<u8>(dmx_channels & 0xFFU);
    std::ranges::copy(frame, out.begin() + 18);
}

/// The two last bytes are 0: no messages except the answers.
std::array<u8, 14> art_poll() noexcept {
    std::array<u8, 14> out{};
    write_head(OpCode::poll, out);
    out[11] = protocol_version;
    return out;
}

/// Reads only the fields that core uses. A universe number has three parts in three fields.
std::optional<ArtNode> read_art_poll_reply(std::span<const u8> message) {
    if (message.size() < reply::min_bytes || !has_head(OpCode::poll_reply, message)) {
        return std::nullopt;
    }
    ArtNode node;
    node.name = text_field(message.subspan(reply::long_name, reply::long_name_bytes));
    if (node.name.empty()) {
        node.name = text_field(message.subspan(reply::short_name, reply::short_name_bytes));
    }
    const u32 high = ((message[reply::net] & 0x7FU) << 8U) | ((message[reply::sub_net] & 0x0FU) << 4U);
    for (usize i = 0; i < reply::ports; ++i) {
        const bool sends_to_lamps = (message[reply::port_types + i] & 0x80U) != 0;
        if (sends_to_lamps) {
            node.universes.push_back(static_cast<u16>(high | (message[reply::output_universes + i] & 0x0FU)));
        }
    }
    return node;
}

#if !defined(DC_CONTROL_HAS_NET)
/// Tells that this build has no network.
Result<std::unique_ptr<LightPort>> make_art_net_port(const ArtNetOptions&) {
    return Error{ErrorCode::unsupported, "This version has no network functions, so Art-Net is not available."};
}
#endif

}  // namespace dc::control
