// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of CD+G: the pack parity, the channel form, the interleave of each layout and its detection.

#include <gtest/gtest.h>

#include <deckcast/cd/cdg.hpp>

#include <cstdint>
#include <random>
#include <vector>

namespace dc::cd {
namespace {

/// Makes the packs of a number of sectors: CD+G packs (command 9, random instructions and data)
/// with good parity, and an empty pack (all 0) in each tenth place, as on real discs.
std::vector<std::uint8_t> cdg_packs(std::size_t sectors, unsigned seed = 7) {
    std::mt19937 rng(seed);
    std::vector<std::uint8_t> packs(sectors * subchannel_sector_bytes, 0);
    for (std::size_t p = 0; p < sectors * 4; ++p) {
        if (p % 10 == 9) {
            continue;
        }
        auto pack = std::span(packs).subspan(p * cdg_pack_bytes, cdg_pack_bytes);
        pack[0] = cdg_command;
        for (std::size_t i = 1; i < cdg_pack_bytes; ++i) {
            pack[i] = static_cast<std::uint8_t>(rng() & 0x3FU);
        }
        cdg_add_parity(pack);
    }
    return packs;
}

/// Checks that the parity makes a good pack, and that one changed symbol makes it bad.
TEST(Cdg, ParityFindsAChangedSymbol) {
    std::vector<std::uint8_t> pack(cdg_pack_bytes, 0);
    pack[0] = cdg_command;
    pack[1] = 38;
    for (std::size_t i = 4; i < 20; ++i) {
        pack[i] = static_cast<std::uint8_t>(i * 5 % 64);
    }
    EXPECT_FALSE(cdg_parity_ok(pack));
    cdg_add_parity(pack);
    EXPECT_TRUE(cdg_parity_ok(pack));
    EXPECT_TRUE(is_cdg_pack(pack));
    for (std::size_t i = 0; i < cdg_pack_bytes; ++i) {
        auto bad = pack;
        bad[i] ^= 0x01;
        EXPECT_FALSE(cdg_parity_ok(bad)) << "symbol " << i;
    }
    // Bits 7 and 6 (the P and Q channels) do not count.
    auto pq = pack;
    pq[5] |= 0xC0;
    EXPECT_TRUE(cdg_parity_ok(pq));
    EXPECT_FALSE(cdg_parity_ok(std::span(pack).first(10)));
}

/// Checks that the channel form and the symbol form give each other back.
TEST(Cdg, ChannelFormRoundTrips) {
    std::vector<std::uint8_t> symbols(subchannel_sector_bytes);
    for (std::size_t k = 0; k < symbols.size(); ++k) {
        symbols[k] = static_cast<std::uint8_t>(k * 37 + 11);
    }
    std::vector<std::uint8_t> channels(subchannel_sector_bytes);
    symbols_to_channels(symbols, channels);
    // Symbol 0 has P in bit 7: that is bit 7 of the first byte of channel P.
    EXPECT_EQ(channels[0] >> 7U, symbols[0] >> 7U);
    std::vector<std::uint8_t> back(subchannel_sector_bytes);
    channels_to_symbols(channels, back);
    EXPECT_EQ(back, symbols);
}

/// Checks that each layout gives the packs back, except the last packs whose delayed symbols are
/// after the end, and that the decoder gives 4 packs for each sector.
TEST(Cdg, EachLayoutDecodes) {
    const std::size_t sectors = 50;
    const auto packs = cdg_packs(sectors);
    for (const RwLayout layout : all_rw_layouts) {
        SCOPED_TRACE(to_string(layout));
        const auto raw = encode_rw(packs, layout);
        ASSERT_EQ(raw.size(), packs.size());
        const auto back = decode_rw(raw, layout);
        ASSERT_EQ(back.size(), packs.size());
        const std::size_t keep = (sectors * 4 - rw_interleave_delay) * cdg_pack_bytes;
        EXPECT_TRUE(std::equal(packs.begin(), packs.begin() + static_cast<std::ptrdiff_t>(keep), back.begin()));
    }
}

/// Checks that the decoder gives the same packs when the sectors come one at a time.
TEST(Cdg, StreamingMatchesTheWholeDecode) {
    const auto raw = encode_rw(cdg_packs(20), RwLayout::swap_delay);
    RwDecoder decoder(RwLayout::swap_delay);
    std::vector<std::uint8_t> out;
    for (std::size_t s = 0; s < 20; ++s) {
        decoder.push(std::span(raw).subspan(s * subchannel_sector_bytes, subchannel_sector_bytes), out);
        // The packs whose delayed symbols have come are out: all but the last 7.
        const std::size_t ready = (s + 1) * 4 > rw_interleave_delay ? (s + 1) * 4 - rw_interleave_delay : 0;
        EXPECT_EQ(out.size(), ready * cdg_pack_bytes);
    }
    decoder.finish(out);
    EXPECT_EQ(out, decode_rw(raw, RwLayout::swap_delay));
}

/// Checks that the detection finds the layout of the data, and nothing in data that is not CD+G.
TEST(Cdg, DetectsTheLayout) {
    const auto packs = cdg_packs(40);
    for (const RwLayout layout : all_rw_layouts) {
        SCOPED_TRACE(to_string(layout));
        const auto found = detect_rw_layout(encode_rw(packs, layout));
        ASSERT_TRUE(found.has_value());
        EXPECT_EQ(found->layout, layout);
        EXPECT_GT(found->cdg_packs, 100U);
        EXPECT_EQ(found->packs, 160U);
    }
    std::mt19937 rng(3);
    std::vector<std::uint8_t> noise(40 * subchannel_sector_bytes);
    for (auto& b : noise) {
        b = static_cast<std::uint8_t>(rng());
    }
    EXPECT_FALSE(detect_rw_layout(noise).has_value());
    EXPECT_FALSE(detect_rw_layout(std::vector<std::uint8_t>(40 * subchannel_sector_bytes, 0)).has_value());
}

}  // namespace
}  // namespace dc::cd
