// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/dsd.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>

#include "bytes.hpp"

namespace {

using dc::ErrorCode;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;
using dc::formats::DsdAudio;
using dc::formats::DsdCompression;
using dc::formats::test::Bytes;

/// Makes DSD audio with a different byte pattern on each channel.
DsdAudio make_audio(usize channels, u64 samples) {
    DsdAudio audio;
    audio.samples = samples;
    for (usize c = 0; c < channels; ++c) {
        std::vector<u8> bytes(static_cast<usize>((samples + 7) / 8));
        for (usize i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<u8>((i * 37U + c * 101U + 11U) & 0xFFU);
        }
        audio.channels.push_back(std::move(bytes));
    }
    return audio;
}

/// Builds a stereo DSDIFF file with DST compression and the given frames.
std::vector<std::byte> dst_file(const std::vector<std::vector<int>>& frames) {
    Bytes dst;
    dst.text("FRTE").be(6, 8).be(frames.size(), 4).be(75, 2);
    for (const auto& f : frames) {
        dst.text("DSTF").be(f.size(), 8);
        for (const int v : f) {
            dst.raw({v});
        }
        if (f.size() % 2 != 0) {
            dst.raw({0});
        }
    }
    Bytes prop;
    prop.text("SND ");
    prop.text("FS  ").be(4, 8).be(dc::formats::kDsd64Rate, 4);
    prop.text("CHNL").be(10, 8).be(2, 2).text("SLFTSRGT");
    prop.text("CMPR").be(6, 8).text("DST ").raw({1, 'X'});
    Bytes body;
    body.text("DSD ");
    body.text("FVER").be(4, 8).be(0x01050000, 4);
    body.text("PROP").be(prop.get().size(), 8);
    for (const std::byte b : prop.get()) {
        body.raw({static_cast<int>(b)});
    }
    body.text("DST ").be(dst.get().size(), 8);
    for (const std::byte b : dst.get()) {
        body.raw({static_cast<int>(b)});
    }
    Bytes file;
    file.text("FRM8").be(body.get().size(), 8);
    for (const std::byte b : body.get()) {
        file.raw({static_cast<int>(b)});
    }
    return file.get();
}

/// Checks the bit reversal of DSF bytes.
TEST(Dsd, ReverseBitsSwapsTheOrder) {
    EXPECT_EQ(dc::formats::reverse_bits(0x01), 0x80);
    EXPECT_EQ(dc::formats::reverse_bits(0x69), 0x96);
    EXPECT_EQ(dc::formats::reverse_bits(0xF0), 0x0F);
    for (u32 b = 0; b < 256; ++b) {
        EXPECT_EQ(dc::formats::reverse_bits(dc::formats::reverse_bits(static_cast<u8>(b))), b);
    }
}

/// Checks that a DSF encode and decode keeps the bytes, for 1, 2 and 6 channels.
TEST(Dsd, DsfRoundTripKeepsTheBytes) {
    for (const usize channels : {1U, 2U, 6U}) {
        // 70000 samples: more than two 4096-byte blocks, and a part byte at the end.
        const DsdAudio audio = make_audio(channels, 70'003);
        auto bytes = dc::formats::encode_dsf(audio);
        ASSERT_TRUE(bytes.ok()) << bytes.error().message;
        auto info = dc::formats::probe_dsd(bytes.value());
        ASSERT_TRUE(info.ok()) << info.error().message;
        EXPECT_FALSE(info.value().dsdiff);
        EXPECT_EQ(info.value().channels, channels);
        EXPECT_EQ(info.value().samples, 70'003U);
        EXPECT_EQ(info.value().sample_rate, dc::formats::kDsd64Rate);
        EXPECT_EQ(info.value().dsf_channel_type, dc::formats::dsf_channel_type(channels));
        auto back = dc::formats::decode_dsf(bytes.value());
        ASSERT_TRUE(back.ok()) << back.error().message;
        EXPECT_EQ(back.value().samples, audio.samples);
        EXPECT_EQ(back.value().channels, audio.channels);
    }
}

/// Checks that DSF puts the first sample in bit 0.
TEST(Dsd, DsfStoresTheFirstSampleInBitZero) {
    DsdAudio audio;
    audio.samples = 8;
    audio.channels = {{0x80}};
    auto bytes = dc::formats::encode_dsf(audio);
    ASSERT_TRUE(bytes.ok());
    auto info = dc::formats::probe_dsd(bytes.value());
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(bytes.value()[static_cast<usize>(info.value().data_offset)], std::byte{0x01});
}

/// Checks that a DSDIFF encode and decode keeps the bytes, the rate and the channel IDs.
TEST(Dsd, DsdiffRoundTripKeepsTheBytesAndIds) {
    DsdAudio audio = make_audio(2, 12'345 * 8);
    audio.sample_rate = dc::formats::kDsd64Rate * 2;
    auto bytes = dc::formats::encode_dsdiff(audio);
    ASSERT_TRUE(bytes.ok()) << bytes.error().message;
    auto info = dc::formats::probe_dsd(bytes.value());
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_TRUE(info.value().dsdiff);
    EXPECT_EQ(info.value().compression, DsdCompression::none);
    EXPECT_EQ(info.value().sample_rate, dc::formats::kDsd64Rate * 2);
    auto back = dc::formats::decode_dsdiff(bytes.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().channels, audio.channels);
    EXPECT_EQ(back.value().samples, audio.samples);
    EXPECT_EQ(back.value().channel_ids, (std::vector<std::string>{"SLFT", "SRGT"}));
}

/// Checks that a probe reads the header from the start of a DSDIFF file, where the audio chunk goes past the bytes,
/// and that a decode of those bytes still fails.
TEST(Dsd, ProbeReadsTheStartOfADsdiffFile) {
    const DsdAudio audio = make_audio(2, 12'345 * 8);
    auto bytes = dc::formats::encode_dsdiff(audio);
    ASSERT_TRUE(bytes.ok());
    const std::vector<std::byte> head(bytes.value().begin(), bytes.value().begin() + 200);
    auto info = dc::formats::probe_dsd(head);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().samples, audio.samples);
    EXPECT_EQ(info.value().channels, 2U);
    EXPECT_FALSE(dc::formats::decode_dsdiff(head).ok());

    const auto dst = dst_file({{1, 2, 3}, {4, 5, 6, 7}});
    const std::vector<std::byte> dst_head(dst.begin(), dst.end() - 3);
    auto dst_info = dc::formats::probe_dsd(dst_head);
    ASSERT_TRUE(dst_info.ok()) << dst_info.error().message;
    EXPECT_EQ(dst_info.value().dst_frames, 2U);
    EXPECT_FALSE(dc::formats::read_dst_frames(dst_head).ok());
}

/// Checks that DSF and DSDIFF files written to disk read back the same.
TEST(Dsd, FilesRoundTripThroughDisk) {
    const DsdAudio audio = make_audio(2, 4096);
    const auto dsf = dc::formats::test::temp_file("dsd.dsf");
    const auto dff = dc::formats::test::temp_file("dsd.dff");
    ASSERT_TRUE(dc::formats::write_dsf(dsf, audio).ok());
    ASSERT_TRUE(dc::formats::write_dsdiff(dff, audio).ok());
    auto a = dc::formats::read_dsd(dsf);
    auto b = dc::formats::read_dsd(dff);
    ASSERT_TRUE(a.ok());
    ASSERT_TRUE(b.ok());
    EXPECT_EQ(a.value().channels, audio.channels);
    EXPECT_EQ(b.value().channels, audio.channels);
    std::filesystem::remove(dsf);
    std::filesystem::remove(dff);
}

/// Checks that a DST file gives its frames and its sample count, and refuses a plain decode.
TEST(Dsd, DstFramesComeOutWithoutADecode) {
    const auto file = dst_file({{1, 2, 3}, {4, 5, 6, 7}});
    auto info = dc::formats::probe_dsd(file);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().compression, DsdCompression::dst);
    EXPECT_EQ(info.value().dst_frames, 2U);
    EXPECT_EQ(info.value().samples, 2ULL * dc::formats::kDsd64Rate / 75);
    auto frames = dc::formats::read_dst_frames(file);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 2U);
    EXPECT_EQ(frames.value()[0].size(), 3U);
    EXPECT_EQ(frames.value()[1][3], std::byte{7});
    auto plain = dc::formats::decode_dsdiff(file);
    ASSERT_FALSE(plain.ok());
    EXPECT_EQ(plain.error().code, ErrorCode::unsupported);
}

/// Checks the errors for bad files, bad audio and cut files.
TEST(Dsd, BadInputGivesErrors) {
    const std::vector<std::byte> junk(64, std::byte{0x41});
    auto probe = dc::formats::probe_dsd(junk);
    ASSERT_FALSE(probe.ok());
    EXPECT_EQ(probe.error().code, ErrorCode::parse);

    DsdAudio none;
    EXPECT_EQ(dc::formats::encode_dsf(none).error().code, ErrorCode::invalid_argument);
    DsdAudio short_channel = make_audio(2, 64);
    short_channel.channels[1].pop_back();
    EXPECT_EQ(dc::formats::encode_dsdiff(short_channel).error().code, ErrorCode::invalid_argument);
    DsdAudio bad_rate = make_audio(1, 64);
    bad_rate.sample_rate = 44'100;
    EXPECT_EQ(dc::formats::encode_dsf(bad_rate).error().code, ErrorCode::invalid_argument);

    // A file cut in its data must not read past the end.
    auto bytes = dc::formats::encode_dsf(make_audio(2, 80'000));
    ASSERT_TRUE(bytes.ok());
    bytes.value().resize(bytes.value().size() / 2);
    EXPECT_FALSE(dc::formats::decode_dsf(bytes.value()).ok());
    auto dff = dc::formats::encode_dsdiff(make_audio(2, 80'000));
    ASSERT_TRUE(dff.ok());
    dff.value().resize(dff.value().size() / 2);
    EXPECT_FALSE(dc::formats::decode_dsdiff(dff.value()).ok());
    EXPECT_EQ(dc::formats::read_dst_frames(dc::formats::encode_dsf(make_audio(1, 8)).value()).error().code,
              ErrorCode::invalid_argument);
}

/// Checks that the markers, the title, the artist, the ID and the start time of an edited master read back.
TEST(Dsd, EditedMasterMetadataRoundTrip) {
    const DsdAudio audio = make_audio(2, dc::formats::sacd_frame_samples(dc::formats::kDsd64Rate) * 10);
    dc::formats::DsdiffMetadata meta;
    meta.title = "Rip. Tag. Mix. Sing. Cast.";
    meta.artist = "The DeckCast Band";
    meta.master_id = "DeckCast Dub 2026-12-12 0001";
    meta.start_time = 3ULL * 3600 * dc::formats::kDsd64Rate + 12345;  // Past one hour, to check the hours field.
    const u64 frame = dc::formats::sacd_frame_samples(dc::formats::kDsd64Rate);
    meta.markers = {{0, dc::formats::DsdMarkType::program_start, 0, 0, ""},
                    {0, dc::formats::DsdMarkType::track_start, 0, 0, "Signal Orange"},
                    {4 * frame, dc::formats::DsdMarkType::index, 0, 0, ""},
                    {6 * frame, dc::formats::DsdMarkType::track_start, 2, 1, "Laser Blue"}};
    auto bytes = dc::formats::encode_dsdiff(audio, meta);
    ASSERT_TRUE(bytes.ok()) << bytes.error().message;
    auto back = dc::formats::read_dsdiff_metadata(bytes.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().title, meta.title);
    EXPECT_EQ(back.value().artist, meta.artist);
    EXPECT_EQ(back.value().master_id, meta.master_id);
    EXPECT_EQ(back.value().start_time, meta.start_time);
    ASSERT_EQ(back.value().markers.size(), 4U);
    for (usize i = 0; i < 4; ++i) {
        EXPECT_EQ(back.value().markers[i].position, meta.markers[i].position);
        EXPECT_EQ(back.value().markers[i].type, meta.markers[i].type);
        EXPECT_EQ(back.value().markers[i].channel, meta.markers[i].channel);
        EXPECT_EQ(back.value().markers[i].flags, meta.markers[i].flags);
        EXPECT_EQ(back.value().markers[i].text, meta.markers[i].text);
    }
    // The audio is not changed by the metadata.
    auto audio_back = dc::formats::decode_dsdiff(bytes.value());
    ASSERT_TRUE(audio_back.ok());
    EXPECT_EQ(audio_back.value().channels, audio.channels);
}

/// Checks that a file without metadata gives empty metadata, and that bad markers are refused.
TEST(Dsd, MetadataEmptyAndErrors) {
    const DsdAudio audio = make_audio(2, 800);
    auto plain = dc::formats::encode_dsdiff(audio);
    ASSERT_TRUE(plain.ok());
    auto meta = dc::formats::read_dsdiff_metadata(plain.value());
    ASSERT_TRUE(meta.ok());
    EXPECT_TRUE(meta.value().empty());
    EXPECT_TRUE(dc::formats::read_dsdiff_metadata(dst_file({{1, 2}})).ok());
    EXPECT_EQ(dc::formats::read_dsdiff_metadata(dc::formats::encode_dsf(audio).value()).error().code,
              ErrorCode::invalid_argument);
    dc::formats::DsdiffMetadata late;
    late.markers = {{801, dc::formats::DsdMarkType::index, 0, 0, ""}};
    EXPECT_EQ(dc::formats::encode_dsdiff(audio, late).error().code, ErrorCode::invalid_argument);
    dc::formats::DsdiffMetadata channel;
    channel.markers = {{0, dc::formats::DsdMarkType::index, 3, 0, ""}};
    EXPECT_EQ(dc::formats::encode_dsdiff(audio, channel).error().code, ErrorCode::invalid_argument);
}

/// Gives the bytes of a file.
std::vector<std::byte> file_bytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(c.size());
    std::memcpy(out.data(), c.data(), c.size());
    return out;
}

/// Writes audio with a DsdFileWriter in parts of a size.
dc::Result<void> write_in_parts(const std::filesystem::path& file, dc::formats::DsdFileKind kind, const DsdAudio& audio,
                                usize part, const dc::formats::DsdiffMetadata& meta = {}) {
    dc::formats::DsdFileFormat format;
    format.kind = kind;
    format.channels = static_cast<u32>(audio.channels.size());
    format.start_time = meta.start_time;
    auto w = dc::formats::DsdFileWriter::create(file, format);
    if (!w.ok()) {
        return w.error();
    }
    const usize total = audio.channels.front().size();
    for (usize at = 0; at < total; at += part) {
        const usize n = std::min(part, total - at);
        std::vector<std::span<const u8>> parts;
        for (const auto& c : audio.channels) {
            parts.emplace_back(c.data() + at, n);
        }
        if (auto ok = w.value().write(parts); !ok.ok()) {
            return ok;
        }
    }
    return w.value().finish(meta);
}

/// Checks that the streaming writer gives the same file as the encoders, for DSF and DSDIFF, in parts of any
/// size, also with a part block at the end.
TEST(DsdFileWriter, SameBytesAsTheEncoders) {
    const auto file = dc::formats::test::temp_file("writer.dsd");
    for (const usize channels : {usize{1}, usize{2}, usize{6}}) {
        for (const u64 samples : {u64{8}, u64{4096 * 8}, u64{(4096 * 3 + 100) * 8}}) {
            const DsdAudio audio = make_audio(channels, samples);
            for (const usize part : {usize{1}, usize{777}, usize{4096}, usize{100000}}) {
                SCOPED_TRACE(std::to_string(channels) + " " + std::to_string(samples) + " " + std::to_string(part));
                ASSERT_TRUE(write_in_parts(file, dc::formats::DsdFileKind::dsf, audio, part).ok());
                EXPECT_EQ(file_bytes(file), dc::formats::encode_dsf(audio).value());
                ASSERT_TRUE(write_in_parts(file, dc::formats::DsdFileKind::dsdiff, audio, part).ok());
                EXPECT_EQ(file_bytes(file), dc::formats::encode_dsdiff(audio).value());
            }
        }
    }
    std::filesystem::remove(file);
}

/// Checks the DSDIFF metadata of the streaming writer: the same bytes as encode_dsdiff().
TEST(DsdFileWriter, DsdiffMetadata) {
    const auto file = dc::formats::test::temp_file("writer_meta.dff");
    const DsdAudio audio = make_audio(2, 75 * 37632);
    dc::formats::DsdiffMetadata meta;
    meta.title = "Album";
    meta.artist = "Ann";
    meta.master_id = "ID-1";
    meta.start_time = 1234;
    meta.markers.push_back({0, dc::formats::DsdMarkType::track_start, 0, 0, "One"});
    meta.markers.push_back({37632, dc::formats::DsdMarkType::index, 0, 0, ""});
    ASSERT_TRUE(write_in_parts(file, dc::formats::DsdFileKind::dsdiff, audio, 5000, meta).ok());
    EXPECT_EQ(file_bytes(file), dc::formats::encode_dsdiff(audio, meta).value());
    meta.markers.push_back({u64{75 * 37632 + 1}, dc::formats::DsdMarkType::index, 0, 0, ""});
    auto late = write_in_parts(file, dc::formats::DsdFileKind::dsdiff, audio, 5000, meta);
    ASSERT_FALSE(late.ok());
    EXPECT_EQ(late.error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(std::filesystem::exists(file.string() + ".part"));
    std::filesystem::remove(file);
}

/// Checks the DSF channel types: 5 channels are type 6 and 6 channels are type 7 (5.1).
TEST(Dsd, DsfChannelTypes) {
    EXPECT_EQ(dc::formats::dsf_channel_type(0), 0U);
    EXPECT_EQ(dc::formats::dsf_channel_type(2), 2U);
    EXPECT_EQ(dc::formats::dsf_channel_type(4), 4U);
    EXPECT_EQ(dc::formats::dsf_channel_type(5), 6U);
    EXPECT_EQ(dc::formats::dsf_channel_type(6), 7U);
    EXPECT_EQ(dc::formats::dsf_channel_type(7), 0U);
}

/// Checks the bytes of a small ID3v2.3 tag: the header with the sync-safe size, then ISO-8859-1 text frames.
TEST(Dsd, Id3v23Latin1Frames) {
    EXPECT_TRUE(dc::formats::encode_id3v23({}).empty());
    dc::formats::DsfTag tag;
    tag.title = "Ab";
    tag.track = 3;
    tag.track_total = 12;
    const auto bytes = dc::formats::encode_id3v23(tag);
    const std::string want = std::string("ID3\x03\x00\x00\x00\x00\x00\x1C", 10) +
                             std::string(
                                 "TIT2\x00\x00\x00\x03\x00\x00\x00"
                                 "Ab",
                                 13) +
                             std::string(
                                 "TRCK\x00\x00\x00\x05\x00\x00\x00"
                                 "3/12",
                                 15);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()), want);
}

/// Checks a UTF-16 frame: the encoding byte 1, the byte order mark, and a surrogate pair above U+FFFF.
TEST(Dsd, Id3v23Utf16Frames) {
    dc::formats::DsfTag tag;
    tag.artist = "\xE6\x97\xA5\xF0\x9F\x8E\xB5";  // U+65E5 and U+1F3B5.
    const auto bytes = dc::formats::encode_id3v23(tag);
    const std::array<u8, 19> want{'T', 'P',  'E',  '1',  0,    0,    0,    9,    0,   0,
                                  1,   0xFF, 0xFE, 0xE5, 0x65, 0x3C, 0xD8, 0xB5, 0xDF};
    ASSERT_EQ(bytes.size(), 10U + 19U);
    for (usize i = 0; i < 19; ++i) {
        EXPECT_EQ(static_cast<u8>(bytes[10 + i]), want[i]) << i;
    }
    EXPECT_EQ(static_cast<u8>(bytes[9]), 19U);
}

/// Checks that the streaming DSF writer puts the tag after the audio, points the header at it, and keeps the audio.
TEST(DsdFileWriter, DsfTag) {
    const auto file = dc::formats::test::temp_file("writer_tag.dsf");
    const DsdAudio audio = make_audio(6, (4096 + 50) * 8);
    dc::formats::DsdFileFormat format;
    format.channels = 6;
    format.tag.title = "One";
    format.tag.album = "Album";
    format.tag.track = 1;
    auto w = dc::formats::DsdFileWriter::create(file, format);
    ASSERT_TRUE(w.ok());
    std::vector<std::span<const u8>> parts;
    for (const auto& c : audio.channels) {
        parts.emplace_back(c);
    }
    ASSERT_TRUE(w.value().write(parts).ok());
    ASSERT_TRUE(w.value().finish().ok());
    const auto bytes = file_bytes(file);
    const auto tag = dc::formats::encode_id3v23(format.tag);
    auto info = dc::formats::probe_dsd(bytes);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().dsf_channel_type, 7U);
    EXPECT_EQ(info.value().metadata_offset, bytes.size() - tag.size());
    EXPECT_EQ(info.value().data_offset + info.value().data_bytes, info.value().metadata_offset);
    EXPECT_TRUE(std::equal(tag.begin(), tag.end(), bytes.end() - static_cast<std::ptrdiff_t>(tag.size())));
    auto back = dc::formats::decode_dsf(bytes);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().channels, audio.channels);
    std::filesystem::remove(file);
}

/// Checks a DST file: the frames, the frame count and the samples come back, also odd frame sizes.
TEST(DsdFileWriter, DstFramesRoundTrip) {
    const auto file = dc::formats::test::temp_file("writer.dst.dff");
    dc::formats::DsdFileFormat format;
    format.kind = dc::formats::DsdFileKind::dsdiff_dst;
    auto w = dc::formats::DsdFileWriter::create(file, format);
    ASSERT_TRUE(w.ok()) << w.error().message;
    const std::vector<std::vector<u8>> frames{{1, 2, 3}, {4, 5, 6, 7}, {9}};
    for (const auto& f : frames) {
        ASSERT_TRUE(w.value().write_dst_frame(f).ok());
    }
    EXPECT_EQ(w.value().samples(), 3ULL * 37632);
    const std::vector<u8> plain{0};
    const std::span<const u8> one(plain);
    EXPECT_FALSE(w.value().write(std::span<const std::span<const u8>>(&one, 1)).ok());
    dc::formats::DsdiffMetadata meta;
    meta.markers.push_back({37632, dc::formats::DsdMarkType::track_start, 0, 0, "Two"});
    ASSERT_TRUE(w.value().finish(meta).ok());

    const auto bytes = file_bytes(file);
    auto info = dc::formats::probe_dsd(bytes);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().compression, DsdCompression::dst);
    EXPECT_EQ(info.value().dst_frames, 3U);
    EXPECT_EQ(info.value().samples, 3ULL * 37632);
    EXPECT_EQ(info.value().channel_ids, (std::vector<std::string>{"SLFT", "SRGT"}));
    auto back = dc::formats::read_dst_frames(bytes);
    ASSERT_TRUE(back.ok()) << back.error().message;
    ASSERT_EQ(back.value().size(), 3U);
    for (usize i = 0; i < 3; ++i) {
        ASSERT_EQ(back.value()[i].size(), frames[i].size());
        for (usize j = 0; j < frames[i].size(); ++j) {
            EXPECT_EQ(std::to_integer<u8>(back.value()[i][j]), frames[i][j]);
        }
    }
    auto meta_back = dc::formats::read_dsdiff_metadata(bytes);
    ASSERT_TRUE(meta_back.ok());
    ASSERT_EQ(meta_back.value().markers.size(), 1U);
    EXPECT_EQ(meta_back.value().markers[0].position, 37632U);
    std::filesystem::remove(file);
}

/// Checks the errors: a bad format, a writer that is destroyed before finish, and a bad write.
TEST(DsdFileWriter, Errors) {
    const auto file = dc::formats::test::temp_file("writer_err.dsf");
    dc::formats::DsdFileFormat format;
    format.channels = 7;
    EXPECT_EQ(dc::formats::DsdFileWriter::create(file, format).error().code, ErrorCode::invalid_argument);
    format.channels = 2;
    format.sample_rate = 44100;
    EXPECT_EQ(dc::formats::DsdFileWriter::create(file, format).error().code, ErrorCode::invalid_argument);
    format.sample_rate = dc::formats::kDsd64Rate;
    {
        auto w = dc::formats::DsdFileWriter::create(file, format);
        ASSERT_TRUE(w.ok());
        const std::vector<u8> a{1, 2};
        const std::vector<u8> b{1};
        const std::array<std::span<const u8>, 2> uneven{std::span<const u8>(a), std::span<const u8>(b)};
        EXPECT_FALSE(w.value().write(uneven).ok());
        EXPECT_FALSE(w.value().write_dst_frame(a).ok());
        EXPECT_TRUE(std::filesystem::exists(file.string() + ".part"));
    }
    EXPECT_FALSE(std::filesystem::exists(file.string() + ".part"));
    EXPECT_FALSE(std::filesystem::exists(file));
}

}  // namespace
