// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/subchannel.hpp>

#include <deckcast/disc_jobs/accuraterip_db.hpp>
#include <deckcast/disc_jobs/disc.hpp>

namespace dc::disc_jobs {
namespace {

/// Makes a TOC with audio tracks at the starts and a lead-out.
cd::Toc make_toc(const std::vector<s32>& starts, s32 leadout) {
    cd::Toc toc;
    int number = 1;
    for (const auto lba : starts) {
        cd::TocTrack t;
        t.number = number++;
        t.lba = lba;
        toc.tracks.push_back(t);
    }
    toc.leadout = leadout;
    return toc;
}

/// A Q source for a disc whose track 2 has a pregap of 120 sectors and an ISRC.
cd::QSubchannel q_at(const cd::Toc& toc, s32 lba) {
    cd::QSubchannel q;
    q.kind = cd::QKind::position;
    q.crc_ok = true;
    q.absolute = lba;
    q.track = 1;
    q.index = 1;
    for (const auto& t : toc.tracks) {
        if (lba >= t.lba) {
            q.track = t.number;
        }
    }
    if (q.track == 1 && lba >= toc.tracks[1].lba - 120) {
        q.track = 2;
        q.index = 0;
    }
    return q;
}

/// Checks the MusicBrainz TOC: the audio tracks with 150 added.
TEST(Disc, MusicBrainzTocAddsTheLeadIn) {
    const auto toc = make_toc({0, 15000, 30000}, 45000);
    const auto mb = to_disc_toc(toc);
    EXPECT_EQ(mb.first_track, 1);
    EXPECT_EQ(mb.offsets, (std::vector<s32>{150, 15150, 30150}));
    EXPECT_EQ(mb.leadout, 45150);
}

/// Checks the disc IDs and the pregaps from a Q scan.
TEST(Disc, IdentifyFindsPregaps) {
    const auto toc = make_toc({0, 15000, 30000}, 45000);
    auto info = identify_disc(toc, [&](s32 lba) -> Result<cd::QSubchannel> { return q_at(toc, lba); }, std::nullopt);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_TRUE(info.value().gaps_scanned);
    ASSERT_EQ(info.value().pregaps.size(), 3U);
    EXPECT_EQ(info.value().pregaps[1], 120);
    EXPECT_EQ(info.value().pregaps[2], 0);
    EXPECT_EQ(info.value().musicbrainz_id.size(), 28U);
    EXPECT_EQ(info.value().accuraterip.track_count, 3);
    EXPECT_EQ(info.value().freedb_id, cd::freedb_disc_id(toc));
    EXPECT_EQ(info.value().first_audio_track(), 1);
    EXPECT_EQ(info.value().audio_track_count(), 3);
}

/// Checks that a failed scan keeps the disc, with pregaps of 0 and a note.
TEST(Disc, FailedScanIsNotFatal) {
    const auto toc = make_toc({0, 15000}, 30000);
    auto info = identify_disc(
        toc, [](s32) -> Result<cd::QSubchannel> { return fail(ErrorCode::io, "medium error"); }, std::nullopt);
    ASSERT_TRUE(info.ok());
    EXPECT_FALSE(info.value().gaps_scanned);
    EXPECT_NE(info.value().scan_note.find("medium error"), std::string::npos);
    EXPECT_EQ(info.value().pregaps, (std::vector<s32>{0, 0}));
}

/// Checks that a disc with no audio gives a disc for an image rip, with no scan.
TEST(Disc, NoAudioNeedsAnImage) {
    auto toc = make_toc({0}, 30000);
    toc.tracks[0].audio = false;
    auto info = identify_disc(toc, {}, std::nullopt);
    ASSERT_TRUE(info.ok());
    EXPECT_TRUE(info.value().needs_image());
    EXPECT_EQ(info.value().audio_track_count(), 0);
    EXPECT_EQ(info.value().kind(), "Data CD");
    EXPECT_FALSE(info.value().gaps_scanned);
}

/// Checks the kind of each disc.
TEST(Disc, NamesTheKind) {
    auto toc = make_toc({0, 15000}, 30000);
    DiscInfo info;
    info.toc = toc;
    EXPECT_EQ(info.kind(), "Audio CD");
    EXPECT_FALSE(info.needs_image());
    info.cdg = CdgFormat{};
    EXPECT_EQ(info.kind(), "CD+G");
    info.toc.disc_type = cd::DiscType::cd_i;
    EXPECT_EQ(info.kind(), "CD-i");
    EXPECT_TRUE(info.needs_image());
    info.cdg.reset();
    info.toc.disc_type = cd::DiscType::cd_da_or_rom;
    info.toc.tracks[0].audio = false;
    EXPECT_EQ(info.kind(), "Mixed-mode CD");
}

/// An HTTP client that gives one prepared response.
class FakeHttp final : public net::HttpClient {
public:
    /// Gives the prepared response and keeps the URL.
    Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        url = request.url;
        return response;
    }
    net::HttpResponse response;
    std::string url;
};

/// Puts a 32-bit value in little-endian order.
void put32(std::string& out, u32 v) {
    for (int i = 0; i < 4; ++i) {
        out += static_cast<char>((v >> (8 * i)) & 0xFF);
    }
}

/// Checks a found disc, a disc that is not in the database and a server error.
TEST(AccurateRipDb, FoundMissingAndError) {
    const auto toc = make_toc({0, 15000}, 30000);
    const auto id = cd::accuraterip_disc_id(toc).value();
    FakeHttp http;
    http.response.status = 200;
    http.response.body += static_cast<char>(2);
    put32(http.response.body, id.id1);
    put32(http.response.body, id.id2);
    put32(http.response.body, id.freedb);
    for (int t = 0; t < 2; ++t) {
        http.response.body += static_cast<char>(5);
        put32(http.response.body, 0x1000U + static_cast<u32>(t));
        put32(http.response.body, 0);
    }
    auto found = fetch_accuraterip(http, id);
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_TRUE(found.value().found);
    EXPECT_EQ(http.url, id.url());
    EXPECT_TRUE(cd::match_accuraterip(found.value().entries, id, 1, 0x1001U, 0).accurate());

    http.response.status = 404;
    http.response.body.clear();
    auto missing = fetch_accuraterip(http, id);
    ASSERT_TRUE(missing.ok());
    EXPECT_FALSE(missing.value().found);

    http.response.status = 500;
    EXPECT_EQ(fetch_accuraterip(http, id).error().code, ErrorCode::io);
}

}  // namespace
}  // namespace dc::disc_jobs
