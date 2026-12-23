// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the parity of CD+G packs.

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/cdg.hpp>

#include <span>
#include <vector>

namespace dc::formats {
namespace {

/// Checks that the parity makes a good pack, and that one changed symbol makes it bad.
TEST(CdgPack, ParityFindsAChangedSymbol) {
    std::vector<u8> pack(cdg_pack_bytes, 0);
    pack[0] = cdg_command;
    pack[1] = 38;
    for (usize i = 4; i < 20; ++i) {
        pack[i] = static_cast<u8>(i * 5 % 64);
    }
    EXPECT_FALSE(cdg_parity_ok(pack));
    cdg_add_parity(pack);
    EXPECT_TRUE(cdg_parity_ok(pack));
    EXPECT_TRUE(is_cdg_pack(pack));
    for (usize i = 0; i < cdg_pack_bytes; ++i) {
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

/// Checks that bits 7 and 6 of the symbols do not change if a pack is a graphics pack.
TEST(CdgPack, CommandUsesTheLowSixBits) {
    EXPECT_TRUE(is_cdg_pack(std::vector<u8>{0xC9}));
    EXPECT_FALSE(is_cdg_pack(std::vector<u8>{0x0A}));
    EXPECT_FALSE(is_cdg_pack({}));
}

}  // namespace
}  // namespace dc::formats
