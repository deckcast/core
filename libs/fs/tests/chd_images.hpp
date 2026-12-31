// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A writer of small CHD files for the tests, from the clean-room note.

#include "bit_writer.hpp"

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/hash.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// What a test puts in a CHD file.
struct ChdContents {
    std::vector<u8> bytes;                                        ///< The image. The size is a multiple of hunk_bytes.
    u32 hunk_bytes{4096};                                         ///< The bytes of a hunk.
    u32 unit_bytes{2048};                                         ///< The bytes of a sector or a frame.
    std::string codec;                                            ///< The tag of the codec, or empty for none.
    std::function<std::vector<u8>(const std::vector<u8>&)> pack;  ///< Compresses a hunk.
    std::vector<std::pair<std::string, std::string>> metadata;    ///< The tags and texts.
};

/// Makes a CHD file of version 5. A hunk that is the same as an earlier hunk refers to it.
inline std::vector<u8> make_chd(const ChdContents& in) {
    std::vector<u8> out(124);
    const bool packed = !in.codec.empty();
    std::copy_n("MComprHD", 8, out.begin());
    endian::put_be32(&out[8], 124);
    endian::put_be32(&out[12], 5);
    std::copy(in.codec.begin(), in.codec.end(), out.begin() + 16);
    endian::put_be64(&out[32], in.bytes.size());
    endian::put_be32(&out[56], in.hunk_bytes);
    endian::put_be32(&out[60], in.unit_bytes);

    usize link = 48;
    for (const auto& [name, text] : in.metadata) {
        endian::put_be64(&out[link], out.size());
        const usize at = out.size();
        out.resize(at + 16);
        std::copy(name.begin(), name.end(), out.begin() + static_cast<std::ptrdiff_t>(at));
        endian::put_be32(&out[at + 4], static_cast<u32>(text.size() + 1));
        out.insert(out.end(), text.begin(), text.end());
        out.push_back(0);
        link = at + 8;
    }

    // All 16 kinds have codes of 4 bits, so the code of a kind is its number.
    BitWriter kinds;
    BitWriter facts;
    for (int i = 0; i < 16; ++i) {
        kinds.bits(4, 4);
    }
    out.resize((out.size() / in.hunk_bytes + 1) * in.hunk_bytes);
    const usize first = out.size();
    std::vector<u32> places;
    std::vector<std::vector<u8>> hunks;
    for (usize at = 0; at < in.bytes.size(); at += in.hunk_bytes) {
        const std::vector<u8> hunk(in.bytes.begin() + static_cast<std::ptrdiff_t>(at),
                                   in.bytes.begin() + static_cast<std::ptrdiff_t>(at + in.hunk_bytes));
        const auto same = std::find(hunks.begin(), hunks.end(), hunk);
        const auto number = static_cast<u64>(same - hunks.begin());
        hunks.push_back(hunk);
        if (packed && number + 1 < hunks.size()) {
            kinds.bits(5, 4);
            facts.bits(number, 16);
            continue;
        }
        const auto stored = packed ? in.pack(hunk) : hunk;
        places.push_back(static_cast<u32>(out.size() / in.hunk_bytes));
        const bool plain = stored.size() >= hunk.size();
        kinds.bits(plain ? 4 : 0, 4);
        if (!plain) {
            facts.bits(stored.size(), 24);
        }
        facts.bits(crc16_ccitt(hunk, 0xFFFF), 16);
        const auto& bytes = plain ? hunk : stored;
        out.insert(out.end(), bytes.begin(), bytes.end());
    }
    endian::put_be64(&out[40], out.size());
    if (!packed) {
        for (const u32 place : places) {
            endian::append_be(out, place, 4);
        }
        return out;
    }
    // The bits of the facts follow the kinds without a gap.
    const usize kind_bits = 16 * 4 + hunks.size() * 4;
    BitWriter map;
    for (usize i = 0; i < kind_bits; ++i) {
        map.bits(kinds.bytes()[i / 8] >> (7 - i % 8) & 1U, 1);
    }
    for (const u8 byte : facts.bytes()) {
        map.bits(byte, 8);
    }
    std::vector<u8> head(16);
    endian::put_be32(head.data(), static_cast<u32>(map.bytes().size()));
    endian::put_be64(&head[2], first);
    endian::put_be32(head.data(), static_cast<u32>(map.bytes().size()));
    head[12] = 24;
    head[13] = 16;
    out.insert(out.end(), head.begin(), head.end());
    out.insert(out.end(), map.bytes().begin(), map.bytes().end());
    return out;
}

}  // namespace dc::fs::test
