// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include "deckcast/cd/ctdb.hpp"

#include <random>

namespace dc::cd {
namespace {

/// The answer of the CTDB server for the six-track example disc of the MusicBrainz documentation.
constexpr const char* kAnswer =
    R"(<ctdb xmlns="http://db.cuetools.net/ns/mmd-1.0#" xmlns:ext="http://db.cuetools.net/ns/ext-1.0#">
 <entry confidence="1" crc32="b5c5fa8d" hasparity="http://p.cuetools.net/2939607" id="2939607" npar="8" stride="5880" syndrome="nfsnd6O58mHhWGIV4e34Hw==" toc="0:15213:32164:46442:63264:80339:95312" trackcrcs="3298fe20 3dc1e331 1b4e5c2f c53aed1d 42680a2c f3d1d397" />
 <metadata />
</ctdb>)";

/// Makes a TOC with tracks at the starts and a lead-out.
Toc make_toc(const std::vector<std::int32_t>& starts, std::int32_t leadout) {
    Toc toc;
    int number = 1;
    for (const auto lba : starts) {
        TocTrack t;
        t.number = number++;
        t.lba = lba;
        toc.tracks.push_back(t);
    }
    toc.leadout = leadout;
    return toc;
}

/// Calculates the CRC-32 of the bytes of samples first to end, the slow way.
std::uint32_t slow_crc(const std::vector<std::uint8_t>& audio, std::int64_t first, std::int64_t end) {
    Crc32 crc;
    crc.update(std::span<const std::uint8_t>(audio).subspan(static_cast<std::size_t>(first * 4),
                                                            static_cast<std::size_t>((end - first) * 4)));
    return crc.value();
}

/// Checks the TOC text: LBA values, "-" before data tracks, and the lead-out.
TEST(Ctdb, WritesTheToc) {
    auto toc = make_toc({0, 15213, 32164}, 46442);
    EXPECT_EQ(ctdb_toc(toc), "0:15213:32164:46442");
    toc.tracks[2].audio = false;
    EXPECT_EQ(ctdb_toc(toc), "0:15213:-32164:46442");
    EXPECT_EQ(ctdb_lookup_url(toc),
              "https://db.cue.tools/lookup2.php?version=3&ctdb=1&fuzzy=1&metadata=none&toc=0:15213:-32164:46442");
}

/// Checks the reading of an answer, and of text that is not an answer.
TEST(Ctdb, ReadsTheAnswer) {
    auto data = parse_ctdb_response(kAnswer);
    ASSERT_TRUE(data.ok());
    ASSERT_TRUE(data.value().found);
    ASSERT_EQ(data.value().entries.size(), 1U);
    const auto& e = data.value().entries[0];
    EXPECT_EQ(e.id, 2939607);
    EXPECT_EQ(e.confidence, 1);
    EXPECT_EQ(e.crc32, 0xB5C5FA8DU);
    EXPECT_TRUE(e.has_parity);
    EXPECT_EQ(e.toc, "0:15213:32164:46442:63264:80339:95312");
    ASSERT_EQ(e.track_crcs.size(), 6U);
    EXPECT_EQ(e.track_crcs[0], 0x3298FE20U);
    EXPECT_EQ(e.track_crcs[5], 0xF3D1D397U);

    auto empty = parse_ctdb_response(R"(<ctdb xmlns="x"><entry confidence="2" /></ctdb>)");
    ASSERT_TRUE(empty.ok());
    EXPECT_FALSE(empty.value().found);
    auto bad_crcs = parse_ctdb_response(R"(<ctdb><entry toc="0:1" id="1" trackcrcs="12 zz"/></ctdb>)");
    ASSERT_TRUE(bad_crcs.ok());
    EXPECT_TRUE(bad_crcs.value().entries[0].track_crcs.empty());
    EXPECT_EQ(parse_ctdb_response("Not Found").error().code, ErrorCode::parse);
}

/// Checks the checksums at each shift against a slow CRC of the window of each track.
TEST(Ctdb, ChecksumsMatchTheSlowWay) {
    const auto toc = make_toc({0, 400, 900}, 1513);
    const std::int64_t samples = 1513LL * 588;
    std::vector<std::uint8_t> audio(static_cast<std::size_t>(samples * 4));
    std::mt19937 random(7);
    for (auto& b : audio) {
        b = static_cast<std::uint8_t>(random());
    }
    CtdbAccumulator acc(toc);
    std::size_t at = 0;
    for (std::size_t step = 1; at < audio.size(); step = step * 3 + 5) {
        const std::size_t n = std::min(step % 50000 + 1, audio.size() - at);
        EXPECT_FALSE(acc.complete());
        acc.add(std::span<const std::uint8_t>(audio).subspan(at, n));
        at += n;
    }
    ASSERT_TRUE(acc.complete());
    const std::int64_t r = samples % ctdb_window_samples;
    for (const std::int32_t shift : {-5880, -1, 0, 7, 5880}) {
        const auto crcs = acc.track_crcs(shift);
        ASSERT_EQ(crcs.size(), 3U);
        EXPECT_EQ(crcs[0], slow_crc(audio, 5880 + shift, 400 * 588 + shift)) << shift;
        EXPECT_EQ(crcs[1], slow_crc(audio, 400 * 588 + shift, 900 * 588 + shift)) << shift;
        EXPECT_EQ(crcs[2], slow_crc(audio, 900 * 588 + shift, samples - 5880 - r + shift)) << shift;
    }

    // An entry that matches with no shift, and a second pressing whose audio is 13 samples later.
    CtdbData data;
    data.found = true;
    CtdbEntry same;
    same.toc = "x";
    same.confidence = 5;
    same.track_crcs = acc.track_crcs(0);
    CtdbEntry other;
    other.toc = "x";
    other.confidence = 9;
    other.track_crcs = acc.track_crcs(13);
    other.track_crcs[0] = 0;  // No match for track 1.
    data.entries = {same, other};
    const auto m = acc.match(data);
    ASSERT_EQ(m.size(), 3U);
    EXPECT_TRUE(m[0].accurate());
    EXPECT_EQ(m[0].confidence, 5);
    EXPECT_EQ(m[0].shift, 0);
    EXPECT_EQ(m[0].total, 14);
    data.entries = {other};
    const auto shifted = acc.match(data);
    EXPECT_FALSE(shifted[0].accurate());
    EXPECT_EQ(shifted[1].confidence, 9);
    EXPECT_EQ(shifted[1].shift, 13);
    EXPECT_EQ(shifted[2].crc, acc.track_crcs(0)[2]);
}

/// Checks that a track under 20 sectors is not checked.
TEST(Ctdb, ShortTrackIsNotChecked) {
    const auto toc = make_toc({0, 400, 410}, 1000);
    CtdbAccumulator acc(toc);
    std::vector<std::uint8_t> audio(1000U * 2352U, 1);
    acc.add(audio);
    acc.add(audio);  // Bytes after the end are ignored.
    ASSERT_TRUE(acc.complete());
    const auto m = acc.match({});
    ASSERT_EQ(m.size(), 3U);
    EXPECT_TRUE(m[0].checked);
    EXPECT_FALSE(m[1].checked);
    EXPECT_EQ(acc.track_crcs()[1], 0U);
}

}  // namespace
}  // namespace dc::cd
