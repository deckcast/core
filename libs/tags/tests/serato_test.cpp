// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/aiff.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/tags/serato.hpp>
#if defined(DC_TAGS_TEST_WITH_MEDIA)
#include <deckcast/media/encoder.hpp>
#endif

#include <aifffile.h>
#include <fileref.h>
#include <flacfile.h>
#include <generalencapsulatedobjectframe.h>
#include <id3v2tag.h>
#include <mp4file.h>
#include <mp4tag.h>
#include <mpegfile.h>
#include <wavfile.h>
#include <xiphcomment.h>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {

using dc::ErrorCode;
using dc::tags::SeratoCue;
using dc::tags::SeratoData;
using dc::tags::SeratoGridMarker;
using dc::tags::SeratoLoop;

/// Removes a file in the temporary folder when the test ends.
class TempFile {
public:
    /// Takes the name of the file.
    explicit TempFile(const std::string& name)
        : path_(std::filesystem::temp_directory_path() / ("dc_serato_test_" + name)) {}

    /// Removes the file.
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    /// Gives the path.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// Makes a quarter second of stereo silence at 44.1 kHz.
dc::formats::PcmAudio make_audio() {
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.assign(44100 / 2, 0.0F);
    return audio;
}

/// Gives the data of a prepared track: a colour, two cues, a loop, a lock and a grid of two markers.
SeratoData example() {
    SeratoData d;
    d.has_markers = true;
    d.track_color = 0xFF99FF;
    d.beat_grid_locked = true;
    d.cues = {SeratoCue{0, 1500, 0xCC0000, ""}, SeratoCue{3, 62250, 0x00CC00, "Drop"}};
    d.loops = {SeratoLoop{0, 32000, 40000, 0x27AAE1, true, "Intro loop"}};
    d.beat_grid = {SeratoGridMarker{0.05F, 0.0F, 64}, SeratoGridMarker{30.05F, 128.0F, 0}};
    return d;
}

/// Gives the bytes of a vector as a TagLib byte vector.
TagLib::ByteVector to_taglib(const std::vector<std::uint8_t>& bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), static_cast<unsigned int>(bytes.size())};
}

/// Encodes bytes as base64 with padding, for the envelope of FLAC and MP4 in the tests.
std::string base64(const std::vector<std::uint8_t>& bytes) {
    static const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        const std::uint32_t v = (std::uint32_t{bytes[i]} << 16U) | (std::uint32_t{bytes[i + 1]} << 8U) | bytes[i + 2];
        for (const unsigned s : {18U, 12U, 6U, 0U}) {
            out.push_back(chars[(v >> s) & 0x3FU]);
        }
    }
    if (i < bytes.size()) {
        std::uint32_t v = std::uint32_t{bytes[i]} << 16U;
        if (i + 1 < bytes.size()) {
            v |= std::uint32_t{bytes[i + 1]} << 8U;
        }
        out.push_back(chars[(v >> 18U) & 0x3FU]);
        out.push_back(chars[(v >> 12U) & 0x3FU]);
        out.push_back(i + 1 < bytes.size() ? chars[(v >> 6U) & 0x3FU] : '=');
        out.push_back('=');
    }
    return out;
}

#if defined(DC_TAGS_TEST_WITH_MEDIA)
/// Gives the envelope of FLAC and MP4: the MIME type, a null byte, the tag name and the content, in
/// base64.
std::string envelope(const char* name, const std::vector<std::uint8_t>& content) {
    const std::string head = std::string("application/octet-stream") + '\0' + '\0' + name + '\0';
    std::vector<std::uint8_t> bytes(head.begin(), head.end());
    bytes.insert(bytes.end(), content.begin(), content.end());
    return base64(bytes);
}
#endif

/// Adds the two Serato GEOB frames to an ID3v2 tag.
void add_geob(TagLib::ID3v2::Tag* tag, const SeratoData& d) {
    for (const auto& [name, content] : {std::pair{"Serato Markers2", dc::tags::encode_serato_markers2(d)},
                                        std::pair{"Serato BeatGrid", dc::tags::encode_serato_beatgrid(d.beat_grid)}}) {
        auto* frame = new TagLib::ID3v2::GeneralEncapsulatedObjectFrame();
        frame->setMimeType("application/octet-stream");
        frame->setDescription(name);
        frame->setObject(to_taglib(content));
        tag->addFrame(frame);
    }
}

/// Encodes the data and reads it back.
TEST(Serato, CodecRoundTrip) {
    const auto d = example();
    const auto markers = dc::tags::encode_serato_markers2(d);
    EXPECT_EQ(markers.size(), 470U);
    EXPECT_EQ(markers[0], 1);
    EXPECT_EQ(markers[1], 1);
    SeratoData back;
    ASSERT_TRUE(dc::tags::decode_serato_markers2(markers, back));
    EXPECT_EQ(back.cues, d.cues);
    EXPECT_EQ(back.loops, d.loops);
    EXPECT_EQ(back.track_color, d.track_color);
    EXPECT_TRUE(back.beat_grid_locked);
    EXPECT_TRUE(back.has_markers);

    const auto grid = dc::tags::decode_serato_beatgrid(dc::tags::encode_serato_beatgrid(d.beat_grid));
    ASSERT_TRUE(grid);
    EXPECT_EQ(grid.value(), d.beat_grid);
    // 64 beats in 30 s is 128 BPM.
    EXPECT_NEAR(dc::tags::serato_grid_bpm(grid.value(), 0), 128.0, 1e-3);
    EXPECT_DOUBLE_EQ(dc::tags::serato_grid_bpm(grid.value(), 1), 128.0);
    EXPECT_DOUBLE_EQ(dc::tags::serato_grid_bpm(grid.value(), 2), 0.0);
}

/// Reads line ends, a text one character longer than full groups, and entries of other kinds.
TEST(Serato, MarkersDetails) {
    // Inner data: version, an unknown entry "FLIP" of 3 bytes, a COLOR entry, and the end byte.
    std::vector<std::uint8_t> inner{1,   1,   'F', 'L', 'I', 'P', 0, 0, 0, 0, 3,    9,    9,    9, 'C',
                                    'O', 'L', 'O', 'R', 0,   0,   0, 0, 4, 0, 0x12, 0x34, 0x56, 0};
    std::string text = base64(inner);
    while (!text.empty() && text.back() == '=') {
        text.pop_back();
    }
    text.insert(8, "\n");
    std::vector<std::uint8_t> content{1, 1};
    content.insert(content.end(), text.begin(), text.end());
    content.push_back(0);
    SeratoData d;
    ASSERT_TRUE(dc::tags::decode_serato_markers2(content, d));
    EXPECT_EQ(d.track_color, 0x123456U);
    EXPECT_TRUE(d.cues.empty());

    // Serato can write one character more than full groups of four. The reader adds an 'A'.
    std::vector<std::uint8_t> odd{1, 1};
    const std::string odd_text = base64({1, 1, 0}) + "A";
    odd.insert(odd.end(), odd_text.begin(), odd_text.end());
    SeratoData e;
    EXPECT_TRUE(dc::tags::decode_serato_markers2(odd, e));
}

/// Refuses content that is not in the format.
TEST(Serato, DamagedContent) {
    SeratoData d;
    EXPECT_EQ(dc::tags::decode_serato_markers2(std::vector<std::uint8_t>{2, 1}, d).error().code, ErrorCode::parse);
    const std::string bad = "\x01\x01***";
    EXPECT_EQ(dc::tags::decode_serato_markers2(std::vector<std::uint8_t>(bad.begin(), bad.end()), d).error().code,
              ErrorCode::parse);
    // An entry that says it is longer than the tag.
    const std::string cut = base64({1, 1, 'C', 'U', 'E', 0, 0, 0, 1, 0, 1});
    std::vector<std::uint8_t> content{1, 1};
    content.insert(content.end(), cut.begin(), cut.end());
    EXPECT_EQ(dc::tags::decode_serato_markers2(content, d).error().code, ErrorCode::parse);

    EXPECT_EQ(dc::tags::decode_serato_beatgrid(std::vector<std::uint8_t>{1, 1, 0, 0, 0, 0}).error().code,
              ErrorCode::parse);
    EXPECT_EQ(dc::tags::decode_serato_beatgrid(std::vector<std::uint8_t>{1, 0, 0, 0, 0, 2, 0}).error().code,
              ErrorCode::parse);
    const auto empty = dc::tags::decode_serato_beatgrid(std::vector<std::uint8_t>{1, 0, 0, 0, 0, 0, 0});
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty.value().empty());
}

/// Reads the GEOB frames of a WAV file and of an AIFF file.
TEST(Serato, WavAndAiff) {
    const auto d = example();
    const TempFile wav("tags.wav");
    ASSERT_TRUE(dc::formats::write_wav(wav.path(), make_audio(), dc::formats::SampleFormat::int16).ok());
    {
        TagLib::RIFF::WAV::File f(wav.path().c_str());
        add_geob(f.ID3v2Tag(), d);
        ASSERT_TRUE(f.save());
    }
    const auto from_wav = dc::tags::read_serato_data(wav.path());
    ASSERT_TRUE(from_wav) << from_wav.error().message;
    EXPECT_EQ(from_wav.value(), d);

    const TempFile aiff("tags.aiff");
    ASSERT_TRUE(dc::formats::write_aiff(aiff.path(), make_audio(), dc::formats::SampleFormat::int16).ok());
    {
        TagLib::RIFF::AIFF::File f(aiff.path().c_str());
        add_geob(f.tag(), d);
        ASSERT_TRUE(f.save());
    }
    const auto from_aiff = dc::tags::read_serato_data(aiff.path());
    ASSERT_TRUE(from_aiff) << from_aiff.error().message;
    EXPECT_EQ(from_aiff.value(), d);
}

/// Gives empty data for a file with no Serato tags, and the errors of the file.
TEST(Serato, NoDataAndErrors) {
    const TempFile wav("plain.wav");
    ASSERT_TRUE(dc::formats::write_wav(wav.path(), make_audio(), dc::formats::SampleFormat::int16).ok());
    const auto none = dc::tags::read_serato_data(wav.path());
    ASSERT_TRUE(none);
    EXPECT_EQ(none.value(), SeratoData{});

    EXPECT_EQ(dc::tags::read_serato_data(wav.path().string() + ".missing").error().code, ErrorCode::not_found);
    const TempFile text("notes.txt");
    std::ofstream(text.path()) << "not audio";
    EXPECT_EQ(dc::tags::read_serato_data(text.path()).error().code, ErrorCode::unsupported);
}

#if defined(DC_TAGS_TEST_WITH_MEDIA)
/// Reads the Vorbis comments of FLAC and the freeform atoms of MP4, and refuses a damaged envelope.
TEST(Serato, FlacAndMp4) {
    const auto d = example();
    const auto markers = envelope("Serato Markers2", dc::tags::encode_serato_markers2(d));
    const auto grid = envelope("Serato BeatGrid", dc::tags::encode_serato_beatgrid(d.beat_grid));

    if (dc::media::has_encoder(dc::media::Codec::flac)) {
        const TempFile flac("tags.flac");
        dc::media::EncoderOptions options;
        options.codec = dc::media::Codec::flac;
        ASSERT_TRUE(dc::media::encode_file(flac.path(), make_audio(), options).ok());
        {
            TagLib::FLAC::File f(flac.path().c_str());
            f.xiphComment(true)->addField("SERATO_MARKERS_V2", TagLib::String(markers, TagLib::String::UTF8));
            f.xiphComment(true)->addField("SERATO_BEATGRID", TagLib::String(grid, TagLib::String::UTF8));
            ASSERT_TRUE(f.save());
        }
        const auto read = dc::tags::read_serato_data(flac.path());
        ASSERT_TRUE(read) << read.error().message;
        EXPECT_EQ(read.value(), d);
        {
            TagLib::FLAC::File f(flac.path().c_str());
            f.xiphComment(true)->addField("SERATO_BEATGRID", "!!!", true);
            ASSERT_TRUE(f.save());
        }
        EXPECT_EQ(dc::tags::read_serato_data(flac.path()).error().code, ErrorCode::parse);
    }
    if (dc::media::has_encoder(dc::media::Codec::aac)) {
        const TempFile m4a("tags.m4a");
        dc::media::EncoderOptions options;
        options.codec = dc::media::Codec::aac;
        ASSERT_TRUE(dc::media::encode_file(m4a.path(), make_audio(), options).ok());
        {
            TagLib::MP4::File f(m4a.path().c_str());
            f.tag()->setItem("----:com.serato.dj:markersv2",
                             TagLib::MP4::Item(TagLib::StringList(TagLib::String(markers, TagLib::String::UTF8))));
            f.tag()->setItem("----:com.serato.dj:beatgrid",
                             TagLib::MP4::Item(TagLib::StringList(TagLib::String(grid, TagLib::String::UTF8))));
            ASSERT_TRUE(f.save());
        }
        const auto read = dc::tags::read_serato_data(m4a.path());
        ASSERT_TRUE(read) << read.error().message;
        EXPECT_EQ(read.value(), d);
    }
}
#endif

}  // namespace
