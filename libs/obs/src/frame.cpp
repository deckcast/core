// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "frame.hpp"

#include <deckcast/base/crypto.hpp>

#include <utility>

namespace dc::obs::detail {

/// Encodes one frame.
std::vector<std::uint8_t> encode_frame(Opcode opcode, std::span<const std::uint8_t> payload, bool fin,
                                       const std::optional<std::array<std::uint8_t, 4>>& mask) {
    std::vector<std::uint8_t> out;
    out.reserve(payload.size() + 14);
    out.push_back(static_cast<std::uint8_t>((fin ? 0x80U : 0U) | static_cast<std::uint8_t>(opcode)));
    const std::uint8_t mask_bit = mask ? 0x80U : 0U;
    const std::uint64_t size = payload.size();
    if (size < 126) {
        out.push_back(static_cast<std::uint8_t>(mask_bit | size));
    } else if (size <= 0xFFFF) {
        out.push_back(static_cast<std::uint8_t>(mask_bit | 126U));
        out.push_back(static_cast<std::uint8_t>(size >> 8));
        out.push_back(static_cast<std::uint8_t>(size));
    } else {
        out.push_back(static_cast<std::uint8_t>(mask_bit | 127U));
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<std::uint8_t>(size >> shift));
        }
    }
    if (mask) {
        out.insert(out.end(), mask->begin(), mask->end());
        for (std::size_t i = 0; i < payload.size(); ++i) {
            out.push_back(static_cast<std::uint8_t>(payload[i] ^ (*mask)[i % 4]));
        }
    } else {
        out.insert(out.end(), payload.begin(), payload.end());
    }
    return out;
}

/// Encodes one text frame.
std::vector<std::uint8_t> encode_text(std::string_view text, const std::optional<std::array<std::uint8_t, 4>>& mask) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
    return encode_frame(Opcode::text, std::span<const std::uint8_t>(bytes, text.size()), true, mask);
}

/// Gives the payload of a close frame.
std::vector<std::uint8_t> close_payload(std::uint16_t code, std::string_view reason) {
    std::vector<std::uint8_t> out;
    out.push_back(static_cast<std::uint8_t>(code >> 8));
    out.push_back(static_cast<std::uint8_t>(code));
    out.insert(out.end(), reason.begin(), reason.end());
    return out;
}

/// Adds bytes from the stream.
void FrameReader::feed(std::span<const std::uint8_t> bytes) {
    // Drop the bytes of the frames that next() gave.
    if (start_ > 0) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(start_));
        start_ = 0;
    }
    buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
}

/// Gives the next complete frame.
Result<std::optional<Frame>> FrameReader::next() {
    const std::size_t available = buffer_.size() - start_;
    const std::uint8_t* p = buffer_.data() + start_;
    if (available < 2) {
        return std::optional<Frame>{};
    }
    if ((p[0] & 0x70U) != 0) {
        return Error{ErrorCode::parse, "A WebSocket frame has reserved bits."};
    }
    const auto opcode = static_cast<Opcode>(p[0] & 0x0FU);
    switch (opcode) {
        case Opcode::continuation:
        case Opcode::text:
        case Opcode::binary:
        case Opcode::close:
        case Opcode::ping:
        case Opcode::pong: break;
        default: return Error{ErrorCode::parse, "A WebSocket frame has an unknown opcode."};
    }
    const bool fin = (p[0] & 0x80U) != 0;
    const bool control = (static_cast<std::uint8_t>(opcode) & 0x08U) != 0;
    const bool masked = (p[1] & 0x80U) != 0;
    std::uint64_t size = p[1] & 0x7FU;
    std::size_t header = 2;
    if (size == 126) {
        if (available < 4) {
            return std::optional<Frame>{};
        }
        size = (std::uint64_t{p[2]} << 8) | p[3];
        header = 4;
    } else if (size == 127) {
        if (available < 10) {
            return std::optional<Frame>{};
        }
        size = 0;
        for (std::size_t i = 0; i < 8; ++i) {
            size = (size << 8) | p[2 + i];
        }
        header = 10;
    }
    if (control && (size > 125 || !fin)) {
        return Error{ErrorCode::parse, "A WebSocket control frame is too long or in parts."};
    }
    if (size > max_payload_) {
        return Error{ErrorCode::parse, "A WebSocket frame is larger than " + std::to_string(max_payload_) + " bytes."};
    }
    const std::size_t mask_size = masked ? 4 : 0;
    const std::size_t total = header + mask_size + static_cast<std::size_t>(size);
    if (available < total) {
        return std::optional<Frame>{};
    }
    Frame frame;
    frame.fin = fin;
    frame.opcode = opcode;
    const std::uint8_t* data = p + header + mask_size;
    frame.payload.assign(data, data + size);
    if (masked) {
        const std::uint8_t* key = p + header;
        for (std::size_t i = 0; i < frame.payload.size(); ++i) {
            frame.payload[i] = static_cast<std::uint8_t>(frame.payload[i] ^ key[i % 4]);
        }
    }
    start_ += total;
    return std::optional<Frame>{std::move(frame)};
}

/// Gives the Sec-WebSocket-Accept value.
std::string accept_key(std::string_view key) {
    std::string text(key);
    text += "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    return to_base64(sha1(text));
}

}  // namespace dc::obs::detail
