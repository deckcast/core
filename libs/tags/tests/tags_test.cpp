// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/formats/aiff.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/tags/tags.hpp>

#if defined(DC_TAGS_TEST_WITH_MEDIA)
#include <deckcast/media/encoder.hpp>
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>
#include <system_error>

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

using dc::tags::Picture;
using dc::tags::PictureType;
using dc::tags::TrackTags;

/// Removes a file in the temporary folder when the test ends.
class TempFile {
public:
    /// Takes the name of the file.
    explicit TempFile(const std::string& name)
        : path_(std::filesystem::temp_directory_path() / ("dc_tags_test_" + name)) {}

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

/// Makes one second of a stereo sine at 44.1 kHz.
dc::formats::PcmAudio make_audio() {
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    for (int f = 0; f < 44100; ++f) {
        const auto v = static_cast<f32>(0.25 * std::sin(2.0 * std::numbers::pi * 440.0 * f / 44100.0));
        audio.samples.push_back(v);
        audio.samples.push_back(v);
    }
    return audio;
}

/// Makes a small picture. The bytes do not need to be a valid image for the tags.
Picture make_picture(PictureType type, usize size, const char* description) {
    Picture p;
    p.type = type;
    p.mime_type = "image/png";
    p.description = description;
    for (usize i = 0; i < size; ++i) {
        p.data.push_back(static_cast<std::byte>((i * 31 + 7) & 0xff));
    }
    return p;
}

/// Makes tags with a value in each field, with text that is not ASCII.
TrackTags full_tags() {
    TrackTags t;
    t.title = "Tëst Títle ♫";
    t.artist = "Test Artist";
    t.album = "Test Album";
    t.album_artist = "Various Artists";
    t.genre = "House";
    t.composer = "Composer Name";
    t.comment = "A comment";
    t.grouping = "Peak time";
    t.work = "The Work";
    t.label = "Test Label";
    t.isrc = "USRC17607839";
    t.catalog_number = "CAT-001";
    t.barcode = "0123456789012";
    t.key = "8A";
    t.date = "2024-05-17";
    t.lyrics = "Line one\nLine two";
    t.track_number = 3;
    t.track_total = 12;
    t.disc_number = 1;
    t.disc_total = 2;
    t.bpm = 124.5;
    t.replay_gain_track_gain = -6.2;
    t.replay_gain_track_peak = 0.988525;
    t.replay_gain_album_gain = -7.5;
    t.replay_gain_album_peak = 1.0;
    t.extra = {{"MOOD", "Happy"}};
    t.pictures = {make_picture(PictureType::front_cover, 300, "cover")};
    return t;
}

/// Gives the values of an extra tag, in order.
std::vector<std::string> extra_values(const TrackTags& tags, const std::string& key) {
    std::vector<std::string> out;
    for (const auto& [k, v] : tags.extra) {
        if (k == key) {
            out.push_back(v);
        }
    }
    return out;
}

/// What a format cannot keep, for the round-trip test.
struct Limits {
    bool picture_type{true};         ///< The format keeps the picture type.
    bool picture_description{true};  ///< The format keeps the picture description.
    bool fractional_bpm{true};       ///< The format keeps a BPM with decimals.
};

/// Writes full_tags() to the file, reads them back and compares each field.
void expect_round_trip(const std::filesystem::path& file, Limits limits = {}) {
    const TrackTags in = full_tags();
    const auto written = dc::tags::write_tags(file, in);
    ASSERT_TRUE(written.ok()) << written.error().message;
    const auto read = dc::tags::read_tags(file);
    ASSERT_TRUE(read.ok()) << read.error().message;
    const TrackTags& out = read.value();

    EXPECT_EQ(out.title, in.title);
    EXPECT_EQ(out.artist, in.artist);
    EXPECT_EQ(out.album, in.album);
    EXPECT_EQ(out.album_artist, in.album_artist);
    EXPECT_EQ(out.genre, in.genre);
    EXPECT_EQ(out.composer, in.composer);
    EXPECT_EQ(out.comment, in.comment);
    EXPECT_EQ(out.grouping, in.grouping);
    EXPECT_EQ(out.work, in.work);
    EXPECT_EQ(out.label, in.label);
    EXPECT_EQ(out.isrc, in.isrc);
    EXPECT_EQ(out.catalog_number, in.catalog_number);
    EXPECT_EQ(out.barcode, in.barcode);
    EXPECT_EQ(out.key, in.key);
    EXPECT_EQ(out.date, in.date);
    EXPECT_EQ(out.year(), 2024);
    EXPECT_EQ(out.lyrics, in.lyrics);
    EXPECT_EQ(out.track_number, in.track_number);
    EXPECT_EQ(out.track_total, in.track_total);
    EXPECT_EQ(out.disc_number, in.disc_number);
    EXPECT_EQ(out.disc_total, in.disc_total);
    ASSERT_TRUE(out.bpm.has_value());
    EXPECT_DOUBLE_EQ(*out.bpm, limits.fractional_bpm ? *in.bpm : std::floor(*in.bpm));
    ASSERT_TRUE(out.replay_gain_track_gain && out.replay_gain_track_peak);
    ASSERT_TRUE(out.replay_gain_album_gain && out.replay_gain_album_peak);
    EXPECT_DOUBLE_EQ(*out.replay_gain_track_gain, *in.replay_gain_track_gain);
    EXPECT_DOUBLE_EQ(*out.replay_gain_track_peak, *in.replay_gain_track_peak);
    EXPECT_DOUBLE_EQ(*out.replay_gain_album_gain, *in.replay_gain_album_gain);
    EXPECT_DOUBLE_EQ(*out.replay_gain_album_peak, *in.replay_gain_album_peak);
    EXPECT_EQ(extra_values(out, "MOOD"), std::vector<std::string>{"Happy"});

    ASSERT_EQ(out.pictures.size(), 1u);
    EXPECT_EQ(out.pictures[0].data, in.pictures[0].data);
    EXPECT_EQ(out.pictures[0].mime_type, in.pictures[0].mime_type);
    if (limits.picture_type) {
        EXPECT_EQ(out.pictures[0].type, in.pictures[0].type);
    }
    if (limits.picture_description) {
        EXPECT_EQ(out.pictures[0].description, in.pictures[0].description);
    }
}

/// Writes a WAV file with no tags.
void write_plain_wav(const std::filesystem::path& file) {
    ASSERT_TRUE(dc::formats::write_wav(file, make_audio(), dc::formats::SampleFormat::int16).ok());
}

/// Checks the names of the picture types and a value out of range.
TEST(Tags, PictureTypeNames) {
    EXPECT_STREQ(dc::tags::to_string(PictureType::front_cover), "Front Cover");
    EXPECT_STREQ(dc::tags::to_string(PictureType::publisher_logo), "Publisher Logo");
    EXPECT_STREQ(dc::tags::to_string(static_cast<PictureType>(200)), "Other");
}

/// Checks that year() reads only a date that starts with four digits.
TEST(Tags, Year) {
    TrackTags t;
    EXPECT_FALSE(t.year());
    t.date = "1999";
    EXPECT_EQ(t.year(), 1999);
    t.date = "2001-02-03";
    EXPECT_EQ(t.year(), 2001);
    t.date = "'99";
    EXPECT_FALSE(t.year());
}

/// Checks the extension test, with upper case and with no extension.
TEST(Tags, SupportedExtensions) {
    for (const char* name : {"a.mp3", "a.FLAC", "a.m4a", "a.wav", "a.aiff", "a.ogg", "a.opus"}) {
        EXPECT_TRUE(dc::tags::is_supported_extension(name)) << name;
    }
    for (const char* name : {"a.txt", "a", "a.", "a.cue"}) {
        EXPECT_FALSE(dc::tags::is_supported_extension(name)) << name;
    }
}

/// Checks the errors for a missing file and for a file that is not audio.
TEST(Tags, Errors) {
    const auto missing = dc::tags::read_tags(std::filesystem::temp_directory_path() / "dc_tags_no_such_file.mp3");
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, dc::ErrorCode::not_found);

    const TempFile text("notes.txt");
    std::ofstream(text.path()) << "not audio";
    const auto unsupported = dc::tags::read_file(text.path());
    ASSERT_FALSE(unsupported.ok());
    EXPECT_EQ(unsupported.error().code, dc::ErrorCode::unsupported);
    EXPECT_FALSE(dc::tags::write_tags(text.path(), TrackTags{}).ok());
}

/// Checks that a file with no tags gives empty tags.
TEST(Tags, NoTags) {
    const TempFile file("plain.wav");
    write_plain_wav(file.path());
    const auto read = dc::tags::read_tags(file.path());
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_EQ(read.value(), TrackTags{});
}

/// Checks all the fields on WAV (ID3v2 chunk).
TEST(Tags, WavRoundTrip) {
    const TempFile file("tags.wav");
    write_plain_wav(file.path());
    expect_round_trip(file.path());
}

/// Checks all the fields on AIFF (ID3v2 chunk).
TEST(Tags, AiffRoundTrip) {
    const TempFile file("tags.aiff");
    ASSERT_TRUE(dc::formats::write_aiff(file.path(), make_audio(), dc::formats::SampleFormat::int24).ok());
    expect_round_trip(file.path());
}

/// Checks the audio properties of a WAV file, and that read_file() gives the tags too.
TEST(Tags, WavProperties) {
    const TempFile file("props.wav");
    write_plain_wav(file.path());
    TrackTags t;
    t.title = "Props";
    ASSERT_TRUE(dc::tags::write_tags(file.path(), t).ok());

    const auto props = dc::tags::read_properties(file.path());
    ASSERT_TRUE(props.ok()) << props.error().message;
    EXPECT_EQ(props.value().sample_rate, 44100);
    EXPECT_EQ(props.value().channels, 2);
    EXPECT_EQ(props.value().bits_per_sample, 16);
    EXPECT_NEAR(static_cast<f64>(props.value().length_ms), 1000.0, 1.0);
    EXPECT_EQ(props.value().bitrate_kbps, 1411);

    const auto all = dc::tags::read_file(file.path());
    ASSERT_TRUE(all.ok());
    EXPECT_EQ(all.value().tags.title, "Props");
    EXPECT_EQ(all.value().properties.sample_rate, 44100);
}

/// Checks that an empty field removes the field from the file, and that other tags stay.
TEST(Tags, EmptyFieldRemoves) {
    const TempFile file("remove.wav");
    write_plain_wav(file.path());
    ASSERT_TRUE(dc::tags::write_tags(file.path(), full_tags()).ok());

    TrackTags t = dc::tags::read_tags(file.path()).value();
    t.title.clear();
    t.bpm.reset();
    t.track_total.reset();
    ASSERT_TRUE(dc::tags::write_tags(file.path(), t).ok());
    const TrackTags out = dc::tags::read_tags(file.path()).value();
    EXPECT_EQ(out.title, "");
    EXPECT_FALSE(out.bpm);
    EXPECT_EQ(out.track_number, 3);
    EXPECT_FALSE(out.track_total);
    EXPECT_EQ(out.artist, "Test Artist");
}

/// Checks the two WriteOptions.
TEST(Tags, WriteOptions) {
    const TempFile file("options.wav");
    write_plain_wav(file.path());
    ASSERT_TRUE(dc::tags::write_tags(file.path(), full_tags()).ok());

    // Only the title: the other text tags and the pictures stay.
    TrackTags only_title;
    only_title.title = "New";
    dc::tags::WriteOptions keep_pictures;
    keep_pictures.write_pictures = false;
    ASSERT_TRUE(dc::tags::write_tags(file.path(), only_title, keep_pictures).ok());
    TrackTags out = dc::tags::read_tags(file.path()).value();
    EXPECT_EQ(out.title, "New");
    EXPECT_EQ(out.artist, "");
    EXPECT_EQ(extra_values(out, "MOOD"), std::vector<std::string>{"Happy"});
    EXPECT_EQ(out.pictures.size(), 1u);

    // remove_other_tags removes MOOD. write_pictures (the default) removes the picture.
    dc::tags::WriteOptions clean;
    clean.remove_other_tags = true;
    ASSERT_TRUE(dc::tags::write_tags(file.path(), only_title, clean).ok());
    out = dc::tags::read_tags(file.path()).value();
    EXPECT_EQ(out.title, "New");
    EXPECT_TRUE(out.extra.empty());
    EXPECT_TRUE(out.pictures.empty());
}

/// Checks two pictures of different types, and that an extra name with two values keeps both.
TEST(Tags, PicturesAndMultipleValues) {
    const TempFile file("pictures.wav");
    write_plain_wav(file.path());
    TrackTags t;
    t.pictures = {make_picture(PictureType::front_cover, 1000, "front"),
                  make_picture(PictureType::back_cover, 2000, "back")};
    t.extra = {{"mood", "Happy"}, {"MOOD", "Dark"}};
    ASSERT_TRUE(dc::tags::write_tags(file.path(), t).ok());

    const TrackTags out = dc::tags::read_tags(file.path()).value();
    ASSERT_EQ(out.pictures.size(), 2u);
    const Picture* back = out.find_picture(PictureType::back_cover);
    ASSERT_NE(back, nullptr);
    EXPECT_EQ(back->data.size(), 2000u);
    EXPECT_EQ(back->description, "back");
    EXPECT_EQ(out.find_picture(PictureType::media), nullptr);
    EXPECT_EQ(extra_values(out, "MOOD"), (std::vector<std::string>{"Happy", "Dark"}));
}

#if defined(DC_TAGS_TEST_WITH_MEDIA)

/// The compressed formats of the round-trip test.
struct MediaCase {
    const char* name;        ///< A name for the test and its file.
    dc::media::Codec codec;  ///< The codec and its container.
    Limits limits;           ///< What the format cannot keep.
};

/// Prints the name of the case.
void PrintTo(const MediaCase& c, std::ostream* os) {
    *os << c.name;
}

/// Round-trip tests on files that dc_media encodes.
class MediaRoundTrip : public testing::TestWithParam<MediaCase> {};

/// Encodes a short file with the codec and checks all the fields.
TEST_P(MediaRoundTrip, AllFields) {
    const MediaCase& c = GetParam();
    if (!dc::media::has_encoder(c.codec)) {
        GTEST_SKIP() << "This FFmpeg build has no encoder for " << dc::media::file_extension(c.codec);
    }
    const TempFile file(std::string("media_") + c.name + dc::media::file_extension(c.codec));
    dc::media::EncoderOptions options;
    options.codec = c.codec;
    const auto encoded = dc::media::encode_file(file.path(), make_audio(), options);
    ASSERT_TRUE(encoded.ok()) << encoded.error().message;
    expect_round_trip(file.path(), c.limits);

    const auto props = dc::tags::read_properties(file.path());
    ASSERT_TRUE(props.ok());
    EXPECT_EQ(props.value().channels, 2);
    EXPECT_NEAR(static_cast<f64>(props.value().length_ms), 1000.0, 60.0);
}

/// MP4 keeps no picture type or description, and its BPM is an integer.
const MediaCase media_cases[] = {
    {"flac", dc::media::Codec::flac, {}},
    {"mp3", dc::media::Codec::mp3, {}},
    {"vorbis", dc::media::Codec::vorbis, {}},
    {"opus", dc::media::Codec::opus, {}},
    {"aac", dc::media::Codec::aac, {false, false, false}},
    {"alac", dc::media::Codec::alac, {false, false, false}},
};

INSTANTIATE_TEST_SUITE_P(Codecs, MediaRoundTrip, testing::ValuesIn(media_cases),
                         [](const testing::TestParamInfo<MediaCase>& param_info) {
                             return std::string(param_info.param.name);
                         });

#endif

}  // namespace
