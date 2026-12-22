// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dsp/dst.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/sacd.hpp>
#include <deckcast/sacd/image.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <string>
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

/// Reads the fields of an image, to compare them with the documents of the format without the reader of dc_fs.
class ImageView {
public:
    /// Keeps the bytes of the image.
    explicit ImageView(const std::vector<u8>& bytes) : bytes_(bytes) {}

    /// Gives an unsigned big-endian number of 1 to 4 bytes at byte at of a sector. at can be larger than a sector.
    [[nodiscard]] u32 number(u32 sector, usize at, usize size) const {
        u32 v = 0;
        for (usize i = 0; i < size; ++i) {
            v = (v << 8U) | bytes_.at(usize{sector} * kImageSector + at + i);
        }
        return v;
    }
    /// Gives a text of a number of bytes.
    [[nodiscard]] std::string text(u32 sector, usize at, usize size) const {
        const auto begin = bytes_.begin() + static_cast<std::ptrdiff_t>(usize{sector} * kImageSector + at);
        return {begin, begin + static_cast<std::ptrdiff_t>(size)};
    }
    /// Gives a time code as a number of frames.
    [[nodiscard]] u32 time(u32 sector, usize at) const {
        return (number(sector, at, 1) * 60 + number(sector, at + 1, 1)) * 75 + number(sector, at + 2, 1);
    }

private:
    const std::vector<u8>& bytes_;  ///< The image.
};

/// Writes the image of the first disc and gives its bytes.
std::vector<u8> image_bytes(const Project& p, const ImageOptions& options, ImageReport& report) {
    fs::MemorySink sink(kImageSector);
    auto r = write_sacd_image(p, p.discs[0], test_reader(), sink, options);
    EXPECT_TRUE(r.ok()) << r.error().message;
    if (r) {
        report = r.value();
    }
    return sink.take();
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

/// Makes a multi-channel area of two tracks of 100 and 80 frames.
Area test_multichannel(Project& p, AreaKind kind) {
    Area mc;
    mc.kind = kind;
    set_text(mc.texts, 0, TextType::title, "5.1 mix");
    add_clip(p, mc, "mc.dff", 0, 100);
    add_clip(p, mc, "mc2.dff", 10, 80);
    return mc;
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
    disc.multichannel = test_multichannel(p, AreaKind::six);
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

/// The area TOC of a plain stereo area has the lists in the order of the format, with the pointers to them, the text
/// of all channels in one track text, and the index points.
TEST(SacdImage, PlacesTheListsOfTheAreaToc) {
    Project p = test_project();
    p.channels.push_back({CharacterSet::ascii, "de"});
    Area& area = *p.discs[0].stereo;
    set_text(area.texts, 1, TextType::title, "Zweikanal");
    set_text(area.tracks[1].texts, 1, TextType::title, "Milchkaffee");
    // The items go out in the order of their types, not in the order of the project.
    area.tracks[0].texts[0] = {{TextType::performer, false, "Vox"}, {TextType::title, false, "Neon"}};
    area.tracks[1].indexes = {110, 150};
    area.tracks[1].genre = {GenreTable::japanese, 110};
    ImageReport report;
    const auto bytes = image_bytes(p, {}, report);
    const ImageView v(bytes);

    const u32 toc = v.number(kMasterTocSector, 64, 4);
    EXPECT_EQ(toc, 544U);
    EXPECT_EQ(v.text(toc, 0, 8), "TWOCHTOC");
    EXPECT_EQ(v.text(toc + 1, 0, 8), "SACDTRL1");
    EXPECT_EQ(v.text(toc + 2, 0, 8), "SACDTRL2");
    EXPECT_EQ(v.text(toc + 3, 0, 8), "SACD_IGL");
    EXPECT_EQ(v.number(toc + 4, 0, 4), 0U);
    EXPECT_EQ(v.number(toc, 128, 2), 5U);
    EXPECT_EQ(v.number(toc, 130, 2), 8U);
    EXPECT_EQ(v.number(toc, 132, 2), 0U);
    EXPECT_EQ(v.text(toc + 5, 0, 8), "SACDTTxt");
    EXPECT_EQ(v.text(toc + 8, 0, 8), "SACD_Ind");
    EXPECT_EQ(v.number(toc, 10, 2), 9U);
    EXPECT_EQ(report.stereo.toc_sectors, 9U);
    EXPECT_EQ(v.number(toc, 72, 4), toc + 9);
    EXPECT_EQ(v.number(toc, 16, 4), 716'800U);
    EXPECT_EQ(report.stereo.max_byte_rate, 716'800U);
    EXPECT_FALSE(report.stereo.over_byte_rate);
    // TOC-2 is a copy of TOC-1.
    EXPECT_EQ(v.text(v.number(kMasterTocSector, 68, 4), 0, 9 * kImageSector), v.text(toc, 0, 9 * kImageSector));

    // The area text: the first text at byte 208, and the text of the second channel.
    EXPECT_EQ(v.number(toc, 144, 2), 208U);
    EXPECT_EQ(v.text(toc, 208, 11), std::string("Stereo mix\0", 11));
    EXPECT_EQ(v.text(toc, v.number(toc, 152, 2), 10), std::string("Zweikanal\0", 10));
    EXPECT_EQ(v.number(toc, 154, 2), 0U);

    // The track text: the positions of the first channel, then the positions of the second channel.
    const u32 text = toc + 5;
    EXPECT_EQ(v.number(text, 8, 2), 4096U);
    EXPECT_EQ(v.number(text, 4096, 4), 0x02000000U);
    EXPECT_EQ(v.text(text, 4100, 8), std::string("\x01 Neon\0\0", 8));
    EXPECT_EQ(v.text(text, 4108, 8), std::string("\x02 Vox\0\0\0", 8));
    EXPECT_EQ(v.number(text, 10, 2), 4116U);
    EXPECT_EQ(v.number(text, 12, 2), 0U);
    EXPECT_EQ(v.text(text, v.number(text, 14, 2) + 4, 16), std::string("\x01 Milchkaffee\0\0\0", 16));

    // The index points of track 2, its flag, and the 16-bit code of its genre.
    const u32 index = toc + 8;
    EXPECT_EQ(v.number(index, 8, 2), 0U);
    EXPECT_EQ(v.number(index, 10, 2), 524U);
    EXPECT_EQ(v.number(index, 524, 1), 2U);
    EXPECT_EQ(v.time(index, 525), 110U);
    EXPECT_EQ(v.time(index, 528), 150U);
    EXPECT_EQ(v.number(toc + 2, 1031, 1), 0U);
    EXPECT_EQ(v.number(toc + 2, 1035, 1), 0x80U);
    EXPECT_EQ(v.number(toc + 3, 3072 + 4, 4), 0x02000000U | 110U);

    fs::MemorySource source(bytes, kImageSector);
    auto disc = fs::read_sacd(source);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const auto& tracks = disc.value().stereo->tracks;
    EXPECT_EQ(tracks[1].indexes, (std::vector<u32>{110, 150}));
    EXPECT_EQ(tracks[1].genre.index, 110);
    EXPECT_EQ(tracks[1].text.title, "Caf\xc3\xa9 au lait");
}

/// An area without track text and index points has only the lists that are always there.
TEST(SacdImage, LeavesOutEmptyLists) {
    Project p = test_project();
    for (auto& t : p.discs[0].stereo->tracks) {
        t.texts.clear();
    }
    ImageReport report;
    const auto bytes = image_bytes(p, {}, report);
    const ImageView v(bytes);
    EXPECT_EQ(report.stereo.toc_sectors, 5U);
    EXPECT_EQ(v.number(kFirstAreaSector, 128, 4), 0U);
    EXPECT_EQ(v.number(kFirstAreaSector, 132, 4), 0U);
}

/// The audio sectors of plain DSD have the fixed packets of "3 frames in 14 sectors", and the last sector has the dummy
/// frame, for each number of frames in the last group.
TEST(SacdImage, WritesTheFixedPacketsOfPlainDsd) {
    for (const u64 frames : {75U, 76U, 77U}) {
        SCOPED_TRACE(frames);
        Project p = test_project();
        Area& area = *p.discs[0].stereo;
        area.clips.resize(1);
        area.tracks.resize(1);
        area.clips[0].length = frames;
        area.tracks[0].length = frames;
        ImageReport report;
        const auto bytes = image_bytes(p, {}, report);
        const ImageView v(bytes);
        const u32 first = report.stereo.first_audio;
        const u32 last = report.stereo.last_audio;
        // The sectors of the frames, then the sector or the part of a sector with the dummy frame.
        EXPECT_EQ(last - first, frames * 14 / 3);
        for (u32 s = first; s <= last; ++s) {
            const u32 place = (s - first) % 14;
            const bool dummy = s == last;
            const u32 frame = (s - first) / 14 * 3 + (place + 4) / 5;
            // A supplementary data packet, then the audio. Three sectors of a group have a frame start.
            const bool starts = place == 0 || place == 4 || place == 9;
            const u32 before = place == 0 ? 0 : (place == 4 ? 1344 : 672);
            const u32 packets = starts && before > 0 ? 3 : 2;
            const u32 head = 1 + 2 * packets + (starts ? 3 : 0);
            ASSERT_EQ(v.number(s, 0, 1), packets << 5U | (starts ? 4U : 0U)) << "sector " << s;
            ASSERT_EQ(v.number(s, 1, 2), 3U << 11U | (32 - head));
            const u32 type = dummy ? 7 : 2;
            if (!starts) {
                ASSERT_EQ(v.number(s, 3, 2), 2U << 11U | 2016U);
                continue;
            }
            if (before > 0) {
                ASSERT_EQ(v.number(s, 3, 2), 2U << 11U | before);
            }
            ASSERT_EQ(v.number(s, 2 * packets - 1, 2), 0x8000U | type << 11U | (2016 - before));
            if (dummy) {
                ASSERT_EQ(v.number(s, 2 * packets + 1, 3), 0xFFFFFFU);
            } else {
                ASSERT_EQ(v.time(s, 2 * packets + 1), frame);
            }
        }
        // The track ends in the last sector, which holds its last supplementary data packet.
        EXPECT_EQ(v.number(kFirstAreaSector + 1, 1028, 4), last - first + 1);
    }
}

/// The access list of a DST area gives the first sector of each step of frames, and an estimate that is never after
/// the frame. The byte rate is the highest rate of 15 frames.
TEST(SacdImage, WritesTheAccessListOfADstArea) {
    Project p = test_project();
    ImageOptions options;
    u32 seed = 1;
    options.stereo_dst = [&seed](std::span<const u8>, u32) -> Result<std::vector<u8>> {
        /// Gives a frame of 100 to 9,108 bytes whose first bit marks it as coded.
        seed = seed * 1'103'515'245U + 12'345U;
        return std::vector<u8>(100 + (seed >> 16U) % 9'009U, 0x80);
    };
    ImageReport report;
    const auto bytes = image_bytes(p, options, report);
    const ImageView v(bytes);
    const u32 toc = kFirstAreaSector;
    EXPECT_EQ(v.number(toc, 21, 1), 0U);
    EXPECT_EQ(v.number(toc, 132, 2), 5U);
    EXPECT_EQ(v.number(toc, 128, 2), 37U);
    EXPECT_EQ(v.text(toc + 5, 0, 8), "SACD_ACC");
    EXPECT_EQ(v.text(toc + 37, 0, 8), "SACDTTxt");

    // The start sector of each frame, from the frame records of the audio sectors.
    std::vector<u32> starts;
    for (u32 s = report.stereo.first_audio; s <= report.stereo.last_audio; ++s) {
        const u32 head = v.number(s, 0, 1);
        ASSERT_EQ(head & 1U, 1U);
        const u32 packets = head >> 5U;
        ASSERT_GE(packets, 1U);
        for (u32 k = 0; k < packets; ++k) {
            const u32 length = v.number(s, 1 + 2 * k, 2) & 0x7FFU;
            ASSERT_GE(length, 1U);
            ASSERT_LE(length, 2045U);
        }
        for (u32 r = 0; r < (head >> 2U & 7U); ++r) {
            ASSERT_EQ(v.time(s, 1 + 2 * packets + 4 * r), starts.size());
            ASSERT_LE(v.number(s, 4 + 2 * packets + 4 * r, 1) >> 2U, 7U);
            starts.push_back(s);
        }
    }
    ASSERT_EQ(starts.size(), 180U);

    const u32 acc = toc + 5;
    const u32 entries = v.number(acc, 8, 2);
    const u32 step = v.number(acc, 10, 1);
    ASSERT_EQ(step, 10U);
    ASSERT_EQ(entries, 18U);
    for (u32 f = 0; f < 180; ++f) {
        const u32 n = f / step;
        const u32 entry = v.number(acc, 16 + 5 * n + 2, 3);
        const u32 next = n + 1 < entries ? v.number(acc, 16 + 5 * (n + 1) + 2, 3) : report.stereo.last_audio;
        const u32 margin = v.number(acc, 16 + 5 * n, 2);
        ASSERT_EQ(margin & 0x8000U, 0U);
        if (f % step == 0) {
            EXPECT_EQ(entry, starts[f]);
        }
        const u32 estimate = entry + f % step * (next - entry) / step;
        EXPECT_LE(std::max(entry, estimate - std::min(margin, estimate)), starts[f]) << "frame " << f;
    }

    u32 most = 0;
    for (usize f = 0; f + 15 < starts.size(); ++f) {
        most = std::max(most, starts[f + 15] - starts[f]);
    }
    EXPECT_EQ(v.number(toc, 16, 4), most * 2048 * 5);
    EXPECT_EQ(report.stereo.max_byte_rate, most * 2048 * 5);
}

/// Without a coder, the DST encoder of dc_dsp makes the frames of the multi-channel area, and of the stereo area when
/// the options ask for it. The decoder gives the same bits back.
TEST(SacdImage, CodesTheAreasWithTheDstEncoder) {
    Project p = test_project();
    p.discs[0].multichannel = test_multichannel(p, AreaKind::five);
    const ClipReadFn read = [](const Clip& clip, u32 channels) -> Result<std::vector<std::vector<u8>>> {
        /// Gives a repeated pattern that is not the same for each channel, so that the encoder can code it.
        std::vector<std::vector<u8>> out(channels,
                                         std::vector<u8>(static_cast<usize>(clip.length * kFrameBytes), 0x69));
        for (u32 c = 0; c < channels; ++c) {
            for (usize k = c; k < out[c].size(); k += 3 + c) {
                out[c][k] = 0x96;
            }
        }
        return out;
    };
    ImageOptions options;
    options.encode_stereo = true;
    fs::MemorySink sink(kImageSector);
    auto r = write_sacd_image(p, p.discs[0], read, sink, options);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().stereo.dst);
    EXPECT_TRUE(r.value().multichannel.dst);
    EXPECT_FALSE(r.value().multichannel.over_byte_rate);
    EXPECT_LT(r.value().multichannel.frame_bytes, 180U * 5U * kFrameBytes / 2);

    fs::MemorySource source(sink.take(), kImageSector);
    auto disc = fs::read_sacd(source);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const auto& area = *disc.value().multichannel;
    auto frames = fs::read_sacd_frames(source, disc.value(), area, 0, 180);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 180U);
    dsp::DstDecoder decoder(5);
    std::vector<u8> plain(decoder.output_bytes());
    const auto clip = read(p.discs[0].multichannel->clips[0], 5).value();
    for (const u32 f : {0U, 63U, 64U, 99U}) {
        ASSERT_TRUE(decoder.decode(frames.value()[f].bytes, plain).ok());
        for (u32 c = 0; c < 5; ++c) {
            for (usize k = 0; k < kFrameBytes; ++k) {
                ASSERT_EQ(plain[k * 5 + c], clip[c][f * static_cast<usize>(kFrameBytes) + k]) << f << " " << c;
            }
        }
    }
}

/// A track without some channel groups gets their mute flags and silence in those channels, but not the other track.
TEST(SacdImage, MutesTheChannelsThatATrackDoesNotHave) {
    Project p = test_project();
    Area mc = test_multichannel(p, AreaKind::six);
    mc.tracks[0].groups = {true, true, false, false};
    mc.tracks[1].groups = {true, true, true, false};
    p.discs[0].multichannel = mc;
    ImageOptions options;
    options.multichannel_dst = plain_dst();
    ImageReport report;
    const auto bytes = image_bytes(p, options, report);
    const ImageView v(bytes);
    const u32 toc = report.multichannel.toc_sector;
    EXPECT_EQ(v.number(toc + 2, 1031, 1), 0x60U);
    EXPECT_EQ(v.number(toc + 2, 1035, 1), 0x40U);
    EXPECT_EQ(v.number(toc, 34, 1), 5U);
    EXPECT_EQ(v.number(toc, 35, 1), 0x10U);
    // Six channels of plain DSD in DST frames are more than a player can read.
    EXPECT_TRUE(report.multichannel.over_byte_rate);

    fs::MemorySource source(bytes, kImageSector);
    auto disc = fs::read_sacd(source);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const auto& area = *disc.value().multichannel;
    const auto one = fs::read_sacd_track(source, disc.value(), area, area.tracks[0]);
    const auto two = fs::read_sacd_track(source, disc.value(), area, area.tracks[1]);
    ASSERT_TRUE(one.ok() && two.ok());
    const std::vector<u8> silence(100 * static_cast<usize>(kFrameBytes), formats::kDsdSilence);
    EXPECT_EQ(one.value().channels[2], silence);
    EXPECT_EQ(one.value().channels[3], silence);
    EXPECT_EQ(one.value().channels[4], expected_channel(mc, 4, 0, 100));
    EXPECT_EQ(two.value().channels[2], expected_channel(mc, 2, 100, 80));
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
    EXPECT_EQ(encode_sacd_text("two\nlines", CharacterSet::latin1).error().code, ErrorCode::unsupported);
    EXPECT_EQ(encode_sacd_text("\x7f", CharacterSet::ascii).error().code, ErrorCode::unsupported);
    EXPECT_EQ(encode_sacd_text("\x1b", CharacterSet::latin1_escape).value(), "\x1b");
    EXPECT_EQ(encode_sacd_text("x", CharacterSet::none).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::sacd
