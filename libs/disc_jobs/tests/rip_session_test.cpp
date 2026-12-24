// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/tags/tags.hpp>

#include <atomic>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/disc_jobs/demo_disc.hpp>
#include <deckcast/disc_jobs/hdcd_scan.hpp>
#include <deckcast/disc_jobs/rip_session.hpp>
#include "emulated_disc.hpp"
#include "hdcd_audio.hpp"
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

using cd::test::EmulatedDisc;
using cd::test::EmulatedReader;

constexpr s64 kSector = 2352;

/// The disc of the tests: three tracks of 400, 500 and 400 sectors. Tracks 2 and 3 have pregaps of 75
/// and 150 sectors.
struct Fixture {
    EmulatedDisc disc{{0, 400, 900}, 1300};
    DiscInfo info;
    AlbumMetadata album;

    /// Identifies the disc and sets the pregaps and the album text.
    Fixture() {
        info = identify_disc(disc.toc, {}, std::nullopt).value();
        info.pregaps = {0, 75, 150};
        album = empty_album(1, 3);
        album.artist = "Ann";
        album.title = "Test Album";
        album.tracks[0].title = "One";
        album.tracks[1].title = "Two";
        album.tracks[2].title = "Three";
    }
};

/// Gives fast rip settings that write WAV files into a folder.
RipSettings wav_settings(const std::filesystem::path& dir) {
    RipSettings s;
    s.output_dir = dir;
    s.codec = std::nullopt;
    s.date = "2026-12-09 00:00:00 UTC";
    s.rip.max_reads = 4;
    s.encode_threads = 2;
    return s;
}

/// Gives the audio bytes of a WAV file, after its 44-byte header.
std::vector<u8> wav_audio(const std::filesystem::path& file) {
    auto bytes = test::read_file(file);
    if (bytes.size() < 44) {
        return {};
    }
    return {bytes.begin() + 44, bytes.end()};
}

/// Checks that each gap mode puts the sectors of its plan into each file, with the file CRC.
TEST(RipSession, GapModesWriteThePlannedSectors) {
    for (const GapMode mode : {GapMode::append_to_previous, GapMode::leave_out, GapMode::append_to_next}) {
        SCOPED_TRACE(to_string(mode));
        Fixture f;
        test::TestDir dir;
        EmulatedReader reader(f.disc, true);
        auto settings = wav_settings(dir.path());
        settings.gap_mode = mode;
        auto report = rip_album(reader, f.info, f.album, settings, std::nullopt);
        ASSERT_TRUE(report.ok()) << report.error().message;
        ASSERT_EQ(report.value().tracks.size(), 3U);
        EXPECT_TRUE(report.value().ok());
        const auto plan = plan_track_files(f.disc.toc, f.info.pregaps, mode);
        for (usize i = 0; i < 3; ++i) {
            const auto& t = report.value().tracks[i];
            EXPECT_EQ(t.plan.first, plan[i].first);
            EXPECT_EQ(t.output,
                      dir.path() / "Ann" / "Test Album" /
                          (std::string("0") + std::to_string(i + 1) + " " + f.album.tracks[i].title + ".wav"));
            const auto audio = wav_audio(t.output);
            const auto expected = f.disc.bytes(plan[i].first * kSector, plan[i].sectors() * kSector);
            ASSERT_EQ(audio.size(), expected.size());
            EXPECT_TRUE(audio == expected);
            cd::Crc32 crc;
            crc.update(expected);
            EXPECT_EQ(t.file_crc32, crc.value());
        }
        EXPECT_TRUE(std::filesystem::exists(report.value().cue));
        EXPECT_TRUE(std::filesystem::exists(report.value().log));
        EXPECT_EQ(report.value().cue.filename(), "Test Album.cue");
        EXPECT_NE(report.value().log_text.find(to_string(mode)), std::string::npos);
    }
}

/// Checks the read offset correction: the files hold the audio that many samples later.
TEST(RipSession, ReadOffsetIsCorrected) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, false);
    auto settings = wav_settings(dir.path());
    settings.rip.read_offset = 30;
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& last = report.value().tracks.back();
    const auto audio = wav_audio(last.output);
    // The disc gives zeros after the audio, as the rip gives silence there.
    const auto expected = f.disc.bytes(last.plan.first * kSector + 30 * 4, last.plan.sectors() * kSector);
    EXPECT_TRUE(audio == expected);
}

/// Checks the FLAC encode: the FLAC files exist and the WAV files are removed.
TEST(RipSession, EncodesFlacAndRemovesWav) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.codec = media::Codec::flac;
    std::atomic<int> encodes_done{0};
    RipEvents events;
    events.on_encode = [&](int, f64, bool done, const std::string& error) {
        if (done && error.empty()) {
            ++encodes_done;
        }
    };
    auto album = f.album;
    const std::string jpeg("\xFF\xD8\xFF\xE0 cover", 10);
    const auto* bytes = reinterpret_cast<const std::byte*>(jpeg.data());
    album.cover = CoverArt{"image/jpeg", {bytes, bytes + jpeg.size()}};
    auto report = rip_album(reader, f.info, album, settings, std::nullopt, events);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(encodes_done.load(), 3);
    // The cover is in each file and in the folder.
    EXPECT_TRUE(report.value().cover_error.empty()) << report.value().cover_error;
    EXPECT_EQ(report.value().cover.filename(), "cover.jpg");
    EXPECT_TRUE(std::filesystem::exists(report.value().cover));
    auto tags = tags::read_tags(report.value().tracks.front().output);
    ASSERT_TRUE(tags.ok());
    ASSERT_EQ(tags.value().pictures.size(), 1U);
    EXPECT_EQ(tags.value().pictures[0].type, tags::PictureType::front_cover);
    EXPECT_EQ(tags.value().pictures[0].data, album.cover->data);
    for (const auto& t : report.value().tracks) {
        EXPECT_TRUE(t.encoded) << t.encode_error;
        EXPECT_EQ(t.output.extension(), ".flac");
        EXPECT_GT(std::filesystem::file_size(t.output), 1000U);
        EXPECT_FALSE(std::filesystem::exists(t.wav));
    }
    const auto cue = test::read_file(report.value().cue);
    EXPECT_NE(std::string(cue.begin(), cue.end()).find("FILE \"01 One.flac\" WAVE"), std::string::npos);
}

/// Checks the AccurateRip result against a database made from a first rip.
TEST(RipSession, AccurateRipMatch) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    auto first = rip_album(reader, f.info, f.album, settings, std::nullopt);
    ASSERT_TRUE(first.ok());

    AccurateRipData data;
    data.found = true;
    cd::AccurateRipEntry entry;
    entry.id = f.info.accuraterip;
    for (const auto& t : first.value().tracks) {
        entry.tracks.push_back({7, t.rip.accuraterip_v2, 0});
    }
    entry.tracks[2].checksum ^= 1U;  // Track 3 does not match.
    data.entries.push_back(entry);

    settings.overwrite = true;
    settings.gap_mode = GapMode::leave_out;  // The gap mode does not change the result.
    auto second = rip_album(reader, f.info, f.album, settings, data);
    ASSERT_TRUE(second.ok()) << second.error().message;
    const auto& tracks = second.value().tracks;
    ASSERT_TRUE(tracks[0].accurate.has_value());
    EXPECT_TRUE(tracks[0].accurate->accurate());
    EXPECT_EQ(tracks[0].accurate->confidence_v2, 7);
    EXPECT_TRUE(tracks[1].accurate->accurate());
    EXPECT_FALSE(tracks[2].accurate->accurate());
    EXPECT_FALSE(second.value().ok());
}

/// Checks a rip of one track with append to next: its file starts in the track before it.
TEST(RipSession, OneTrackWithItsPregap) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.gap_mode = GapMode::append_to_next;
    settings.tracks = {2};
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().tracks.size(), 1U);
    const auto& t = report.value().tracks[0];
    EXPECT_EQ(t.number, 2);
    EXPECT_EQ(t.plan.first, 400 - 75);
    EXPECT_TRUE(wav_audio(t.output) == f.disc.bytes((400 - 75) * kSector, (900 - 150 - 325) * kSector));
    EXPECT_TRUE(report.value().cue.empty());
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "Ann" / "Test Album" / "01 One.wav"));
}

/// Checks that a sector that never reads the same is suspicious, and that the log names it.
TEST(RipSession, SuspiciousSector) {
    Fixture f;
    f.disc.faults[500].bad_reads = 1000;
    test::TestDir dir;
    EmulatedReader reader(f.disc, false);
    auto report = rip_album(reader, f.info, f.album, wav_settings(dir.path()), std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& tracks = report.value().tracks;
    EXPECT_TRUE(tracks[0].secure());
    EXPECT_FALSE(tracks[1].secure());
    EXPECT_EQ(tracks[1].rip.suspicious, std::vector<s32>{500});
    EXPECT_FALSE(report.value().ok());
}

/// Checks that a cancel stops the rip and leaves no file of the track that was ripping.
TEST(RipSession, CancelStops) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    std::atomic<bool> cancel{false};
    RipEvents events;
    events.on_rip_progress = [&](int track, f64 p) {
        if (track == 2 && p > 0.3) {
            cancel = true;
        }
    };
    auto report = rip_album(reader, f.info, f.album, wav_settings(dir.path()), std::nullopt, events, &cancel);
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::conflict);
    const auto folder = dir.path() / "Ann" / "Test Album";
    EXPECT_TRUE(std::filesystem::exists(folder / "01 One.wav"));
    EXPECT_FALSE(std::filesystem::exists(folder / "02 Two.wav"));
    EXPECT_FALSE(std::filesystem::exists(folder / "02 Two.wav.part"));
}

/// Checks that a file that exists stops the rip before it starts, unless overwrite is set.
TEST(RipSession, ExistingFileIsAConflict) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    std::filesystem::create_directories(dir.path() / "Ann" / "Test Album");
    { std::ofstream(dir.path() / "Ann" / "Test Album" / "03 Three.wav") << "x"; }
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt);
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::conflict);
    EXPECT_EQ(reader.commands, 0);
    settings.overwrite = true;
    EXPECT_TRUE(rip_album(reader, f.info, f.album, settings, std::nullopt).ok());
}

}  // namespace
}  // namespace dc::disc_jobs

namespace dc::disc_jobs {
namespace {

/// Checks that the demo disc rips securely to WAV files with the gaps of its plan.
TEST(DemoDisc, RipsSecurely) {
    test::TestDir dir;
    DemoDiscReader reader;
    const auto info = demo_disc_info();
    EXPECT_EQ(info.isrcs[0], "ZZDC02600001");
    auto settings = wav_settings(dir.path());
    settings.tracks = {1, 2};
    auto report = rip_album(reader, info, demo_album(), settings, std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().tracks.size(), 2U);
    EXPECT_TRUE(report.value().ok());
    EXPECT_EQ(report.value().tracks[0].output.filename(), "01 Signal Orange.wav");
    // The pregap of track 2 is silence at the end of track 1.
    const auto audio = wav_audio(report.value().tracks[0].output);
    ASSERT_EQ(audio.size(), 1500U * 2352U);
    EXPECT_TRUE(std::all_of(audio.end() - 75 * 2352, audio.end(), [](u8 b) { return b == 0; }));
    EXPECT_FALSE(std::all_of(audio.begin(), audio.begin() + 2352, [](u8 b) { return b == 0; }));
    EXPECT_FALSE(report.value().tracks[0].hdcd.has_value());
}

/// Checks that track 6 of the demo disc has HDCD and that track 5 has none.
TEST(DemoDisc, Track6IsHdcd) {
    test::TestDir dir;
    DemoDiscReader reader;
    auto settings = wav_settings(dir.path());
    settings.tracks = {5, 6};
    auto report = rip_album(reader, demo_disc_info(), demo_album(), settings, std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().tracks.size(), 2U);
    EXPECT_FALSE(report.value().tracks[0].hdcd.has_value());
    ASSERT_TRUE(report.value().tracks[1].hdcd.has_value());
    EXPECT_EQ(report.value().tracks[1].number, static_cast<int>(kDemoHdcdTrack) + 1);
    EXPECT_GT(report.value().tracks[1].hdcd->packets, 0U);
}

/// Checks the .cdg files of a rip of the demo disc: the CD+G detection finds the demo layout, and
/// each file holds the packs of the sectors of its track file.
TEST(DemoDisc, WritesCdgFiles) {
    test::TestDir dir;
    DemoDiscReader reader;
    const auto info = demo_disc_info();
    EXPECT_EQ(info.kind(), "CD+G");
    const auto found = detect_cdg(reader, info.toc);
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->layout, info.cdg->layout);
    auto settings = wav_settings(dir.path());
    settings.tracks = {2, 3};
    auto report = rip_album(reader, info, demo_album(), settings, std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_NE(report.value().log_text.find("Sub-channel data: CD+G\n"), std::string::npos);
    std::vector<int> seen;
    auto cdg = rip_cdg_files(reader, info, report.value(), settings, [&](int track, f64 p) {
        if (p >= 1.0) {
            seen.push_back(track);
        }
    });
    ASSERT_TRUE(cdg.ok()) << cdg.error().message;
    EXPECT_EQ(seen, (std::vector<int>{2, 3}));
    EXPECT_EQ(cdg.value().dropped(), 0);
    const auto& t = report.value().tracks[0];
    const auto file = test::read_file(cdg_file_for(t.output));
    EXPECT_EQ(cdg_file_for(t.output).filename(), "02 Laser Blue.cdg");
    ASSERT_EQ(file.size(), static_cast<usize>(t.plan.sectors()) * 96);
    std::vector<u8> packs(file.size() + 96);
    ASSERT_TRUE(reader.read_raw(t.plan.first, 1, cd::SubchannelMode::rw, std::span(packs).first(2352 + 96)).ok());
    EXPECT_TRUE(std::equal(file.begin(), file.begin() + 96, packs.begin() + 2352));
    EXPECT_EQ(cdg.value().tracks[0].cdg_packs, t.plan.sectors() * 4);

    DiscInfo plain = info;
    plain.cdg.reset();
    EXPECT_EQ(rip_cdg_files(reader, plain, report.value(), settings).error().code, ErrorCode::invalid_argument);
}

/// Checks the name of an image: the folder of the pattern and the album title, or the disc kind.
TEST(RipSession, ImagePath) {
    RipSettings settings;
    settings.output_dir = "out";
    auto album = demo_album();
    const auto info = demo_disc_info();
    auto path = image_path(settings, album, info);
    ASSERT_TRUE(path.ok());
    // A file system name cannot end with a dot, so the folder has no last dot.
    EXPECT_EQ(path.value(), std::filesystem::path("out") / "The DeckCast Band" / "Rip. Tag. Mix. Sing. Cast" /
                                "Rip. Tag. Mix. Sing. Cast.bin");
    DiscInfo cd_i;
    cd::TocTrack t;
    t.number = 1;
    t.audio = false;
    cd_i.toc.tracks = {t};
    cd_i.toc.leadout = 1000;
    cd_i.toc.disc_type = cd::DiscType::cd_i;
    settings.name_pattern = "{track:2} {title}";
    path = image_path(settings, {}, cd_i);
    ASSERT_TRUE(path.ok());
    EXPECT_EQ(path.value().parent_path(), std::filesystem::path("out"));
    EXPECT_TRUE(path.value().filename().string().starts_with("CD-i "));
    EXPECT_EQ(path.value().extension(), ".bin");
}

/// Checks the CTDB result of a rip of all tracks: a matching entry makes each track accurate, and
/// an entry that does not match makes the rip fail its check.
TEST(DemoDisc, ChecksCtdb) {
    test::TestDir dir;
    DemoDiscReader reader;
    const auto info = demo_disc_info();
    cd::CtdbAccumulator expected(info.toc);
    std::vector<u8> audio(cd::sector_bytes);
    for (s32 s = 0; s < info.toc.leadout; ++s) {
        ASSERT_TRUE(reader.read(s, 1, audio, {}).ok());
        expected.add(audio);
    }
    cd::CtdbData data;
    data.found = true;
    cd::CtdbEntry entry;
    entry.toc = cd::ctdb_toc(info.toc);
    entry.confidence = 3;
    entry.track_crcs = expected.track_crcs();
    data.entries = {entry};
    auto settings = wav_settings(dir.path());
    auto report = rip_album(reader, info, demo_album(), settings, std::nullopt, {}, nullptr, data);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().ctdb_found);
    EXPECT_TRUE(report.value().ok());
    for (const auto& t : report.value().tracks) {
        ASSERT_TRUE(t.ctdb.has_value());
        EXPECT_TRUE(t.ctdb->accurate()) << t.number;
        EXPECT_EQ(t.ctdb->confidence, 3);
    }
    EXPECT_NE(report.value().log_text.find("CTDB: 1 entries"), std::string::npos);
    EXPECT_NE(report.value().log_text.find("accurate (confidence 3 of 3)"), std::string::npos);

    data.entries[0].track_crcs[4] ^= 1U;
    settings.overwrite = true;
    report = rip_album(reader, info, demo_album(), settings, std::nullopt, {}, nullptr, data);
    ASSERT_TRUE(report.ok());
    EXPECT_FALSE(report.value().tracks[4].ctdb->accurate());
    EXPECT_FALSE(report.value().ok());

    // A rip of some tracks is not checked.
    settings.tracks = {1};
    report = rip_album(reader, info, demo_album(), settings, std::nullopt, {}, nullptr, data);
    ASSERT_TRUE(report.ok());
    EXPECT_FALSE(report.value().ctdb_found);
    EXPECT_NE(report.value().log_text.find("does not have all tracks"), std::string::npos);
}

/// Makes the CTDB data of the correct audio of the fixture disc: one entry with its repair data.
struct CtdbFixture {
    cd::CtdbData data;
    std::optional<cd::CtdbAccumulator> correct;

    /// Calculates the entry from the expected bytes of the disc.
    explicit CtdbFixture(const Fixture& f) {
        correct.emplace(f.disc.toc, true);
        correct->add(f.disc.bytes(0, s64{f.disc.toc.audio_leadout()} * kSector));
        cd::CtdbEntry e;
        e.id = 77;
        e.confidence = 5;
        e.toc = cd::ctdb_toc(f.disc.toc);
        e.crc32 = correct->disc_crc(0);
        e.track_crcs = correct->track_crcs(0);
        e.has_parity = true;
        e.parity_url = "https://p.example/77";
        e.npar = 16;
        e.stride = 5880;
        const auto first = correct->syndrome_bytes(16, 1, 0);
        for (usize i = 0; i + 1 < first.size(); i += 2) {
            e.syndrome.push_back(static_cast<u16>(first[i] | (first[i + 1] << 8U)));
        }
        data.found = true;
        data.entries.push_back(e);
    }

    /// Gives the repair data function of the settings, and counts the calls.
    [[nodiscard]] auto parity(std::vector<int>& calls) const {
        return [this, &calls](const cd::CtdbEntry& entry, int npar) -> Result<std::vector<u8>> {
            EXPECT_EQ(entry.id, 77);
            calls.push_back(npar);
            return correct->syndrome_bytes(npar, cd::ctdb_stride_words, 0);
        };
    }
};

/// Checks the CTDB repair: a sector that always reads the same wrong bytes is secure but wrong. The
/// repair gives the correct bytes in the files, with the CRCs and the AccurateRip checksums of a good
/// rip, in each gap mode. In leave-out mode, the wrong sector is in a pregap that is in no file.
TEST(RipSession, CtdbRepair) {
    for (const GapMode mode : {GapMode::append_to_previous, GapMode::leave_out}) {
        SCOPED_TRACE(to_string(mode));
        Fixture f;
        const CtdbFixture ctdb(f);
        test::TestDir dir;
        auto settings = wav_settings(dir.path());
        settings.gap_mode = mode;
        EmulatedReader reader(f.disc, true);
        auto good = rip_album(reader, f.info, f.album, settings, std::nullopt, {}, nullptr, ctdb.data);
        ASSERT_TRUE(good.ok()) << good.error().message;
        EXPECT_FALSE(good.value().ctdb_repair.has_value());

        const s32 bad = mode == GapMode::leave_out ? 350 : 500;
        f.disc.faults[bad] = {1000, false, true, 0};
        f.disc.faults[1100] = {1000, false, true, 0};
        std::vector<int> calls;
        settings.ctdb_parity = ctdb.parity(calls);
        settings.overwrite = true;
        auto fixed = rip_album(reader, f.info, f.album, settings, std::nullopt, {}, nullptr, ctdb.data);
        ASSERT_TRUE(fixed.ok()) << fixed.error().message;
        const auto& r = fixed.value();
        ASSERT_TRUE(r.ctdb_repair.has_value());
        EXPECT_TRUE(r.ctdb_repair->repaired) << r.ctdb_repair->error;
        EXPECT_EQ(r.ctdb_repair->entry_id, 77);
        EXPECT_EQ(r.ctdb_repair->npar, 4);
        EXPECT_EQ(calls, std::vector<int>{4});
        EXPECT_EQ(r.ctdb_repair->words, 100U);
        EXPECT_EQ(r.ctdb_repair->sectors, (std::vector<s32>{bad, 1100}));
        EXPECT_NE(r.log_text.find("CTDB repair: 100 words in 2 sectors repaired with entry 77"), std::string::npos);
        ASSERT_EQ(r.tracks.size(), 3U);
        for (usize i = 0; i < 3; ++i) {
            const auto& t = r.tracks[i];
            const auto& g = good.value().tracks[i];
            const auto expected = f.disc.bytes(t.plan.first * kSector, t.plan.sectors() * kSector);
            EXPECT_TRUE(wav_audio(t.output) == expected) << "track " << t.number;
            EXPECT_EQ(t.file_crc32, g.file_crc32);
            EXPECT_EQ(t.file_crc32_skip_zero, g.file_crc32_skip_zero);
            EXPECT_EQ(t.rip.accuraterip_v1, g.rip.accuraterip_v1);
            EXPECT_EQ(t.rip.accuraterip_v2, g.rip.accuraterip_v2);
            EXPECT_EQ(t.rip.crc32, g.rip.crc32);
            ASSERT_TRUE(t.ctdb.has_value());
            EXPECT_TRUE(t.ctdb->accurate());
        }
        f.disc.faults.clear();
    }
}

/// Checks that the encodes wait for the repair: the FLAC files are made from the repaired audio.
TEST(RipSession, CtdbRepairBeforeEncode) {
    Fixture f;
    const CtdbFixture ctdb(f);
    f.disc.faults[500] = {1000, false, true, 0};
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.codec = media::Codec::flac;
    settings.keep_wav = true;
    std::vector<int> calls;
    settings.ctdb_parity = ctdb.parity(calls);
    std::vector<int> ripped;
    std::atomic<int> encoded{0};
    RipEvents events;
    events.on_track_ripped = [&](const TrackResult& t) {
        ripped.push_back(t.number);
        EXPECT_EQ(encoded.load(), 0);  // No encode starts before all tracks are ripped.
    };
    events.on_encode = [&](int, f64, bool done, const std::string&) {
        if (done) {
            ++encoded;
        }
    };
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt, events, nullptr, ctdb.data);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().ctdb_repair->repaired);
    EXPECT_EQ(ripped.size(), 3U);
    EXPECT_EQ(encoded.load(), 3);
    EXPECT_TRUE(report.value().ok());
}

/// Checks a repair that cannot work: too many errors in the columns, and repair data that fails.
TEST(RipSession, CtdbRepairFails) {
    Fixture f;
    const CtdbFixture ctdb(f);
    // Each fifth sector of the disc is wrong: more wrong words in a column than 16 rows can repair.
    for (s32 lba = 3; lba < 1300; lba += 5) {
        f.disc.faults[lba] = {1000, false, true, 0};
    }
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    std::vector<int> calls;
    settings.ctdb_parity = ctdb.parity(calls);
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt, {}, nullptr, ctdb.data);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_TRUE(report.value().ctdb_repair.has_value());
    EXPECT_FALSE(report.value().ctdb_repair->repaired);
    EXPECT_EQ(report.value().ctdb_repair->error, "too many errors for 16 rows of repair data");
    EXPECT_EQ(calls, (std::vector<int>{4, 8, 16}));
    EXPECT_NE(report.value().log_text.find("CTDB repair: not done"), std::string::npos);

    f.disc.faults.clear();
    f.disc.faults[500] = {1000, false, true, 0};
    settings.overwrite = true;
    settings.ctdb_parity = [](const cd::CtdbEntry&, int) -> Result<std::vector<u8>> {
        return fail(ErrorCode::io, "No network");
    };
    auto offline = rip_album(reader, f.info, f.album, settings, std::nullopt, {}, nullptr, ctdb.data);
    ASSERT_TRUE(offline.ok());
    ASSERT_TRUE(offline.value().ctdb_repair.has_value());
    EXPECT_FALSE(offline.value().ctdb_repair->repaired);
    EXPECT_NE(offline.value().ctdb_repair->error.find("No network"), std::string::npos);
    EXPECT_FALSE(offline.value().ok());
}

/// Checks when a rip gets a CTDB submission: a confirmation of a matching entry, a new entry only
/// with an accurate AccurateRip result, and none without the setting or with a repair.
TEST(RipSession, CtdbSubmission) {
    Fixture f;
    const CtdbFixture ctdb(f);
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.overwrite = true;
    auto off = rip_album(reader, f.info, f.album, settings, std::nullopt, {}, nullptr, ctdb.data);
    ASSERT_TRUE(off.ok());
    EXPECT_FALSE(off.value().ctdb_submission.has_value());

    settings.ctdb_submit = true;
    settings.ctdb_user_id = "install-1";
    auto confirm = rip_album(reader, f.info, f.album, settings, std::nullopt, {}, nullptr, ctdb.data);
    ASSERT_TRUE(confirm.ok());
    ASSERT_TRUE(confirm.value().ctdb_submission.has_value()) << confirm.value().ctdb_submit_note;
    const auto& fields = confirm.value().ctdb_submission->fields;
    const auto value = [&fields](std::string_view name) {
        for (const auto& [k, v] : fields) {
            if (k == name) {
                return v;
            }
        }
        return std::string{};
    };
    EXPECT_EQ(value("confirmid"), "77");
    EXPECT_EQ(value("userid"), "install-1");
    EXPECT_EQ(value("artist"), "Ann");
    EXPECT_EQ(confirm.value().ctdb_submission->parity_file.size(), static_cast<usize>(cd::ctdb_parity_bytes(16)));
    EXPECT_NE(confirm.value().log_text.find("CTDB submission: ready"), std::string::npos);

    // Not in CTDB and not in AccurateRip: no submission.
    auto unknown = rip_album(reader, f.info, f.album, settings, std::nullopt, {}, nullptr, cd::CtdbData{});
    ASSERT_TRUE(unknown.ok());
    EXPECT_FALSE(unknown.value().ctdb_submission.has_value());
    EXPECT_NE(unknown.value().ctdb_submit_note.find("not accurate in AccurateRip"), std::string::npos);

    // Not in CTDB but accurate in AccurateRip: a new entry.
    AccurateRipData ar;
    ar.found = true;
    cd::AccurateRipEntry entry;
    entry.id = f.info.accuraterip;
    for (const auto& t : confirm.value().tracks) {
        entry.tracks.push_back({3, t.rip.accuraterip_v2, 0});
    }
    ar.entries.push_back(entry);
    auto fresh = rip_album(reader, f.info, f.album, settings, ar, {}, nullptr, cd::CtdbData{});
    ASSERT_TRUE(fresh.ok());
    ASSERT_TRUE(fresh.value().ctdb_submission.has_value()) << fresh.value().ctdb_submit_note;
    for (const auto& [k, v] : fresh.value().ctdb_submission->fields) {
        EXPECT_NE(k, "confirmid");
    }

    // A repaired rip is not sent.
    f.disc.faults[500] = {1000, false, true, 0};
    std::vector<int> calls;
    settings.ctdb_parity = ctdb.parity(calls);
    auto repaired = rip_album(reader, f.info, f.album, settings, std::nullopt, {}, nullptr, ctdb.data);
    ASSERT_TRUE(repaired.ok());
    EXPECT_FALSE(repaired.value().ctdb_submission.has_value());
    EXPECT_EQ(repaired.value().ctdb_submit_note, "the rip was repaired");
}

/// Checks test and copy: each track is read two times, the CRCs agree, the cache is defeated between the reads, and
/// the files are the same as those of a rip without it.
TEST(RipSession, TestAndCopy) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, false);
    auto settings = wav_settings(dir.path());
    auto plain = rip_album(reader, f.info, f.album, settings, std::nullopt);
    ASSERT_TRUE(plain.ok()) << plain.error().message;
    EXPECT_FALSE(plain.value().tracks[0].test.has_value());
    EXPECT_NE(plain.value().log_text.find("Test and copy: off"), std::string::npos);
    const int plain_reads = f.disc.reads[600];
    const auto plain_audio = wav_audio(plain.value().tracks[1].output);
    const int plain_defeats = reader.cache_defeats;

    settings.test_and_copy = true;
    settings.overwrite = true;
    f.disc.reads.clear();
    reader.cache_defeats = 0;
    std::vector<std::pair<char, int>> order;
    const auto note = [&order](char kind) {
        return [&order, kind](int track, f64 p) {
            EXPECT_GE(p, 0.0);
            EXPECT_LE(p, 1.0);
            if (order.empty() || order.back() != std::pair{kind, track}) {
                order.emplace_back(kind, track);
            }
        };
    };
    RipEvents events;
    events.on_test_progress = note('t');
    events.on_rip_progress = note('c');
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt, events);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().ok());
    ASSERT_EQ(report.value().tracks.size(), 3U);
    for (usize i = 0; i < 3; ++i) {
        const auto& t = report.value().tracks[i];
        ASSERT_TRUE(t.test.has_value());
        EXPECT_TRUE(t.test->matches());
        EXPECT_EQ(t.test->test_crc, plain.value().tracks[i].rip.crc32);
    }
    EXPECT_EQ(order, (std::vector<std::pair<char, int>>{{'t', 1}, {'c', 1}, {'t', 2}, {'c', 2}, {'t', 3}, {'c', 3}}));
    EXPECT_EQ(f.disc.reads[600], 2 * plain_reads);
    EXPECT_EQ(reader.cache_defeats, 2 * plain_defeats + 3);
    EXPECT_TRUE(wav_audio(report.value().tracks[1].output) == plain_audio);
    EXPECT_NE(report.value().log_text.find("Test and copy: 3 of 3 tracks gave the same CRC in both reads"),
              std::string::npos);
}

/// Checks a track whose copy is different from its test read, although each read is secure: the rip is not good, the
/// log names the track, and CTDB gets nothing.
TEST(RipSession, TestReadDiffers) {
    Fixture f;
    const CtdbFixture ctdb(f);
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.test_and_copy = true;
    settings.ctdb_submit = true;
    // Sector 500, in track 2, gives the same wrong bytes until the end of the test read.
    f.disc.faults[500] = {1000, false, true, 0};
    RipEvents events;
    events.on_test_progress = [&](int track, f64 p) {
        if (track == 2 && p > 0.9) {
            f.disc.faults.clear();
        }
    };
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt, events, nullptr, ctdb.data);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& r = report.value();
    EXPECT_TRUE(r.tracks[0].test->matches());
    ASSERT_TRUE(r.tracks[1].test.has_value());
    EXPECT_FALSE(r.tracks[1].test->matches());
    EXPECT_TRUE(r.tracks[1].secure());
    EXPECT_EQ(r.tracks[1].test->copy_crc, r.tracks[1].rip.crc32);
    EXPECT_FALSE(r.ok());
    EXPECT_NE(r.log_text.find("Test and copy: 2 of 3 tracks"), std::string::npos);
    EXPECT_NE(r.log_text.find(", different"), std::string::npos);
    EXPECT_FALSE(r.ctdb_submission.has_value());
    EXPECT_EQ(r.ctdb_submit_note, "a test read is different from its copy");
}

/// Checks that a cancel in a test read stops the rip and leaves no file of the track.
TEST(RipSession, CancelInTheTestRead) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.test_and_copy = true;
    std::atomic<bool> cancel{false};
    RipEvents events;
    events.on_test_progress = [&](int track, f64 p) { cancel = cancel || (track == 2 && p > 0.3); };
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt, events, &cancel);
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::conflict);
    const auto folder = dir.path() / "Ann" / "Test Album";
    EXPECT_TRUE(std::filesystem::exists(folder / "01 One.wav"));
    EXPECT_FALSE(std::filesystem::exists(folder / "02 Two.wav"));
    EXPECT_FALSE(std::filesystem::exists(folder / "02 Two.wav.part"));
}

/// Checks that a track that is read only for the pregap of the next track gets no test read.
TEST(RipSession, TestAndCopyOfOneTrackWithItsPregap) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.gap_mode = GapMode::append_to_next;
    settings.tracks = {2};
    settings.test_and_copy = true;
    std::vector<int> tested;
    RipEvents events;
    events.on_test_progress = [&](int track, f64) { tested.push_back(track); };
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt, events);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().tracks.size(), 1U);
    ASSERT_TRUE(report.value().tracks[0].test.has_value());
    EXPECT_TRUE(report.value().tracks[0].test->matches());
    EXPECT_FALSE(tested.empty());
    EXPECT_TRUE(std::all_of(tested.begin(), tested.end(), [](int track) { return track == 2; }));
}

/// The bytes of a sector, as an iterator offset.
constexpr std::ptrdiff_t kSectorOffset = 2352;

/// A DiscReader that reads audio bytes from memory, with no faults.
class MemoryReader final : public cd::DiscReader {
public:
    /// Takes the audio of the disc from LBA 0.
    explicit MemoryReader(const std::vector<u8>& audio) : audio_(audio) {}

    /// Copies the sectors, and gives zeros after the audio.
    Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) override {
        std::fill(audio.begin(), audio.end(), u8{0});
        std::fill(c2.begin(), c2.end(), u8{0});
        const auto first = static_cast<s64>(lba) * kSector;
        for (s64 i = 0; i < s64{count} * kSector; ++i) {
            const s64 p = first + i;
            if (p >= 0 && p < std::ssize(audio_)) {
                audio[static_cast<usize>(i)] = audio_[static_cast<usize>(p)];
            }
        }
        return {};
    }

    /// Tells that the reader gives C2 pointers.
    bool has_c2() const noexcept override { return true; }

private:
    const std::vector<u8>& audio_;
};

/// Gives the audio of the fixture disc with no pregaps: tracks 1 and 3 without HDCD, and track 2 (sectors 400 to
/// 900) with HDCD.
std::vector<u8> hdcd_disc_audio() {
    auto audio = test::plain_bytes(1300.0 * 588.0 / 44100.0);
    const auto hdcd = test::hdcd_bytes(500.0 * 588.0 / 44100.0);
    std::copy(hdcd.begin(), hdcd.end(), audio.begin() + 400 * kSectorOffset);
    return audio;
}

/// Checks HDCD on a rip to WAV files: only track 2 has HDCD, its file keeps the audio of the disc,
/// the log names it, and the decoded 24-bit WAV file is in the folder "HDCD 24-bit".
TEST(RipSession, HdcdOnWavRip) {
    Fixture f;
    f.info.pregaps = {0, 0, 0};
    test::TestDir dir;
    const auto audio = hdcd_disc_audio();
    MemoryReader reader(audio);
    auto settings = wav_settings(dir.path());
    settings.hdcd_decode = true;
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& tracks = report.value().tracks;
    ASSERT_EQ(tracks.size(), 3U);
    EXPECT_TRUE(report.value().ok());
    EXPECT_FALSE(tracks[0].hdcd.has_value());
    EXPECT_FALSE(tracks[2].hdcd.has_value());
    ASSERT_TRUE(tracks[1].hdcd.has_value());
    EXPECT_GT(tracks[1].hdcd->packets, 0U);
    EXPECT_TRUE(tracks[0].hdcd_output.empty());

    const std::vector<u8> expected(audio.begin() + 400 * kSectorOffset, audio.begin() + 900 * kSectorOffset);
    EXPECT_TRUE(wav_audio(tracks[1].output) == expected);
    const auto decoded = dir.path() / "Ann" / "Test Album" / "HDCD 24-bit" / "02 Two.wav";
    EXPECT_EQ(tracks[1].hdcd_output, decoded);
    ASSERT_TRUE(std::filesystem::exists(decoded));
    EXPECT_EQ(std::filesystem::file_size(decoded), 44 + 500U * 588U * 6U);
    const auto& log = report.value().log_text;
    EXPECT_NE(log.find("HDCD: found in 1 of 3 tracks"), std::string::npos) << log;
    EXPECT_NE(log.find("Track 2 decoded: HDCD 24-bit/02 Two.wav"), std::string::npos) << log;
}

/// Checks HDCD on a FLAC rip: the HDCD tag in the file of track 2 only, and a decoded 24-bit FLAC
/// file with the tag "Decoded". The decoded WAV file is removed after the encode.
TEST(RipSession, HdcdOnFlacRip) {
    Fixture f;
    f.info.pregaps = {0, 0, 0};
    test::TestDir dir;
    const auto audio = hdcd_disc_audio();
    MemoryReader reader(audio);
    auto settings = wav_settings(dir.path());
    settings.codec = media::Codec::flac;
    settings.hdcd_decode = true;
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& tracks = report.value().tracks;
    ASSERT_EQ(tracks.size(), 3U);
    EXPECT_TRUE(report.value().ok()) << tracks[1].hdcd_error;

    /// Gives the value of the HDCD tag of a file, or empty.
    const auto hdcd_tag = [](const std::filesystem::path& file) {
        auto tags = tags::read_tags(file);
        EXPECT_TRUE(tags.ok());
        for (const auto& [name, value] : tags.value().extra) {
            if (name == kHdcdTag) {
                return value;
            }
        }
        return std::string{};
    };
    EXPECT_EQ(hdcd_tag(tracks[0].output), "");
    EXPECT_EQ(hdcd_tag(tracks[1].output), kHdcdTagEncoded);
    const auto decoded = dir.path() / "Ann" / "Test Album" / "HDCD 24-bit" / "02 Two.flac";
    ASSERT_EQ(tracks[1].hdcd_output, decoded);
    EXPECT_EQ(hdcd_tag(decoded), kHdcdTagDecoded);
    auto properties = tags::read_properties(decoded);
    ASSERT_TRUE(properties.ok());
    EXPECT_EQ(properties.value().bits_per_sample, 24);
    EXPECT_FALSE(std::filesystem::exists(hdcd_output_for(tracks[1].output, ".wav")));
    EXPECT_NE(report.value().log_text.find("Track 2 decoded: HDCD 24-bit/02 Two.flac"), std::string::npos);
}

/// Checks that a rip without HDCD says so in the log, and makes no decoded file.
TEST(RipSession, NoHdcd) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.hdcd_decode = true;
    auto report = rip_album(reader, f.info, f.album, settings, std::nullopt);
    ASSERT_TRUE(report.ok()) << report.error().message;
    for (const auto& t : report.value().tracks) {
        EXPECT_FALSE(t.hdcd.has_value());
    }
    EXPECT_NE(report.value().log_text.find("HDCD: not found"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "Ann" / "Test Album" / "HDCD 24-bit"));
}

/// Checks that a job reports its steps in order with a progress that only grows, and that a second run does the rip
/// again.
TEST(RipJob, ReportsTheStepsInOrder) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.test_and_copy = true;
    settings.overwrite = true;
    settings.tracks = {1, 2};
    RipJob job(reader, f.info, f.album, settings);
    std::vector<std::string> steps;
    f64 last = 0.0;
    const JobControl control([&](std::string_view step, f64 fraction) {
        EXPECT_GE(fraction, last);
        last = fraction;
        if (!step.empty() && (steps.empty() || steps.back() != step)) {
            steps.emplace_back(step);
        }
    });
    auto report = job.run(control);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().ok());
    EXPECT_DOUBLE_EQ(last, 1.0);
    const std::vector<std::string> expected{"Testing track 1", "Ripping track 1", "Testing track 2", "Ripping track 2",
                                            "Encoding"};
    EXPECT_EQ(steps, expected);

    auto again = job.run();
    ASSERT_TRUE(again.ok()) << again.error().message;
    ASSERT_EQ(again.value().tracks.size(), 2U);
    EXPECT_EQ(again.value().tracks[1].file_crc32, report.value().tracks[1].file_crc32);
}

/// Checks that the log and the CUE sheet have the program name of the settings.
TEST(RipJob, NamesTheProgram) {
    Fixture f;
    test::TestDir dir;
    EmulatedReader reader(f.disc, true);
    auto settings = wav_settings(dir.path());
    settings.program = "Test Ripper 3";
    auto report = RipJob(reader, f.info, f.album, settings).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_NE(report.value().log_text.find("Test Ripper 3"), std::string::npos);
    const auto cue = test::read_file(report.value().cue);
    EXPECT_NE(std::string(cue.begin(), cue.end()).find("Test Ripper 3"), std::string::npos);
}

}  // namespace
}  // namespace dc::disc_jobs
