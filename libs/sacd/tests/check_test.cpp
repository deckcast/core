// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/sacd/check.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>

namespace dc::sacd {
namespace {

/// Tells if an issue of a severity has a text in its message.
bool has(const std::vector<Issue>& issues, Severity severity, const std::string& text) {
    return std::any_of(issues.begin(), issues.end(), [&](const Issue& i) {
        /// Compares one issue.
        return i.severity == severity && i.message.find(text) != std::string::npos;
    });
}

/// Gives the messages of a list of issues, one on each line, for test failures.
std::string messages(const std::vector<Issue>& issues) {
    std::string out;
    for (const auto& i : issues) {
        out += i.message + "\n";
    }
    return out;
}

/// The probes of the test files: stereo and 6-channel DSD64, a DSD128 file, a stereo PCM file and a DST file.
const std::map<std::string, AudioProbe>& files() {
    static const std::map<std::string, AudioProbe> f{
        {"stereo.dsf", {true, false, 2, kSacdDsdRate, 30'000}},
        {"six.dff", {true, false, 6, kSacdDsdRate, 30'000}},
        {"six_dst.dff", {true, true, 6, kSacdDsdRate, 30'000}},
        {"fast.dsf", {true, false, 2, 2 * kSacdDsdRate, 30'000}},
        {"master.wav", {false, false, 2, 96'000, 30'000}},
    };
    return f;
}

/// Gives options with a probe of the test files.
CheckOptions options() {
    CheckOptions o;
    o.probe = [](const std::string& file) -> std::optional<AudioProbe> {
        /// Looks the file up in the test files.
        const auto it = files().find(file);
        if (it == files().end()) {
            return std::nullopt;
        }
        return it->second;
    };
    return o;
}

/// Makes a good project: one disc with a stereo area of two tracks with titles.
Project good_project() {
    auto p = new_project("Album");
    p.discs[0].image_name = "ALBUM";
    auto& area = *p.discs[0].stereo;
    add_clip(p, area, "stereo.dsf", 0, 7'500);
    add_clip(p, area, "master.wav", 0, 3'000);
    set_text(area.tracks[0].texts, 0, TextType::title, "One");
    set_text(area.tracks[1].texts, 0, TextType::title, "Two");
    return p;
}

/// A good project has no issue.
TEST(SacdCheck, PassesAGoodProject) {
    const auto issues = check_project(good_project(), options());
    EXPECT_TRUE(issues.empty()) << messages(issues);
    EXPECT_FALSE(has_errors(issues));
}

/// The album rules: set size, disc numbers, catalog, genre, date, channels and languages.
TEST(SacdCheck, FindsAlbumProblems) {
    auto p = good_project();
    p.set_size = 0;
    p.catalog = std::string(17, 'C');
    p.genre = {GenreTable::none, 3};
    p.date = {2026, 13, 0};
    p.channels[0].language = "EN";
    p.discs[0].number = 2;
    auto issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "set size must be 1 to 65535")) << messages(issues);
    EXPECT_TRUE(has(issues, Severity::warning, "but the set size is 0"));
    EXPECT_TRUE(has(issues, Severity::warning, "not numbered 1, 2, 3"));
    EXPECT_TRUE(has(issues, Severity::error, "longer than 16 characters"));
    EXPECT_TRUE(has(issues, Severity::error, "genre table is not used"));
    EXPECT_TRUE(has(issues, Severity::error, "month of the date"));
    EXPECT_TRUE(has(issues, Severity::error, "or none"));
    EXPECT_TRUE(has(issues, Severity::error, "ISO 639"));

    p = good_project();
    p.genre = {GenreTable::general, 30};
    p.discs[0].genre = {GenreTable::japanese, 115};
    p.channels.resize(9);
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "general genre must be 1 to 29"));
    EXPECT_TRUE(has(issues, Severity::error, "Japanese genre table"));
    EXPECT_TRUE(has(issues, Severity::error, "more than 8 text channels"));
}

/// The disc rules: areas, image name, track offsets and the CD text channel.
TEST(SacdCheck, FindsDiscProblems) {
    auto p = good_project();
    p.discs[0].image_name = "bad name";
    p.discs[0].track_offset = 3;
    p.discs[0].cd_text_channel = 4;
    Disc second;
    second.id = p.new_id();
    second.number = 2;
    second.image_name = "TWO";
    p.discs.push_back(second);
    p.set_size = 2;
    const auto issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "image name")) << messages(issues);
    EXPECT_TRUE(has(issues, Severity::error, "track offset of the first disc must be 0"));
    EXPECT_TRUE(has(issues, Severity::warning, "the discs before it have 2 track(s)"));
    EXPECT_TRUE(has(issues, Severity::error, "text channel for the CD text"));
    EXPECT_TRUE(has(issues, Severity::error, "at least one area"));

    CheckOptions only_two = options();
    only_two.disc = second.id;
    const auto two = check_project(p, only_two);
    EXPECT_FALSE(has(two, Severity::error, "image name"));
    EXPECT_TRUE(has(two, Severity::error, "at least one area"));
}

/// The file rules: missing files, channel counts, DSD rates, clip ends and plain DSD in a multi-channel area.
TEST(SacdCheck, FindsFileProblems) {
    auto p = good_project();
    auto& area = *p.discs[0].stereo;
    add_clip(p, area, "missing.dsf", 0, 100);
    add_clip(p, area, "six.dff", 0, 100);
    add_clip(p, area, "fast.dsf", 0, 100);
    add_clip(p, area, "stereo.dsf", 29'950, 100);
    add_clip(p, area, "", 0, 100);
    Area multi;
    multi.kind = AreaKind::six;
    add_clip(p, multi, "six.dff", 0, 7'500);
    p.discs[0].multichannel = multi;
    auto issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "cannot be opened: missing.dsf")) << messages(issues);
    EXPECT_TRUE(has(issues, Severity::error, "has 6 channel(s); the area needs 2"));
    EXPECT_TRUE(has(issues, Severity::error, "needs DSD64"));
    EXPECT_TRUE(has(issues, Severity::error, "after the end of the file"));
    EXPECT_TRUE(has(issues, Severity::error, "clip 7: the audio data file is not specified"));
    EXPECT_TRUE(has(issues, Severity::warning, "normally uses DST"));

    p.discs[0].multichannel->clips[0].file = "six_dst.dff";
    issues = check_project(p, options());
    EXPECT_FALSE(has(issues, Severity::warning, "normally uses DST"));

    p.discs[0].multichannel->clips.clear();
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "the area has no clips"));

    CheckOptions no_probe;
    issues = check_project(good_project(), no_probe);
    EXPECT_TRUE(has(issues, Severity::error, "cannot be opened: stereo.dsf"));
}

/// The time rules: clip lengths, fades, the area length, track order and length, and index points.
TEST(SacdCheck, FindsTimeProblems) {
    auto p = good_project();
    auto& area = *p.discs[0].stereo;
    area.clips[1].fade_in = 2'000;
    area.clips[1].fade_out = 2'000;
    area.tracks[1].start = 7'000;
    area.tracks[1].length = 50;
    area.tracks[0].indexes = {0, 100, 100, 50, 8'000};
    auto issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "fades are longer than the clip")) << messages(issues);
    EXPECT_TRUE(has(issues, Severity::error, "starts before the end of the track before it"));
    EXPECT_TRUE(has(issues, Severity::error, "shorter than 1 s"));
    EXPECT_TRUE(has(issues, Severity::error, "index 2 is outside the track"));
    EXPECT_TRUE(has(issues, Severity::error, "index 4 is at the same time"));
    EXPECT_TRUE(has(issues, Severity::error, "index 5 is before the index before it"));
    EXPECT_TRUE(has(issues, Severity::error, "index 6 is outside the track"));

    p = good_project();
    p.discs[0].stereo->clips[0].length = 0;
    p.discs[0].stereo->tracks[1].length = 20'000;
    p.discs[0].stereo->clips[1].length = kMaxAreaFrames + 1;
    p.discs[0].stereo->tracks[0].indexes.assign(255, 0);
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "the clip has no length"));
    EXPECT_TRUE(has(issues, Severity::error, "longer than 255:59:74"));
    EXPECT_TRUE(has(issues, Severity::error, "more than 254 index points"));

    p = good_project();
    p.discs[0].stereo->tracks[1].length = 4'000;
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "after the end of the audio"));

    p = good_project();
    auto& big = *p.discs[0].stereo;
    big.tracks.resize(1);
    big.tracks[0].length = 10'500;
    for (u64 i = 1; i < 6'700; ++i) {
        big.tracks[0].indexes.push_back(i);
    }
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "the limit is 6651"));
}

/// The track rules: track counts and channel groups of each area kind.
TEST(SacdCheck, FindsTrackProblems) {
    auto p = good_project();
    p.discs[0].stereo->tracks[0].groups.lfe = true;
    Area five;
    five.kind = AreaKind::five;
    add_clip(p, five, "six.dff", 0, 7'500);
    five.tracks[0].groups.lfe = true;
    p.discs[0].multichannel = five;
    auto issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "only LF and RF")) << messages(issues);
    EXPECT_TRUE(has(issues, Severity::error, "no LFE"));

    p.discs[0].multichannel->tracks[0].groups = {true, false, false, false};
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "at least 3 channels and no LFE"));

    p.discs[0].multichannel->kind = AreaKind::six;
    p.discs[0].multichannel->tracks[0].groups = {true, false, false, true};
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "at least 3 channels (4 with LFE)"));

    p = good_project();
    p.discs[0].stereo->tracks.clear();
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "the area has no tracks"));
    p.discs[0].stereo->tracks.resize(256, Track{0, 0, 75, {}, {}, {}, {}, {}});
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "more than 255 tracks"));
}

/// The text rules: item counts, empty items, character sets, channels, sizes and ISRCs.
TEST(SacdCheck, FindsTextProblems) {
    auto p = good_project();
    p.channels[0].charset = CharacterSet::ascii;
    auto& tracks = p.discs[0].stereo->tracks;
    tracks[0].texts[0].assign(11, TextItem{TextType::extra, false, "x"});
    tracks[1].texts[0].push_back({TextType::composer, false, ""});
    tracks[1].texts[0].push_back({TextType::arranger, false, "Café"});
    set_text(tracks[1].texts, 3, TextType::title, "Lost");
    tracks[0].isrc = "us-abc-26-00001";
    tracks[1].isrc = "USABC2600001";
    auto issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "more than 10 text items")) << messages(issues);
    EXPECT_TRUE(has(issues, Severity::warning, "a text item without text"));
    EXPECT_TRUE(has(issues, Severity::error, "\"Café\" has characters outside the character set"));
    EXPECT_TRUE(has(issues, Severity::error, "text channel 4, which the album does not have"));
    EXPECT_TRUE(has(issues, Severity::error, "the ISRC \"us-abc-26-00001\""));
    EXPECT_FALSE(has(issues, Severity::error, "the ISRC \"USABC2600001\""));

    p = good_project();
    p.channels.push_back({CharacterSet::latin1, "de"});
    set_text(p.texts, 0, TextType::message, std::string(2'000, 'm'));
    set_text(p.discs[0].stereo->texts, 0, TextType::message, std::string(1'900, 'a'));
    set_text(p.discs[0].stereo->tracks[0].texts, 0, TextType::extra, std::string(62'000, 't'));
    issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::error, "text channel 2 has no area or track text")) << messages(issues);
    EXPECT_TRUE(has(issues, Severity::error, "the limit is 1984"));
    EXPECT_TRUE(has(issues, Severity::error, "the limit is 1840"));
    EXPECT_TRUE(has(issues, Severity::error, "needs more than 30 sectors"));
}

/// The two areas of a disc must match: track counts, lengths, titles, ISRCs and genres.
TEST(SacdCheck, FindsAreasThatDoNotMatch) {
    auto p = good_project();
    Area multi;
    multi.kind = AreaKind::six;
    add_clip(p, multi, "six_dst.dff", 0, 7'000);
    add_clip(p, multi, "six_dst.dff", 0, 3'000);
    add_clip(p, multi, "six_dst.dff", 0, 3'000);
    set_text(multi.tracks[0].texts, 0, TextType::title, "Other");
    set_text(multi.tracks[1].texts, 0, TextType::title, "Two");
    multi.tracks[1].isrc = "USABC2600002";
    multi.tracks[1].genre = {GenreTable::general, 2};
    set_text(multi.tracks[2].texts, 0, TextType::title, "Three");
    p.discs[0].multichannel = multi;
    auto issues = check_project(p, options());
    EXPECT_TRUE(has(issues, Severity::warning, "has 2 track(s) and the multi-channel area has 3")) << messages(issues);
    EXPECT_TRUE(has(issues, Severity::warning, "track 1: the length is not the same"));
    EXPECT_TRUE(has(issues, Severity::warning, "track 1: the title is not the same"));
    EXPECT_TRUE(has(issues, Severity::warning, "track 2: the ISRC is not the same"));
    EXPECT_TRUE(has(issues, Severity::warning, "track 2: the genre is not the same"));
    EXPECT_FALSE(has_errors(issues));

    CheckOptions no_sync = options();
    no_sync.sync = false;
    EXPECT_TRUE(check_project(p, no_sync).empty());
}

/// ISRCs and the sizes of text in the character sets.
TEST(SacdCheck, ChecksIsrcsAndTextSizes) {
    EXPECT_TRUE(is_valid_isrc("USABC2600001"));
    EXPECT_TRUE(is_valid_isrc("GB0122600001"));
    EXPECT_FALSE(is_valid_isrc("usABC2600001"));
    EXPECT_FALSE(is_valid_isrc("USAB-2600001"));
    EXPECT_FALSE(is_valid_isrc("USABC26A0001"));
    EXPECT_FALSE(is_valid_isrc("USABC260000"));
    EXPECT_EQ(encoded_size("Cafe", CharacterSet::ascii), 4U);
    EXPECT_FALSE(encoded_size("Café", CharacterSet::ascii).has_value());
    EXPECT_EQ(encoded_size("Café", CharacterSet::latin1), 4U);
    EXPECT_FALSE(encoded_size("日本", CharacterSet::latin1).has_value());
    EXPECT_EQ(encoded_size("A日本", CharacterSet::japanese), 5U);
    EXPECT_FALSE(encoded_size("two\nlines", CharacterSet::latin1).has_value());
    EXPECT_FALSE(encoded_size("\x7f", CharacterSet::ascii).has_value());
    EXPECT_FALSE(encoded_size("\x1b", CharacterSet::latin1).has_value());
    EXPECT_EQ(encoded_size("\x1b", CharacterSet::latin1_escape), 1U);
    EXPECT_FALSE(encoded_size("x", CharacterSet::none).has_value());
    EXPECT_EQ(encoded_size("", CharacterSet::none), 0U);
    EXPECT_FALSE(encoded_size("\xc3", CharacterSet::latin1).has_value());
    EXPECT_FALSE(encoded_size("\xff", CharacterSet::japanese).has_value());
}

}  // namespace
}  // namespace dc::sacd
