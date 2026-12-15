// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/formats/mpeg_audio.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <vector>

#include "bytes.hpp"

namespace {

using dc::u32;
using dc::u8;
using dc::usize;
using dc::formats::MpegBitrateMode;
using dc::formats::MpegChannelMode;
using dc::formats::MpegVbrTag;
using dc::formats::MpegVersion;

/// The fields of a test frame header.
struct Fields {
    u32 version{3};       ///< The version bits: 3 MPEG-1, 2 MPEG-2, 0 MPEG 2.5.
    u32 layer{1};         ///< The layer bits: 1 Layer III, 2 Layer II, 3 Layer I.
    u32 rate{9};          ///< The bit rate index. 9 is 128 kbit/s for MPEG-1 Layer III.
    u32 sample{0};        ///< The sample rate index. 0 is 44.1 kHz for MPEG-1.
    bool padding{false};  ///< The padding bit.
    u32 mode{1};          ///< The channel mode: 1 joint stereo, 3 mono.
};

/// Makes the 32-bit word of a frame header without a CRC.
u32 header_word(const Fields& f) {
    return 0xFFE00000U | (f.version << 19) | (f.layer << 17) | (1U << 16) | (f.rate << 12) | (f.sample << 10) |
           (f.padding ? 1U << 9 : 0U) | (f.mode << 6);
}

/// Appends one frame: the header and zero bytes up to the frame size.
void add_frame(std::vector<u8>& out, const Fields& f) {
    const auto h = dc::formats::parse_mpeg_frame_header(header_word(f));
    ASSERT_TRUE(h.has_value());
    const u32 w = header_word(f);
    const usize at = out.size();
    out.resize(at + h->frame_bytes, 0);
    out[at] = static_cast<u8>(w >> 24);
    out[at + 1] = static_cast<u8>(w >> 16);
    out[at + 2] = static_cast<u8>(w >> 8);
    out[at + 3] = static_cast<u8>(w);
}

/// Appends a frame with a four-byte tag ID at an offset in the frame.
void add_tag_frame(std::vector<u8>& out, const Fields& f, usize offset, const char* id) {
    const usize at = out.size();
    add_frame(out, f);
    std::memcpy(out.data() + at + offset, id, 4);
}

/// Appends an ID3v2.4 tag with a body of size bytes. With footer, the tag has a 10-byte footer too.
void add_id3(std::vector<u8>& out, u32 size, bool footer = false) {
    const u8 header[10] = {'I',
                           'D',
                           '3',
                           4,
                           0,
                           static_cast<u8>(footer ? 0x10 : 0),
                           static_cast<u8>((size >> 21) & 0x7F),
                           static_cast<u8>((size >> 14) & 0x7F),
                           static_cast<u8>((size >> 7) & 0x7F),
                           static_cast<u8>(size & 0x7F)};
    out.insert(out.end(), header, header + 10);
    out.resize(out.size() + size + (footer ? 10 : 0), 0);
}

/// Checks the fields, the frame size and the samples of MPEG-1 Layer III at 128 kbit/s and 44.1 kHz.
TEST(MpegAudio, ParsesMpeg1Layer3) {
    const auto h = dc::formats::parse_mpeg_frame_header(header_word({}));
    ASSERT_TRUE(h.has_value());
    EXPECT_EQ(h->version, MpegVersion::mpeg1);
    EXPECT_EQ(h->layer, 3);
    EXPECT_FALSE(h->crc);
    EXPECT_EQ(h->bitrate_kbps, 128U);
    EXPECT_EQ(h->sample_rate, 44100U);
    EXPECT_EQ(h->channels, MpegChannelMode::joint_stereo);
    EXPECT_EQ(h->frame_bytes, 417U);
    EXPECT_EQ(h->samples, 1152U);
    Fields padded;
    padded.padding = true;
    EXPECT_EQ(dc::formats::parse_mpeg_frame_header(header_word(padded))->frame_bytes, 418U);
}

/// Checks the tables of MPEG-2 and MPEG 2.5 Layer III, Layer II and Layer I.
TEST(MpegAudio, ParsesOtherVersionsAndLayers) {
    Fields v2;
    v2.version = 2;
    v2.rate = 8;  // 64 kbit/s
    const auto a = dc::formats::parse_mpeg_frame_header(header_word(v2));
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(a->version, MpegVersion::mpeg2);
    EXPECT_EQ(a->bitrate_kbps, 64U);
    EXPECT_EQ(a->sample_rate, 22050U);
    EXPECT_EQ(a->frame_bytes, 208U);
    EXPECT_EQ(a->samples, 576U);

    Fields v25 = v2;
    v25.version = 0;
    v25.rate = 1;  // 8 kbit/s
    v25.sample = 2;
    const auto b = dc::formats::parse_mpeg_frame_header(header_word(v25));
    ASSERT_TRUE(b.has_value());
    EXPECT_EQ(b->version, MpegVersion::mpeg2_5);
    EXPECT_EQ(b->sample_rate, 8000U);
    EXPECT_EQ(b->frame_bytes, 72U);

    Fields l2;
    l2.layer = 2;
    l2.rate = 10;  // 192 kbit/s
    l2.sample = 1;
    const auto c = dc::formats::parse_mpeg_frame_header(header_word(l2));
    ASSERT_TRUE(c.has_value());
    EXPECT_EQ(c->layer, 2);
    EXPECT_EQ(c->bitrate_kbps, 192U);
    EXPECT_EQ(c->frame_bytes, 576U);
    EXPECT_EQ(c->samples, 1152U);

    Fields l1;
    l1.layer = 3;
    l1.rate = 1;  // 32 kbit/s
    const auto d = dc::formats::parse_mpeg_frame_header(header_word(l1));
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d->layer, 1);
    EXPECT_EQ(d->frame_bytes, 32U);
    EXPECT_EQ(d->samples, 384U);
}

/// Checks that words without the sync, or with reserved or bad fields, give no header.
TEST(MpegAudio, RejectsReservedFields) {
    EXPECT_FALSE(dc::formats::parse_mpeg_frame_header(0x12345678));
    Fields f;
    f.version = 1;
    EXPECT_FALSE(dc::formats::parse_mpeg_frame_header(header_word(f)));
    f = {};
    f.layer = 0;
    EXPECT_FALSE(dc::formats::parse_mpeg_frame_header(header_word(f)));
    f = {};
    f.rate = 0;
    EXPECT_FALSE(dc::formats::parse_mpeg_frame_header(header_word(f)));
    f.rate = 15;
    EXPECT_FALSE(dc::formats::parse_mpeg_frame_header(header_word(f)));
    f = {};
    f.sample = 3;
    EXPECT_FALSE(dc::formats::parse_mpeg_frame_header(header_word(f)));
    EXPECT_FALSE(dc::formats::parse_mpeg_frame_header(header_word({}) | 2U));
}

/// Checks the size of one tag, of a tag with a footer, of two tags, and of bytes without a tag.
TEST(MpegAudio, MeasuresId3v2Tags) {
    std::vector<u8> bytes;
    add_id3(bytes, 300);
    EXPECT_EQ(dc::formats::id3v2_size(bytes), 310U);
    add_id3(bytes, 1000, true);
    EXPECT_EQ(dc::formats::id3v2_size(bytes), 310U + 1020U);
    EXPECT_EQ(dc::formats::id3v2_size(std::vector<u8>{'I', 'D', 'X'}), 0U);
    EXPECT_EQ(dc::formats::id3v2_size({}), 0U);
}

/// Checks a CBR stream after an ID3v2 tag: the offset, the frames and the mode.
TEST(MpegAudio, FindsConstantBitrate) {
    std::vector<u8> bytes;
    add_id3(bytes, 500);
    for (int i = 0; i < 20; ++i) {
        Fields f;
        f.padding = i % 3 == 0;
        add_frame(bytes, f);
    }
    const auto info = dc::formats::scan_mpeg_audio(bytes);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().audio_offset, 510U);
    EXPECT_EQ(info.value().tag, MpegVbrTag::none);
    EXPECT_EQ(info.value().mode, MpegBitrateMode::constant);
    EXPECT_EQ(info.value().frames, 20U);
    EXPECT_EQ(info.value().min_kbps, 128U);
    EXPECT_EQ(info.value().max_kbps, 128U);
}

/// Checks a stream without a tag whose bit rate changes.
TEST(MpegAudio, FindsVariableBitrateWithoutTag) {
    std::vector<u8> bytes;
    for (int i = 0; i < 12; ++i) {
        Fields f;
        f.rate = i % 4 == 0 ? 11 : 9;  // 192 and 128 kbit/s
        add_frame(bytes, f);
    }
    const auto info = dc::formats::scan_mpeg_audio(bytes);
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().mode, MpegBitrateMode::variable);
    EXPECT_EQ(info.value().min_kbps, 128U);
    EXPECT_EQ(info.value().max_kbps, 192U);
}

/// Checks the Xing and Info tags after the side information of a stereo frame, and the VBRI tag of a mono frame.
TEST(MpegAudio, ReadsEncoderTags) {
    for (const auto& [id, tag, mode] : {std::tuple{"Xing", MpegVbrTag::xing, MpegBitrateMode::variable},
                                        std::tuple{"Info", MpegVbrTag::info, MpegBitrateMode::constant}}) {
        std::vector<u8> bytes;
        add_tag_frame(bytes, {}, 4 + 32, id);
        for (int i = 0; i < 5; ++i) {
            add_frame(bytes, {});
        }
        const auto info = dc::formats::scan_mpeg_audio(bytes);
        ASSERT_TRUE(info.ok());
        EXPECT_EQ(info.value().tag, tag);
        EXPECT_EQ(info.value().mode, mode);
        EXPECT_EQ(info.value().frames, 5U);
    }
    Fields mono;
    mono.mode = 3;
    std::vector<u8> bytes;
    add_tag_frame(bytes, mono, 4 + 17, "Xing");
    add_frame(bytes, mono);
    EXPECT_EQ(dc::formats::scan_mpeg_audio(bytes).value().tag, MpegVbrTag::xing);
    bytes.clear();
    add_tag_frame(bytes, mono, 36, "VBRI");
    add_frame(bytes, mono);
    const auto vbri = dc::formats::scan_mpeg_audio(bytes);
    ASSERT_TRUE(vbri.ok());
    EXPECT_EQ(vbri.value().tag, MpegVbrTag::vbri);
    EXPECT_EQ(vbri.value().mode, MpegBitrateMode::variable);
}

/// Checks that junk and a false sync before the audio are skipped, and that bytes without audio fail.
TEST(MpegAudio, SkipsJunkAndFailsWithoutAudio) {
    std::vector<u8> bytes = {0x00, 0xFF, 0xFB, 0x90, 0x00, 0x12, 0x34};
    for (int i = 0; i < 3; ++i) {
        add_frame(bytes, {});
    }
    const auto info = dc::formats::scan_mpeg_audio(bytes);
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().audio_offset, 7U);
    EXPECT_EQ(info.value().frames, 3U);

    const std::vector<u8> text(4000, 'a');
    const auto none = dc::formats::scan_mpeg_audio(text);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, dc::ErrorCode::parse);
}

/// Checks a file whose ID3v2 tag is longer than the bytes of one scan, and a file that is not there.
TEST(MpegAudio, ReadsFileAfterLargeTag) {
    std::vector<u8> bytes;
    add_id3(bytes, 100000);
    add_tag_frame(bytes, {}, 36, "Xing");
    for (int i = 0; i < 10; ++i) {
        add_frame(bytes, {});
    }
    const auto file = dc::formats::test::temp_file("mpeg_large_tag.mp3");
    {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    const auto info = dc::formats::read_mpeg_audio_info(file);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().audio_offset, 100010U);
    EXPECT_EQ(info.value().mode, MpegBitrateMode::variable);
    EXPECT_EQ(info.value().frames, 10U);
    std::filesystem::remove(file);

    const auto missing = dc::formats::read_mpeg_audio_info(file);
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, dc::ErrorCode::not_found);
}

}  // namespace
