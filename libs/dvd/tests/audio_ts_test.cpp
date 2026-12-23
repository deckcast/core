// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/audio_ts.hpp>
#include <deckcast/dvd/dvd_audio_channels.hpp>
#include <deckcast/dvd/program_stream.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using dc::s32;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;
using dc::dvd::DvdAudioFormat;
using dc::dvd::DvdAudioGroup;

/// Gives a test sample: a value that differs for each sample, channel and track, in the range of the bits.
s32 sample_value(usize track, u64 index, u32 channel, u32 bits) {
    const auto v = static_cast<s32>((index * 7919 + channel * 104'729 + track * 1'299'709) % 65'536) - 32'768;
    return bits == 24 ? v * 256 + static_cast<s32>(index % 256) : v;
}

/// Gives the bits of a channel of a format: the bits of group 2 for a channel of group 2.
u32 channel_bits(const DvdAudioFormat& format, u32 channel) {
    if (!format.assignment || format.bits2 == 0) {
        return format.bits;
    }
    return channel < dc::dvd::channel_assignment(*format.assignment)->group1.size() ? format.bits : format.bits2;
}

/// Makes a read function that gives sample_value() for each track and counts the samples.
dc::dvd::DvdAudioReadFn make_reader(const std::vector<DvdAudioGroup>& groups) {
    auto positions = std::make_shared<std::vector<std::vector<u64>>>();
    for (const auto& g : groups) {
        positions->emplace_back(g.tracks.size(), 0);
    }
    /// Fills out with the next sample frames of the track.
    return [groups, positions](usize group, usize track, std::span<s32> out) -> dc::Result<void> {
        const u32 ch = groups[group].format.channels;
        u64& at = (*positions)[group][track];
        for (usize i = 0; i < out.size(); ++i) {
            const auto c = static_cast<u32>(i % ch);
            out[i] = sample_value(track, at + i / ch, c, channel_bits(groups[group].format, c));
        }
        at += out.size() / ch;
        return {};
    };
}

/// Reads a whole file.
std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

/// Gives the 32-bit big-endian number at p.
u64 get32(const u8* p) {
    return (u64{p[0]} << 24) | (u64{p[1]} << 16) | (u64{p[2]} << 8) | p[3];
}

/// Gives an empty test folder.
std::filesystem::path test_folder(const std::string& name) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_dvd_audio_ts_test" / name;
    std::filesystem::remove_all(dir);
    return dir;
}

/// Writes the groups, reads the AOB files back and checks every sample of every track, then the padding.
void expect_round_trip(const DvdAudioFormat& format, const std::vector<u64>& lengths) {
    DvdAudioGroup group{format, {}};
    for (const u64 n : lengths) {
        group.tracks.push_back({n, "t"});
    }
    const std::vector<DvdAudioGroup> groups{group};
    const auto dir =
        test_folder("round" + std::to_string(format.sample_rate) + "_" + std::to_string(format.bits) + "_" +
                    std::to_string(format.channels) + "_" + std::to_string(format.assignment.value_or(99)) + "_" +
                    std::to_string(format.sample_rate2) + "_" + std::to_string(static_cast<int>(format.sample_order)));
    const auto report = dc::dvd::write_audio_ts(dir, groups, make_reader(groups));
    ASSERT_TRUE(report) << report.error().message;
    const auto aob = read_file(dir / "ATS_01_1.AOB");
    const auto audio = dc::dvd::read_aob_lpcm(aob, format.sample_order);
    ASSERT_TRUE(audio) << audio.error().message;
    EXPECT_EQ(audio.value().format, format);
    EXPECT_EQ(audio.value().first_pts, dc::dvd::kDvdAudioFirstPts);
    // The expected samples of the title. A half-rate group 2 keeps the sample of each even frame of the title.
    std::vector<s32> want;
    for (usize t = 0; t < lengths.size(); ++t) {
        for (u64 s = 0; s < lengths[t]; ++s) {
            for (u32 c = 0; c < format.channels; ++c) {
                want.push_back(sample_value(t, s, c, channel_bits(format, c)));
            }
        }
    }
    const usize real = want.size();
    want.resize(audio.value().samples.size(), 0);
    if (format.sample_rate2 != 0) {
        const usize ch1 = dc::dvd::channel_assignment(*format.assignment)->group1.size();
        for (usize f = 1; f * format.channels < want.size(); f += 2) {
            for (usize c = ch1; c < format.channels; ++c) {
                want[f * format.channels + c] = want[(f - 1) * format.channels + c];
            }
        }
    }
    usize i = 0;
    for (; i < real; ++i) {
        ASSERT_LT(i, audio.value().samples.size());
        ASSERT_EQ(audio.value().samples[i], want[i]) << "sample frame " << i / format.channels;
    }
    const u64 frame = dc::dvd::dvd_audio_frame_samples(format.sample_rate) * format.channels;
    EXPECT_EQ(audio.value().samples.size() % frame, 0U);
    EXPECT_LT(audio.value().samples.size() - i, frame + 4 * format.channels);
    for (; i < audio.value().samples.size(); ++i) {
        EXPECT_EQ(audio.value().samples[i], want[i]);  // Zero padding, with the held group 2 sample at half rate.
    }
}

/// The frame sizes, the rate codes and the valid formats follow the note.
TEST(AudioTs, Formats) {
    EXPECT_EQ(dc::dvd::dvd_audio_frame_samples(44'100), 40U);
    EXPECT_EQ(dc::dvd::dvd_audio_frame_samples(96'000), 80U);
    EXPECT_EQ(dc::dvd::dvd_audio_frame_samples(176'400), 160U);
    EXPECT_EQ(dc::dvd::dvd_audio_frame_bytes({48'000, 24, 2}), 240U);
    EXPECT_EQ(dc::dvd::dvd_audio_bytes_per_second({44'100, 16, 2}), 176'400U);
    EXPECT_EQ(dc::dvd::dvd_audio_rate_code(88'200), 9);
    EXPECT_EQ(dc::dvd::dvd_audio_rate_code(192'000), 2);
    EXPECT_EQ(dc::dvd::dvd_audio_rate_code(32'000), 15);
    EXPECT_TRUE(dc::dvd::is_valid_dvd_audio_format({192'000, 24, 2}));
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({48'000, 20, 2}));
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({48'000, 16, 6}));
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({32'000, 16, 2}));
    // Surround: 5.1 (code 17) at 96 kHz 24 bits with group 2 at 48 kHz 16 bits is 9.216 Mbit/s.
    const DvdAudioFormat five_one{96'000, 24, 6, 17, 48'000, 16};
    EXPECT_TRUE(dc::dvd::is_valid_dvd_audio_format(five_one));
    EXPECT_EQ(dc::dvd::dvd_audio_bytes_per_second(five_one), 9'216'000U / 8);
    EXPECT_EQ(dc::dvd::dvd_audio_frame_bytes(five_one), (80U * 3 * 3) + (40U * 3 * 2));
    EXPECT_TRUE(dc::dvd::is_valid_dvd_audio_format({48'000, 24, 6, 17, 0, 0}));
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({96'000, 24, 6, 17, 0, 0}));      // 13.8 Mbit/s.
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({48'000, 24, 5, 17, 0, 0}));      // Wrong channels.
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({48'000, 24, 6, 21, 0, 0}));      // No such code.
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({48'000, 24, 6, 17, 0, 20}));     // 20 bits.
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({48'000, 24, 2, 1, 48'000, 0}));  // No group 2.
    EXPECT_FALSE(dc::dvd::is_valid_dvd_audio_format({48'000, 24, 2, std::nullopt, 0, 16}));
}

/// 16-bit stereo at 44.1 kHz comes back sample for sample, over track and pack boundaries.
TEST(AudioTs, RoundTrip16Bit) {
    expect_round_trip({44'100, 16, 2}, {10'000, 7'331});
}

/// 24-bit stereo at 96 kHz comes back sample for sample, with an odd track length (a sample pair that spans tracks).
TEST(AudioTs, RoundTrip24Bit) {
    expect_round_trip({96'000, 24, 2}, {9'999, 5'001});
}

/// 24-bit mono at 192 kHz comes back sample for sample.
TEST(AudioTs, RoundTripMono) {
    expect_round_trip({192'000, 24, 1}, {12'345});
}

/// 5.1 at 48 kHz 24 bits (both groups at the same rate) comes back sample for sample, in both sample orders.
TEST(AudioTs, RoundTripSurround) {
    expect_round_trip({48'000, 24, 6, 17, 0, 0}, {4'001, 3'000});
    expect_round_trip({48'000, 24, 6, 17, 0, 0, dc::dvd::DvdAudioSampleOrder::channel_groups}, {4'001, 3'000});
    expect_round_trip({48'000, 16, 5, 9, 0, 0}, {3'001});
}

/// L R C at 96 kHz 24 bits with LFE Ls Rs at 48 kHz 16 bits: group 1 comes back exactly, group 2 keeps the sample
/// of each even frame.
TEST(AudioTs, RoundTripHalfRateGroup) {
    expect_round_trip({96'000, 24, 6, 17, 48'000, 16}, {5'003, 4'002});
    expect_round_trip({96'000, 24, 6, 17, 48'000, 16, dc::dvd::DvdAudioSampleOrder::channel_groups}, {5'003});
}

/// Quadraphonic (L R | Ls Rs, code 3) at 44.1 kHz 16 bits comes back sample for sample.
TEST(AudioTs, RoundTripQuad16Bit) {
    expect_round_trip({44'100, 16, 4, 3, 0, 0}, {3'333});
}

/// The LPCM header and the IFO records of a surround group hold both groups and the assignment, and the first unit
/// follows the order of the patent: the pair of group 1, the pair of group 2, the pair of group 1.
TEST(AudioTs, SurroundLayout) {
    const DvdAudioFormat format{96'000, 24, 6, 17, 48'000, 16, dc::dvd::DvdAudioSampleOrder::channel_groups};
    const std::vector<DvdAudioGroup> groups{{format, {{1'000, "a"}}}};
    const auto dir = test_folder("surround");
    /// Gives frame f channel c the value (f + 1) * 0x10000 + (c + 1) * 0x100 + 0x55 for group 1, and
    /// (f + 1) * 0x100 + c + 1 for group 2.
    const auto value = [](u64 f, usize c) -> s32 {
        return c < 3 ? static_cast<s32>((f + 1) * 0x10000 + (c + 1) * 0x100 + 0x55)
                     : static_cast<s32>((f + 1) * 0x100 + c + 1);
    };
    auto at = std::make_shared<u64>(0);
    /// Fills out with value() for each channel of the next sample frames.
    const dc::dvd::DvdAudioReadFn read = [at, value](usize, usize, std::span<s32> out) -> dc::Result<void> {
        for (usize i = 0; i < out.size(); ++i) {
            out[i] = value(*at + i / 6, i % 6);
        }
        *at += out.size() / 6;
        return {};
    };
    ASSERT_TRUE(dc::dvd::write_audio_ts(dir, groups, read));
    const auto aob = read_file(dir / "ATS_01_1.AOB");
    const u8* p = aob.data();
    const usize sub = 14 + 18 + 17;  // Pack header, system header, PES header with PTS and P-STD.
    ASSERT_EQ(p[sub], 0xa0);
    EXPECT_EQ(p[sub + 6], 0x00);  // No mix table bit for surround.
    EXPECT_EQ(p[sub + 7], 0x20);  // 24 bits, then 16 bits.
    EXPECT_EQ(p[sub + 8], 0x10);  // 96 kHz, then 48 kHz.
    EXPECT_EQ(p[sub + 10], 17);
    const u8* d = p + sub + 4 + 11;
    // Group 1, frames 0 and 1: three 16-bit words each, then six low bytes.
    const std::vector<u8> g1{0x01, 0x01, 0x01, 0x02, 0x01, 0x03, 0x02, 0x01, 0x02,
                             0x02, 0x02, 0x03, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55};
    // Group 2, frames 0 and 2: three 16-bit words each.
    const std::vector<u8> g2{0x01, 0x04, 0x01, 0x05, 0x01, 0x06, 0x03, 0x04, 0x03, 0x05, 0x03, 0x06};
    EXPECT_EQ(std::vector<u8>(d, d + 18), g1);
    EXPECT_EQ(std::vector<u8>(d + 18, d + 30), g2);
    EXPECT_EQ(d[30], 0x03);  // Group 1 continues with frame 2.
    EXPECT_EQ(d[31], 0x01);
    const auto ats = read_file(dir / "ATS_01_0.IFO");
    EXPECT_EQ(ats[256 + 2], 0x20);
    EXPECT_EQ(ats[256 + 3], 0x10);
    EXPECT_EQ(ats[256 + 4], 17);
    EXPECT_EQ(ats[2048 + 8], 0x81);
    EXPECT_EQ(ats[2048 + 9], 0x01);            // More than two channels.
    EXPECT_EQ(ats[2048 + 16 + 16 + 1], 0x00);  // No mix table bit in the track record.
    const auto pp = read_file(dir / "AUDIO_PP.IFO");
    EXPECT_EQ(pp[16 + 17], 0x20);
    EXPECT_EQ(pp[16 + 18], 0x10);
    EXPECT_EQ(pp[16 + 19], 17);
}

/// Gives the first audio bytes of a one-track title with the marked samples of the dvda-author study: the high byte
/// 10h × (channel + 1), the frame number in the next byte, and C0h + channel in the low byte of 24-bit samples.
std::vector<u8> marked_unit(const DvdAudioFormat& format, const std::string& name, dc::usize n) {
    const std::vector<DvdAudioGroup> groups{{format, {{480, "a"}}}};
    const auto dir = test_folder(name);
    auto at = std::make_shared<u64>(0);
    const u32 ch = format.channels;
    /// Fills out with the marked samples of the next frames.
    const dc::dvd::DvdAudioReadFn read = [at, ch, format](usize, usize, std::span<s32> out) -> dc::Result<void> {
        for (usize i = 0; i < out.size(); ++i) {
            const auto c = static_cast<u32>(i % ch);
            const u64 f = *at + i / ch;
            const auto v16 = static_cast<s32>(((0x10 * (c + 1)) << 8) | (f & 0xff));
            out[i] = format.bits == 24 ? (v16 << 8) | static_cast<s32>(0xc0 + c) : v16;
        }
        *at += out.size() / ch;
        return {};
    };
    EXPECT_TRUE(dc::dvd::write_audio_ts(dir, groups, read));
    const auto aob = read_file(dir / "ATS_01_1.AOB");
    const usize data = 14 + 18 + 17 + 4 + 11;
    return {aob.begin() + static_cast<std::ptrdiff_t>(data), aob.begin() + static_cast<std::ptrdiff_t>(data + n)};
}

/// The dvda-author order gives the bytes that dvda-author writes for 16-bit and 24-bit 5.1 and 16-bit 5.0 (seen in
/// its output files).
TEST(AudioTs, DvdaAuthorOrder) {
    EXPECT_EQ(marked_unit({48'000, 16, 6, 17, 0, 0}, "order16", 24),
              (std::vector<u8>{0x40, 0x00, 0x50, 0x00, 0x60, 0x00, 0x40, 0x01, 0x50, 0x01, 0x60, 0x01,
                               0x10, 0x00, 0x20, 0x00, 0x30, 0x00, 0x10, 0x01, 0x20, 0x01, 0x30, 0x01}));
    EXPECT_EQ(marked_unit({48'000, 24, 6, 17, 0, 0}, "order24", 36),
              (std::vector<u8>{0x30, 0x00, 0x40, 0x00, 0x50, 0x00, 0x60, 0x00, 0x30, 0x01, 0x40, 0x01,
                               0x50, 0x01, 0x60, 0x01, 0xc2, 0xc3, 0xc4, 0xc5, 0xc2, 0xc3, 0xc4, 0xc5,
                               0x10, 0x00, 0x20, 0x00, 0x10, 0x01, 0x20, 0x01, 0xc0, 0xc1, 0xc0, 0xc1}));
    EXPECT_EQ(marked_unit({48'000, 16, 5, 19, 0, 0}, "order5", 20),
              (std::vector<u8>{0x40, 0x00, 0x50, 0x00, 0x40, 0x01, 0x50, 0x01, 0x10, 0x00,
                               0x20, 0x00, 0x30, 0x00, 0x10, 0x01, 0x20, 0x01, 0x30, 0x01}));
}

/// The first pack has the system header, the P-STD field, the PTS 585 and an 11-byte LPCM header; the next packs
/// have an 8-byte header; each pack is 2048 bytes with a continuity counter that counts.
TEST(AudioTs, PackLayout) {
    const std::vector<DvdAudioGroup> groups{{{48'000, 24, 2}, {{20'000, "a"}}}};
    const auto dir = test_folder("packs");
    ASSERT_TRUE(dc::dvd::write_audio_ts(dir, groups, make_reader(groups)));
    const auto aob = read_file(dir / "ATS_01_1.AOB");
    ASSERT_EQ(aob.size() % 2048, 0U);
    const u8* p = aob.data();
    EXPECT_EQ(get32(p), 0x000001baU);
    EXPECT_EQ(get32(p + 14), 0x000001bbU);
    const u8* pes = p + 14 + 18;
    EXPECT_EQ(get32(pes), 0x000001bdU);
    EXPECT_EQ(pes[7], 0x81);  // PTS and extension.
    EXPECT_EQ(pes[8], 8);
    EXPECT_EQ(pes[14], 0x1e);
    EXPECT_EQ(pes[15], 0x60);
    EXPECT_EQ(pes[16], 0x0a);
    const u8* sub = pes + 17;
    EXPECT_EQ(sub[0], 0xa0);
    EXPECT_EQ(sub[1], 0);
    EXPECT_EQ(sub[3], 11);
    EXPECT_EQ(sub[4] * 256 + sub[5], 10);  // The first frame starts right after the header.
    EXPECT_EQ(sub[6], 0x10);
    EXPECT_EQ(sub[7], 0x2f);
    EXPECT_EQ(sub[8], 0x0f);
    EXPECT_EQ(sub[10], 1);
    EXPECT_EQ(sub[11], 0x80);
    const u8* q = p + 2048;
    EXPECT_EQ(get32(q + 14), 0x000001bdU);
    EXPECT_EQ(q[14 + 9 + q[14 + 8] + 1], 1);  // The continuity counter.
    EXPECT_EQ(q[14 + 9 + q[14 + 8] + 3], 8);
    // The SCR of the second pack is one step of 43885 (27 MHz).
    const u64 base = ((u64{q[4]} & 0x38) << 27) | ((u64{q[4]} & 0x03) << 28) | (u64{q[5]} << 20) |
                     ((u64{q[6]} & 0xf8) << 12) | ((u64{q[6]} & 0x03) << 13) | (u64{q[7]} << 5) | (q[8] >> 3);
    const u64 ext = ((u64{q[8]} & 0x03) << 7) | (q[9] >> 1);
    EXPECT_EQ(base * 300 + ext, 43'885U);
}

/// The IFO files have their identifiers and sizes, the files come in disc order, and AUDIO_PP.IFO holds the absolute
/// sectors of the tracks.
TEST(AudioTs, IfoFiles) {
    const std::vector<DvdAudioGroup> groups{{{48'000, 16, 2}, {{30'000, "a"}, {20'000, "b"}}},
                                            {{96'000, 24, 2}, {{5'000, "c"}}}};
    const auto dir = test_folder("ifo");
    const auto report = dc::dvd::write_audio_ts(dir, groups, make_reader(groups), 1000);
    ASSERT_TRUE(report) << report.error().message;
    std::vector<std::string> names;
    u64 sectors = 0;
    for (const auto& f : report.value().files) {
        names.push_back(f.name);
        EXPECT_EQ(std::filesystem::file_size(dir / f.name), f.sectors * 2048) << f.name;
        sectors += f.sectors;
    }
    EXPECT_EQ(names,
              (std::vector<std::string>{"AUDIO_PP.IFO", "AUDIO_TS.IFO", "AUDIO_TS.BUP", "ATS_01_0.IFO", "ATS_01_1.AOB",
                                        "ATS_01_0.BUP", "ATS_02_0.IFO", "ATS_02_1.AOB", "ATS_02_0.BUP"}));
    EXPECT_EQ(report.value().sectors, sectors);

    const auto samg = read_file(dir / "AUDIO_PP.IFO");
    ASSERT_EQ(samg.size(), 131'072U);
    EXPECT_EQ(std::string(samg.begin(), samg.begin() + 12), "DVDAUDIOSAPP");
    EXPECT_EQ(samg[13], 3);
    EXPECT_EQ(std::memcmp(samg.data(), samg.data() + 16'384, 16'384), 0);
    const auto& tracks = report.value().tracks;
    ASSERT_EQ(tracks.size(), 2U);
    EXPECT_EQ(tracks[0][0].first_pts, 585U);
    EXPECT_EQ(tracks[0][1].first_pts, 585U + 30'000U * 90'000U / 48'000U);
    EXPECT_EQ(tracks[0][1].length_pts, 20'000U * 90'000U / 48'000U);
    const u64 aob1 = 1000 + 64 + 3 + 3 + 2;
    EXPECT_EQ(get32(samg.data() + 16 + 40), aob1);
    EXPECT_EQ(get32(samg.data() + 16 + 52 + 40), aob1 + tracks[0][1].first_sector);
    EXPECT_EQ(get32(samg.data() + 16 + 52 + 48), aob1 + tracks[0][1].last_sector);
    const u64 aob2 = aob1 + report.value().files[4].sectors + 2 + 2;
    EXPECT_EQ(get32(samg.data() + 16 + 104 + 40), aob2);
    EXPECT_EQ(samg[16 + 104 + 2], 2);
    EXPECT_EQ(samg[16 + 104 + 18], 0x1f);

    // A new first sector moves the sectors of AUDIO_PP.IFO only.
    ASSERT_TRUE(dc::dvd::write_audio_pp(dir, groups, report.value(), 2000));
    const auto moved = read_file(dir / "AUDIO_PP.IFO");
    EXPECT_EQ(get32(moved.data() + 16 + 40), aob1 + 1000);
    EXPECT_EQ(get32(moved.data() + 16 + 104 + 40), aob2 + 1000);
    EXPECT_EQ(get32(moved.data() + 16 + 4), get32(samg.data() + 16 + 4));
    EXPECT_FALSE(dc::dvd::write_audio_pp(dir, {}, report.value(), 0));

    const auto amg = read_file(dir / "AUDIO_TS.IFO");
    EXPECT_EQ(std::string(amg.begin(), amg.begin() + 12), "DVDAUDIO-AMG");
    EXPECT_EQ(amg[2048 + 1], 2);
    EXPECT_EQ(get32(amg.data() + 2048 + 4 + 14 + 10), 6 + 2 + report.value().files[4].sectors + 2);
    EXPECT_EQ(read_file(dir / "AUDIO_TS.BUP"), amg);

    const auto ats = read_file(dir / "ATS_01_0.IFO");
    EXPECT_EQ(std::string(ats.begin(), ats.begin() + 12), "DVDAUDIO-ATS");
    EXPECT_EQ(ats[256 + 2], 0x0f);
    EXPECT_EQ(ats[256 + 3], 0x0f);
    EXPECT_EQ(ats[2048 + 16 + 2], 2);
    // The title record: a 16-byte header with the place of the track records (16) at 10 and of the sector records at
    // 12, then the 20-byte track records, then the 12-byte sector records.
    const u8* title = ats.data() + 2048 + 16;
    EXPECT_EQ(title[10] * 256 + title[11], 16);
    EXPECT_EQ(title[12] * 256 + title[13], 16 + 20 * 2);
    EXPECT_EQ(title[14] * 256 + title[15], 0);
    EXPECT_EQ(title[16], 0xc0);
    EXPECT_EQ(title[16 + 4], 1);
    EXPECT_EQ(get32(title + 16 + 6), 585U);
    EXPECT_EQ(title[16 + 20 + 4], 2);
    EXPECT_EQ(get32(title + 16 + 20 + 6), tracks[0][1].first_pts);
    const u8* records = title + 16 + 20 * 2;
    EXPECT_EQ(get32(records + 4), 0U);
    EXPECT_EQ(get32(records + 12 + 4), tracks[0][1].first_sector);
    EXPECT_EQ(get32(records + 12 + 8), tracks[0][1].last_sector);
    EXPECT_EQ(get32(ats.data() + 2048 + 4), 16U + 16U + 20U * 2U + 12U * 2U - 1U);
    EXPECT_EQ(read_file(dir / "ATS_01_0.BUP"), ats);
}

/// The writer refuses no groups, too many groups, an empty group, an empty track and an invalid format, and stops
/// when it is cancelled.
TEST(AudioTs, Refusals) {
    const auto dir = test_folder("refuse");
    const auto reader = make_reader({});
    /// Writes groups and gives the error code.
    const auto code = [&](const std::vector<DvdAudioGroup>& groups, const std::atomic<bool>* cancel = nullptr) {
        const auto r = dc::dvd::write_audio_ts(dir, groups, make_reader(groups), 0, {}, cancel);
        return r ? dc::ErrorCode::internal : r.error().code;
    };
    EXPECT_EQ(code({}), dc::ErrorCode::invalid_argument);
    EXPECT_EQ(code(std::vector<DvdAudioGroup>(10, {{}, {{100, ""}}})), dc::ErrorCode::invalid_argument);
    EXPECT_EQ(code({{{}, {}}}), dc::ErrorCode::invalid_argument);
    EXPECT_EQ(code({{{}, {{0, ""}}}}), dc::ErrorCode::invalid_argument);
    EXPECT_EQ(code({{{48'000, 20, 2}, {{100, ""}}}}), dc::ErrorCode::invalid_argument);
    EXPECT_EQ(code({{{}, std::vector<dc::dvd::DvdAudioTrack>(60, {100, ""})},
                    {{}, std::vector<dc::dvd::DvdAudioTrack>(60, {100, ""})}}),
              dc::ErrorCode::invalid_argument);
    const std::atomic<bool> cancel{true};
    EXPECT_EQ(code({{{}, {{100, ""}}}}, &cancel), dc::ErrorCode::conflict);
}

/// The reader refuses bytes that are not packs and AOB data with MLP.
TEST(AudioTs, ReaderRefusals) {
    EXPECT_FALSE(dc::dvd::read_aob_lpcm(std::vector<u8>(100, 0)));
    dc::dvd::PrivatePackOptions options;
    options.substream_header = {0xa1, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0};
    const auto packs = dc::dvd::private_stream_packs(std::vector<u8>(100, 0), options);
    const auto r = dc::dvd::read_aob_lpcm(std::span<const u8>(packs.front().data(), packs.front().size()));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, dc::ErrorCode::unsupported);
}

}  // namespace
