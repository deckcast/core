// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/subchannel.hpp>

#include <array>

namespace dc::cd {

namespace {

/// Reads a BCD byte. Gives -1 when a digit is larger than 9.
int bcd(std::uint8_t value) noexcept {
    const int high = value >> 4U;
    const int low = value & 0x0F;
    return high > 9 || low > 9 ? -1 : high * 10 + low;
}

/// Gives a number of bits at a position in the 72 data bits (bytes 1 to 9), counted from the most
/// significant bit of byte 1.
unsigned bits(std::span<const std::uint8_t, 12> q, unsigned first, unsigned count) noexcept {
    unsigned value = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned bit = first + i;
        const unsigned byte = 1 + bit / 8;
        value = (value << 1U) | ((unsigned{q[byte]} >> (7U - bit % 8U)) & 1U);
    }
    return value;
}

/// Converts three BCD bytes of minutes, seconds and frames to frames. Gives -1 for bad BCD.
std::int32_t msf_frames(std::uint8_t m, std::uint8_t s, std::uint8_t f) noexcept {
    const int minutes = bcd(m);
    const int seconds = bcd(s);
    const int frames = bcd(f);
    if (minutes < 0 || seconds < 0 || frames < 0 || seconds > 59 || frames > 74) {
        return -1;
    }
    return (minutes * 60 + seconds) * 75 + frames;
}

}  // namespace

/// Decodes the 12 bytes of the Q sub-channel.
QSubchannel decode_q(std::span<const std::uint8_t, 12> q) {
    QSubchannel out;
    out.control = q[0] >> 4U;
    const unsigned adr = q[0] & 0x0FU;
    const auto stored = static_cast<std::uint16_t>(~((unsigned{q[10]} << 8U) | q[11]));
    out.crc_ok = crc16_ccitt(q.first(10)) == stored;
    out.kind = adr == 1 ? QKind::position : adr == 2 ? QKind::catalog : adr == 3 ? QKind::isrc : QKind::other;
    if (!out.crc_ok) {
        return out;
    }
    if (out.kind == QKind::position) {
        const int track = q[1] == 0xAA ? 0xAA : bcd(q[1]);
        const int index = bcd(q[2]);
        const std::int32_t relative = msf_frames(q[3], q[4], q[5]);
        const std::int32_t absolute = msf_frames(q[7], q[8], q[9]);
        if (track >= 0 && index >= 0 && relative >= 0 && absolute >= 0) {
            out.track = track;
            out.index = index;
            out.relative = relative;
            out.absolute = absolute - 150;
        }
    } else if (out.kind == QKind::catalog) {
        std::string digits;
        for (unsigned i = 0; i < 13; ++i) {
            const unsigned d = bits(q, i * 4, 4);
            if (d > 9) {
                return out;
            }
            digits += static_cast<char>('0' + d);
        }
        out.catalog = digits;
    } else if (out.kind == QKind::isrc) {
        // Five 6-bit characters (country and owner), two zero bits, then seven BCD digits (year and serial).
        std::string code;
        for (unsigned i = 0; i < 5; ++i) {
            const unsigned c = bits(q, i * 6, 6);
            if (c <= 9) {
                code += static_cast<char>('0' + c);
            } else if (c >= 17 && c <= 42) {
                code += static_cast<char>('A' + (c - 17));
            } else {
                return out;
            }
        }
        for (unsigned i = 0; i < 7; ++i) {
            const unsigned d = bits(q, 32 + i * 4, 4);
            if (d > 9) {
                return out;
            }
            code += static_cast<char>('0' + d);
        }
        out.isrc = code;
    }
    return out;
}

/// Takes the Q sub-channel out of raw P to W data.
std::array<std::uint8_t, 12> q_from_raw(std::span<const std::uint8_t, 96> raw) noexcept {
    std::array<std::uint8_t, 12> q{};
    for (std::size_t i = 0; i < 96; ++i) {
        if ((raw[i] & 0x40U) != 0) {
            q[i / 8] = static_cast<std::uint8_t>(q[i / 8] | (0x80U >> (i % 8)));
        }
    }
    return q;
}

}  // namespace dc::cd
