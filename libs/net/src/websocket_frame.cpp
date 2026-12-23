// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "websocket_frame.hpp"

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/types.hpp>

#include <utility>

namespace dc::net::detail {

/// Encodes one frame.
std::vector<u8> encode_frame(Opcode opcode, std::span<const u8> payload, bool fin,
                             const std::optional<std::array<u8, 4>>& mask) {
    std::vector<u8> out;
    out.reserve(payload.size() + 14);
    out.push_back(static_cast<u8>((fin ? 0x80U : 0U) | static_cast<u8>(opcode)));
    const u8 mask_bit = mask ? 0x80U : 0U;
    const u64 size = payload.size();
    if (size < 126) {
        out.push_back(static_cast<u8>(mask_bit | size));
    } else if (size <= 0xFFFF) {
        out.push_back(static_cast<u8>(mask_bit | 126U));
        out.push_back(static_cast<u8>(size >> 8));
        out.push_back(static_cast<u8>(size));
    } else {
        out.push_back(static_cast<u8>(mask_bit | 127U));
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<u8>(size >> shift));
        }
    }
    if (mask) {
        out.insert(out.end(), mask->begin(), mask->end());
        for (usize i = 0; i < payload.size(); ++i) {
            out.push_back(static_cast<u8>(payload[i] ^ (*mask)[i % 4]));
        }
    } else {
        out.insert(out.end(), payload.begin(), payload.end());
    }
    return out;
}

/// Encodes one text frame.
std::vector<u8> encode_text(std::string_view text, const std::optional<std::array<u8, 4>>& mask) {
    const auto* bytes = reinterpret_cast<const u8*>(text.data());
    return encode_frame(Opcode::text, std::span<const u8>(bytes, text.size()), true, mask);
}

/// Gives the payload of a close frame.
std::vector<u8> close_payload(u16 code, std::string_view reason) {
    std::vector<u8> out;
    out.push_back(static_cast<u8>(code >> 8));
    out.push_back(static_cast<u8>(code));
    out.insert(out.end(), reason.begin(), reason.end());
    return out;
}

/// Adds bytes from the stream.
void FrameReader::feed(std::span<const u8> bytes) {
    // Drop the bytes of the frames that next() gave.
    if (start_ > 0) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<ssize>(start_));
        start_ = 0;
    }
    buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
}

/// Gives the next complete frame.
Result<std::optional<Frame>> FrameReader::next() {
    const usize available = buffer_.size() - start_;
    const u8* p = buffer_.data() + start_;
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
    const bool control = (static_cast<u8>(opcode) & 0x08U) != 0;
    const bool masked = (p[1] & 0x80U) != 0;
    u64 size = p[1] & 0x7FU;
    usize header = 2;
    if (size == 126) {
        if (available < 4) {
            return std::optional<Frame>{};
        }
        size = (u64{p[2]} << 8) | p[3];
        header = 4;
    } else if (size == 127) {
        if (available < 10) {
            return std::optional<Frame>{};
        }
        size = 0;
        for (usize i = 0; i < 8; ++i) {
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
    const usize mask_size = masked ? 4 : 0;
    const usize total = header + mask_size + static_cast<usize>(size);
    if (available < total) {
        return std::optional<Frame>{};
    }
    Frame frame;
    frame.fin = fin;
    frame.opcode = opcode;
    const u8* data = p + header + mask_size;
    frame.payload.assign(data, data + size);
    if (masked) {
        const u8* key = p + header;
        for (usize i = 0; i < frame.payload.size(); ++i) {
            frame.payload[i] = static_cast<u8>(frame.payload[i] ^ key[i % 4]);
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

}  // namespace dc::net::detail
