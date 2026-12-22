// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/program_stream.hpp>

#include <gtest/gtest.h>

#include <numeric>
#include <vector>

namespace {

using dc::u8;
using dc::usize;
using dc::dvd::Pack;

/// Gives the 16-bit big-endian number at p.
usize get16(const u8* p) {
    return static_cast<usize>((p[0] << 8) | p[1]);
}

/// Checks that each pack is whole: the PES packet and the padding packet end at the end of the pack.
void expect_whole(const Pack& pack) {
    ASSERT_EQ(pack[17], 0xbd);
    const usize pes_end = dc::dvd::kPackHeaderBytes + 6 + get16(pack.data() + 18);
    if (pes_end == pack.size()) {
        return;
    }
    ASSERT_LE(pes_end + 6, pack.size());
    EXPECT_EQ(pack[pes_end + 3], 0xbe);
    EXPECT_EQ(pes_end + 6 + get16(pack.data() + pes_end + 4), pack.size());
}

/// The pack header has the start code, the SCR with its marker bits and the mux rate.
TEST(ProgramStream, PackHeader) {
    Pack pack{};
    dc::dvd::put_pack_header(pack.data(), 0, 25200);
    const std::vector<u8> want{0x00, 0x00, 0x01, 0xba, 0x44, 0x00, 0x04, 0x00, 0x04, 0x01, 0x01, 0x89, 0xc3, 0xf8};
    EXPECT_EQ(std::vector<u8>(pack.begin(), pack.begin() + 14), want);
    dc::dvd::put_pack_header(pack.data(), 0x1ffffffffLL, 0);
    EXPECT_EQ(pack[4], 0x7f);
    EXPECT_EQ(pack[5], 0xff);
    EXPECT_EQ(pack[8], 0xfc);
}

/// A payload fills the packs in order after the sub-stream header, with the PTS in the first pack only.
TEST(ProgramStream, SplitsAPayload) {
    std::vector<u8> payload(5000);
    std::iota(payload.begin(), payload.end(), u8{0});
    dc::dvd::PrivatePackOptions options;
    options.substream_header = {0xa0, 1, 2, 3};
    options.pts = 90000;
    options.scr = 1000;
    options.mux_rate = 25200;
    const auto packs = dc::dvd::private_stream_packs(payload, options);
    const usize first = dc::dvd::private_pack_room(4, true);
    const usize next = dc::dvd::private_pack_room(4, false);
    ASSERT_EQ(packs.size(), 3U);
    EXPECT_EQ(first, 2048U - 14 - 14 - 4);
    std::vector<u8> back;
    for (usize i = 0; i < packs.size(); ++i) {
        expect_whole(packs[i]);
        const usize header = 9 + packs[i][22];
        EXPECT_EQ(packs[i][21], i == 0 ? 0x80 : 0x00) << "PTS flag";
        const usize at = 14 + header;
        EXPECT_EQ(packs[i][at], 0xa0);
        const usize take = std::min(i == 0 ? first : next, payload.size() - back.size());
        back.insert(back.end(), packs[i].begin() + static_cast<std::ptrdiff_t>(at + 4),
                    packs[i].begin() + static_cast<std::ptrdiff_t>(at + 4 + take));
    }
    EXPECT_EQ(back, payload);
}

/// A pack with 1 to 5 bytes left gets stuffing bytes in the PES header; 6 or more get a padding packet.
TEST(ProgramStream, StuffsOrPads) {
    dc::dvd::PrivatePackOptions options;
    options.substream_header = {0x20};
    const usize room = dc::dvd::private_pack_room(1, false);
    for (const usize left : {usize{0}, usize{1}, usize{5}, usize{6}, usize{100}}) {
        const std::vector<u8> payload(room - left, 0x55);
        const auto packs = dc::dvd::private_stream_packs(payload, options);
        ASSERT_EQ(packs.size(), 1U);
        expect_whole(packs[0]);
        EXPECT_EQ(packs[0][22], left < 6 ? left : 0U) << left;
    }
    EXPECT_EQ(dc::dvd::private_stream_packs({}, options).size(), 1U);
}

}  // namespace
