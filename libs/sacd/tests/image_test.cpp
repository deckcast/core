// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/sacd.hpp>
#include <deckcast/sacd/image.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <vector>

namespace dc::sacd {
namespace {

/// Gives the test byte k of channel c of frame f of a clip, so that each byte of the image can be checked.
u8 test_byte(u64 clip_id, u64 f, u64 k, u64 c) noexcept {
    return static_cast<u8>((clip_id * 59U + f * 31U + k * 7U + c * 101U) & 0xFFU);
}

/// Gives a reader that makes the test bytes of each clip, without files.
ClipReadFn test_reader() {
    return [](const Clip& clip, u32 channels) -> Result<std::vector<std::vector<u8>>> {
        /// Makes the channels of the clip from test_byte.
        std::vector<std::vector<u8>> out(channels, std::vector<u8>(static_cast<usize>(clip.length * kFrameBytes)));
        for (u32 c = 0; c < channels; ++c) {
            for (u64 f = 0; f < clip.length; ++f) {
                for (u64 k = 0; k < kFrameBytes; ++k) {
                    out[c][static_cast<usize>(f * kFrameBytes + k)] = test_byte(clip.id, clip.source_start + f, k, c);
                }
            }
        }
        return out;
    };
}

/// Gives the bytes that the test reader makes for channel c of an area.
std::vector<u8> expected_channel(const Area& area, u32 c, u64 first, u64 frames) {
    std::vector<u8> out;
    u64 at = 0;
    for (const auto& clip : area.clips) {
        for (u64 f = 0; f < clip.length; ++f, ++at) {
            if (at < first || at >= first + frames) {
                continue;
            }
            for (u64 k = 0; k < kFrameBytes; ++k) {
                out.push_back(test_byte(clip.id, clip.source_start + f, k, c));
            }
        }
    }
    return out;
}

/// Makes a project of one disc with a stereo area of two tracks, with text, ISRCs, genres and a date.
Project test_project() {
    Project p = new_project("Signal Orange");
    set_text(p.texts, 0, TextType::performer, "The DeckCast Band");
    set_text(p.texts, 0, TextType::message, "DeckCast Records");
    p.catalog = "DC0001";
    p.genre = {GenreTable::general, 14};
    p.date = {2026, 12, 22};
    Disc& d = p.discs[0];
    d.image_name = "SIGNAL_ORANGE";
    d.catalog = "DC0001-1";
    set_text(d.texts, 0, TextType::title, "Disc one");
    Area& a = *d.stereo;
    set_text(a.texts, 0, TextType::title, "Stereo mix");
    set_text(a.texts, 0, TextType::extra, "(P) 2026 DeckCast");
    add_clip(p, a, "one.dsf", 3, 100);
    add_clip(p, a, "two.dsf", 0, 80);
    set_text(a.tracks[0].texts, 0, TextType::title, "Neon");
    set_text(a.tracks[0].texts, 0, TextType::performer, "Vox");
    set_text(a.tracks[1].texts, 0, TextType::title, "Caf\xc3\xa9 au lait");
    set_text(a.tracks[1].texts, 0, TextType::composer, "A. Composer");
    a.tracks[0].isrc = "ZZDC02600001";
    a.tracks[1].genre = {GenreTable::general, 5};
    return p;
}

/// Writes the image of the first disc into memory and gives a source that reads it.
fs::MemorySource write_image(const Project& p, const ImageOptions& options = {}, ImageReport* report = nullptr) {
    fs::MemorySink sink(kImageSector);
    auto r = write_sacd_image(p, p.discs[0], test_reader(), sink, options);
    EXPECT_TRUE(r.ok()) << r.error().message;
    if (r && report != nullptr) {
        *report = r.value();
    }
    return fs::MemorySource(sink.take(), kImageSector);
}

/// Codes each frame as a DST frame that holds plain DSD: a first byte with bit 7 clear, then the frame.
FrameCoderFn plain_dst() {
    return [](std::span<const u8> frame, u32) -> Result<std::vector<u8>> {
        /// Puts the frame after the byte 0.
        std::vector<u8> out{0x00};
        out.insert(out.end(), frame.begin(), frame.end());
        return out;
    };
}

/// The reader of dc_fs reads the master TOC, the area TOC, the text and the audio of a written stereo image.
TEST(SacdImage, WritesAStereoImageThatTheReaderReads) {
    const Project p = test_project();
    ImageReport report;
    auto source = write_image(p, {}, &report);
    EXPECT_EQ(report.stereo.render.frames, 180U);
    EXPECT_FALSE(report.multichannel.present);
    EXPECT_EQ(report.stereo.toc_sector, kFirstAreaSector);
    EXPECT_EQ(source.block_count(), report.sectors);

    auto disc = fs::read_sacd(source);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const auto& d = disc.value();
    EXPECT_EQ(d.version_major, 1);
    EXPECT_EQ(d.version_minor, 20);
    EXPECT_EQ(d.set_size, 1);
    EXPECT_EQ(d.sequence, 1);
    EXPECT_EQ(d.album_catalog, "DC0001");
    EXPECT_EQ(d.disc_catalog, "DC0001-1");
    EXPECT_EQ(d.album_genres[0].table, 1);
    EXPECT_EQ(d.album_genres[0].index, 14);
    EXPECT_TRUE(d.hybrid);
    EXPECT_EQ(d.year, 2026);
    EXPECT_EQ(d.month, 12);
    EXPECT_EQ(d.day, 22);
    EXPECT_EQ(d.language, "en");
    EXPECT_EQ(d.album.title, "Signal Orange");
    EXPECT_EQ(d.album.artist, "The DeckCast Band");
    EXPECT_EQ(d.album.publisher, "DeckCast Records");
    EXPECT_EQ(d.disc.title, "Disc one");
    ASSERT_TRUE(d.stereo.has_value());
    EXPECT_FALSE(d.multichannel.has_value());
    const auto& a = *d.stereo;
    EXPECT_EQ(a.channels, 2U);
    EXPECT_EQ(a.format, fs::SacdFrameFormat::dsd_3_in_14);
    EXPECT_EQ(a.play_frames, 180U);
    EXPECT_EQ(a.first_lsn, report.stereo.first_audio);
    EXPECT_EQ(a.last_lsn, report.stereo.last_audio);
    EXPECT_EQ(a.description, "Stereo mix");
    EXPECT_EQ(a.copyright, "(P) 2026 DeckCast");
    ASSERT_EQ(a.tracks.size(), 2U);
    EXPECT_EQ(a.tracks[0].start_frame, 0U);
    EXPECT_EQ(a.tracks[0].frames, 100U);
    EXPECT_EQ(a.tracks[1].start_frame, 100U);
    EXPECT_EQ(a.tracks[1].frames, 80U);
    EXPECT_EQ(a.tracks[0].isrc, "ZZDC02600001");
    EXPECT_EQ(a.tracks[0].text.title, "Neon");
    EXPECT_EQ(a.tracks[0].text.performer, "Vox");
    EXPECT_EQ(a.tracks[1].text.title, "Caf\xc3\xa9 au lait");
    EXPECT_EQ(a.tracks[1].text.composer, "A. Composer");
    EXPECT_EQ(a.tracks[1].genre.index, 5);

    const Area& area = *p.discs[0].stereo;
    for (usize t = 0; t < 2; ++t) {
        auto audio = fs::read_sacd_track(source, d, a, a.tracks[t]);
        ASSERT_TRUE(audio.ok()) << audio.error().message;
        ASSERT_EQ(audio.value().channels.size(), 2U);
        for (u32 c = 0; c < 2; ++c) {
            EXPECT_EQ(audio.value().channels[c], expected_channel(area, c, area.tracks[t].start, area.tracks[t].length))
                << "track " << t << " channel " << c;
        }
    }
}

/// A disc with a stereo area and a 6-channel area gives both areas, and a DST area holds the coded frames.
TEST(SacdImage, WritesTwoAreasAndDstFrames) {
    Project p = test_project();
    Disc& disc = p.discs[0];
    Area mc;
    mc.kind = AreaKind::six;
    set_text(mc.texts, 0, TextType::title, "5.1 mix");
    add_clip(p, mc, "mc.dff", 0, 100);
    add_clip(p, mc, "mc2.dff", 10, 80);
    for (auto& t : mc.tracks) {
        t.groups = area_groups(AreaKind::six);
    }
    disc.multichannel = mc;
    ImageOptions options;
    options.multichannel_dst = plain_dst();
    ImageReport report;
    auto source = write_image(p, options, &report);
    EXPECT_FALSE(report.stereo.dst);
    EXPECT_TRUE(report.multichannel.dst);
    EXPECT_EQ(report.multichannel.frame_bytes, 180U * (6U * kFrameBytes + 1U));

    auto read = fs::read_sacd(source);
    ASSERT_TRUE(read.ok()) << read.error().message;
    const auto& d = read.value();
    ASSERT_TRUE(d.stereo.has_value());
    ASSERT_TRUE(d.multichannel.has_value());
    const auto& a = *d.multichannel;
    EXPECT_TRUE(a.multichannel);
    EXPECT_EQ(a.channels, 6U);
    EXPECT_EQ(a.speaker_config, 4);
    EXPECT_EQ(a.format, fs::SacdFrameFormat::dst);
    ASSERT_EQ(a.tracks.size(), 2U);
    EXPECT_EQ(a.tracks[1].start_frame, 100U);

    auto frames = fs::read_sacd_frames(source, d, a, 98, 4);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 4U);
    EXPECT_EQ(frames.value()[0].time, 98U);
    EXPECT_TRUE(frames.value()[0].dst);
    EXPECT_EQ(frames.value()[0].bytes.size(), 6U * kFrameBytes + 1U);

    auto audio = fs::read_sacd_track(source, d, a, a.tracks[1]);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    for (u32 c = 0; c < 6; ++c) {
        EXPECT_EQ(audio.value().channels[c], expected_channel(*disc.multichannel, c, 100, 80)) << "channel " << c;
    }
    auto stereo = fs::read_sacd_track(source, d, *d.stereo, d.stereo->tracks[0]);
    ASSERT_TRUE(stereo.ok()) << stereo.error().message;
    EXPECT_EQ(stereo.value().channels[1], expected_channel(*disc.stereo, 1, 0, 100));
}

/// The writer refuses a disc with check errors, text that its character set cannot hold, and a cancelled job.
TEST(SacdImage, RefusesBadProjects) {
    Project p = test_project();
    fs::MemorySink sink(kImageSector);
    p.discs[0].stereo->tracks[0].length = 10;  // Shorter than 1 s: an error of the check.
    EXPECT_EQ(write_sacd_image(p, p.discs[0], test_reader(), sink).error().code, ErrorCode::invalid_argument);

    p = test_project();
    p.channels[0].charset = CharacterSet::ascii;
    EXPECT_FALSE(write_sacd_image(p, p.discs[0], test_reader(), sink).ok());

    p = test_project();
    std::atomic<bool> cancel{true};
    EXPECT_EQ(write_sacd_image(p, p.discs[0], test_reader(), sink, {}, {}, &cancel).error().code, ErrorCode::conflict);

    fs::MemorySink wrong(2352);
    EXPECT_EQ(write_sacd_image(test_project(), test_project().discs[0], test_reader(), wrong).error().code,
              ErrorCode::invalid_argument);
}

/// The text of each character set.
TEST(SacdImage, EncodesText) {
    EXPECT_EQ(encode_sacd_text("Caf\xc3\xa9", CharacterSet::latin1).value(), "Caf\xe9");
    EXPECT_EQ(encode_sacd_text("Neon", CharacterSet::japanese).value(), "Neon");
    EXPECT_EQ(encode_sacd_text("Caf\xc3\xa9", CharacterSet::ascii).error().code, ErrorCode::unsupported);
    EXPECT_EQ(encode_sacd_text("\xe2\x82\xac", CharacterSet::latin1).error().code, ErrorCode::unsupported);
    EXPECT_EQ(encode_sacd_text("\xe3\x81\x82", CharacterSet::japanese).error().code, ErrorCode::unsupported);
    EXPECT_EQ(encode_sacd_text("x", CharacterSet::none).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::sacd
