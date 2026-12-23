// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "synthetic_mpeg.hpp"

#include <deckcast/vcd/mpeg_stream.hpp>
#include <deckcast/vcd/still_stream.hpp>

#include <gtest/gtest.h>

namespace dc::vcd {
namespace {

using synthetic::StreamOptions;
using synthetic::TempFolder;

/// Gives an elementary stream of one picture with a size in bytes.
std::vector<u8> picture(StillSize size, bool mpeg2, usize bytes) {
    StreamOptions options;
    options.width = size.width;
    options.height = size.height;
    options.mpeg2 = mpeg2;
    options.rate_code = 3;
    auto out = synthetic::picture_headers(options, 0);
    out.resize(bytes - 4, 0x5A);
    synthetic::put(out, {0, 0, 1, 0xB7});
    return out;
}

/// The stream of each kind of still reads back with the facts that the disc needs.
TEST(StillStream, ReadsBack) {
    const TempFolder folder("dc_vcd_still_stream");
    for (const DiscKind kind : {DiscKind::video_cd, DiscKind::super_video_cd}) {
        const bool mpeg2 = kind == DiscKind::super_video_cd;
        const auto low = picture(still_size(kind, VideoSystem::pal, false), mpeg2, 20000);
        const auto high = picture(still_size(kind, VideoSystem::pal, true), mpeg2, 100000);
        for (const bool both : {false, true}) {
            auto stream = make_still_stream(kind, low, both ? std::span<const u8>(high) : std::span<const u8>());
            ASSERT_TRUE(stream.ok()) << stream.error().message;
            auto file = PackFile::open(folder.file("still.mpg", stream.value()));
            ASSERT_TRUE(file.ok()) << file.error().message;
            const StreamFacts& facts = file.value().facts();
            EXPECT_EQ(facts.mpeg2, mpeg2);
            EXPECT_EQ(facts.picture, both ? PictureKind::still_high : PictureKind::still);
            EXPECT_EQ(facts.width, both ? 704U : (mpeg2 ? 480U : 352U));
            EXPECT_EQ(facts.pictures, 1U);
            EXPECT_EQ(file.value().packs(), both ? 9U + 44U : 9U);
            EXPECT_EQ(file.value().kind(0), PackKind::still);
            EXPECT_EQ(file.value().kind(file.value().packs() - 1), both ? PackKind::still_high : PackKind::still);
            EXPECT_TRUE(check_stream(facts, kind, StreamUse::segment).empty());
        }
    }
}

/// Bytes that are not a video stream, and pictures that are too large, give an error.
TEST(StillStream, BadPictures) {
    EXPECT_FALSE(make_still_stream(DiscKind::video_cd, std::vector<u8>(100, 1)).ok());
    const auto large = picture({352, 240}, false, kStillBytes + 1);
    EXPECT_FALSE(make_still_stream(DiscKind::video_cd, large).ok());
    const auto good = picture({352, 240}, false, 1000);
    EXPECT_FALSE(make_still_stream(DiscKind::video_cd, good, std::vector<u8>(100, 1)).ok());
}

}  // namespace
}  // namespace dc::vcd
