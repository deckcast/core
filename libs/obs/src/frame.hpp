// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The frames of the WebSocket protocol (RFC 6455): encode, and read from a stream of bytes.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

namespace dc::obs::detail {

/// The opcode of a frame.
enum class Opcode : u8 {
    continuation = 0x0,  ///< The next part of a message.
    text = 0x1,          ///< The first part of a text message.
    binary = 0x2,        ///< The first part of a binary message.
    close = 0x8,         ///< The connection closes.
    ping = 0x9,          ///< A ping. The other side answers with a pong.
    pong = 0xA,          ///< The answer to a ping.
};

/// One frame.
struct Frame {
    bool fin{true};               ///< The last frame of the message.
    Opcode opcode{Opcode::text};  ///< The opcode.
    std::vector<u8> payload;      ///< The payload, unmasked.
};

/// Encodes one frame. A client masks its frames with a mask key; a server does not.
[[nodiscard]] std::vector<u8> encode_frame(Opcode opcode, std::span<const u8> payload, bool fin,
                                           const std::optional<std::array<u8, 4>>& mask);

/// Encodes one text frame.
[[nodiscard]] std::vector<u8> encode_text(std::string_view text, const std::optional<std::array<u8, 4>>& mask);

/// Gives the payload of a close frame: the code (big-endian) and the reason.
[[nodiscard]] std::vector<u8> close_payload(u16 code, std::string_view reason);

/// Reads frames from a stream of bytes.
class FrameReader {
public:
    /// Makes a reader that refuses a frame with a payload over max_payload bytes.
    explicit FrameReader(usize max_payload = 16U * 1024U * 1024U) : max_payload_(max_payload) {}

    /// Adds bytes from the stream.
    void feed(std::span<const u8> bytes);

    /// Gives the next complete frame, or nothing when more bytes are necessary.
    /// Gives a parse error for a frame that breaks the protocol.
    [[nodiscard]] Result<std::optional<Frame>> next();

private:
    usize max_payload_;
    std::vector<u8> buffer_;
    usize start_{0};
};

/// Gives the Sec-WebSocket-Accept value for a Sec-WebSocket-Key value.
[[nodiscard]] std::string accept_key(std::string_view key);

}  // namespace dc::obs::detail
