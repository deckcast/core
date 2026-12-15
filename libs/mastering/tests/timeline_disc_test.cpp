// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/cd/ddp.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/mastering/timeline_disc.hpp>
#include <deckcast/mastering/timeline_project.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

using dc::f32;
using dc::f64;
using dc::s32;
using dc::s64;
using dc::u64;
using dc::u8;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::formats::PcmAudio;
using namespace dc::mastering;  // NOLINT(google-build-using-namespace): the test uses many names.

/// Makes stereo audio where each frame k holds (k mod 1000) / 4000 on the left and minus that on the right.
std::shared_ptr<const PcmAudio> pattern(s64 seconds) {
    auto a = std::make_shared<PcmAudio>();
    a->sample_rate = 44100;
    a->channels = 2;
    a->samples.resize(static_cast<usize>(seconds) * 44100 * 2);
    for (usize k = 0; k < a->samples.size() / 2; ++k) {
        const f32 v = static_cast<f32>(k % 1000) / 4000.0F;
        a->samples[k * 2] = v;
        a->samples[k * 2 + 1] = -v;
    }
    return a;
}

/// A small disc: two tracks of 6 s and 5 s with a pause of 1 s, an index in track 1, and the disc data.
struct Disc {
    Timeline timeline;  ///< The timeline.
    MediaAudio audio;   ///< The audio.
    u64 first{0};       ///< The first event.
    u64 second{0};      ///< The second event.

    /// Builds the disc.
    Disc() {
        DiscData d;
        d.title = "Album";
        d.performer = "Artist";
        d.upc = "4006381333931";
        d.default_pause = 75;
        EXPECT_TRUE(timeline.set_disc(d).ok());
        first = add(6);
        second = add(5);
        EXPECT_TRUE(timeline.add_index(150).ok());
        TrackData t;
        t.title = "First";
        t.isrc = "usabc2600001";
        t.pre_emphasis = true;
        EXPECT_TRUE(timeline.set_track_data(timeline.tracks()[0].id, t).ok());
    }

    /// Adds a media file with the pattern and appends it.
    u64 add(s64 seconds) {
        Media m;
        m.name = "Song";
        m.samples = seconds * 44100;
        const u64 id = timeline.add_media(m).value();
        audio[id] = pattern(seconds);
        return timeline.append_media(id).value();
    }
};

/// Removes a folder and its files. An error (a file that is still open on Windows) is ignored.
void remove_dir(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

/// Gives a fresh temporary folder.
std::filesystem::path temp_dir(const std::string& name) {
    auto dir = std::filesystem::temp_directory_path() / ("dc_timeline_disc_" + name);
    remove_dir(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

/// Checks the forms of ISRCs and catalogue numbers.
TEST(TimelineDisc, IsrcAndUpc) {
    EXPECT_TRUE(valid_isrc("USABC2600001"));
    EXPECT_TRUE(valid_isrc("gbx1z9912345"));
    EXPECT_FALSE(valid_isrc("US-ABC-26-00001"));
    EXPECT_FALSE(valid_isrc("1SABC2600001"));
    EXPECT_FALSE(valid_isrc("USABC26A0001"));
    EXPECT_TRUE(valid_upc("4006381333931"));
    EXPECT_FALSE(valid_upc("4006381333932"));
    EXPECT_FALSE(valid_upc("400638133393"));
}

/// Checks the layout from the markers: lengths, the pause, the index, the flags and the text.
TEST(TimelineDisc, LayoutFromMarkers) {
    Disc d;
    const auto disc = make_disc(d.timeline.state());
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const auto& l = disc.value().layout;
    ASSERT_EQ(l.tracks.size(), 2U);
    EXPECT_EQ(disc.value().first_sector, 0);
    EXPECT_EQ(l.tracks[0].sectors, 450);
    EXPECT_EQ(l.tracks[0].pregap, 0);
    EXPECT_EQ(l.tracks[0].indexes, (std::vector<s32>{150}));
    EXPECT_EQ(l.tracks[0].isrc, "USABC2600001");
    EXPECT_TRUE(l.tracks[0].pre_emphasis);
    EXPECT_EQ(l.tracks[1].pregap, 75);
    EXPECT_EQ(l.tracks[1].sectors, 375);
    EXPECT_EQ(disc.value().sectors, 450 + 75 + 375);
    EXPECT_EQ(l.mcn, "4006381333931");
    ASSERT_TRUE(l.cd_text.has_value());
    EXPECT_EQ(l.cd_text->blocks[0].album.title, "Album");
    EXPECT_EQ(l.cd_text->blocks[0].tracks[0].title, "First");
    EXPECT_TRUE(disc.value().warnings.empty());
}

/// Checks the Red Book errors and warnings.
TEST(TimelineDisc, ChecksTheRules) {
    Disc d;
    TrackData bad;
    bad.isrc = "XX";
    ASSERT_TRUE(d.timeline.set_track_data(d.timeline.tracks()[1].id, bad).ok());
    auto issues = check_disc(d.timeline.state());
    ASSERT_EQ(issues.size(), 1U);
    EXPECT_EQ(issues[0].level, DiscIssueLevel::error);
    EXPECT_EQ(make_disc(d.timeline.state()).error().code, ErrorCode::invalid_argument);

    Disc e;
    ASSERT_TRUE(e.timeline.add_track(300, 0).ok());  // track 1 becomes 4 s, the new track 2 s
    issues = check_disc(e.timeline.state());
    ASSERT_FALSE(issues.empty());
    EXPECT_NE(issues[0].message.find("shorter than 4 seconds"), std::string::npos);

    Disc w;
    DiscData data = w.timeline.disc();
    data.upc = "4006381333932";
    ASSERT_TRUE(w.timeline.set_disc(data).ok());
    ASSERT_TRUE(w.timeline.move_track(w.timeline.tracks()[0].id, 30, 0).ok());
    issues = check_disc(w.timeline.state());
    ASSERT_EQ(issues.size(), 2U);  // audio before track 1, and the check digit
    for (const auto& i : issues) {
        EXPECT_EQ(i.level, DiscIssueLevel::warning) << i.message;
    }
    const auto disc = make_disc(w.timeline.state());
    ASSERT_TRUE(disc.ok());
    EXPECT_EQ(disc.value().first_sector, 30);
    EXPECT_EQ(disc.value().warnings.size(), 2U);

    Disc longer;
    data = longer.timeline.disc();
    data.cd_minutes = 1;
    ASSERT_TRUE(longer.timeline.set_disc(data).ok());
    const u64 big = longer.add(70);
    ASSERT_NE(longer.timeline.find_event(big), nullptr);
    issues = check_disc(longer.timeline.state());
    ASSERT_EQ(issues.size(), 1U);
    EXPECT_NE(issues[0].message.find("longer than a 1-minute disc"), std::string::npos);

    Timeline empty;
    EXPECT_EQ(check_disc(empty.state()).size(), 1U);
}

/// Checks that a DDP export reads back with the same layout and the 16-bit audio of the timeline.
TEST(TimelineDisc, DdpExportReadsBack) {
    Disc d;
    const auto dir = temp_dir("ddp");
    DiscExportOptions options;
    options.audio.dither = false;
    const auto report = export_timeline_ddp(dir, d.timeline.state(), d.audio, options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().clipped, 0);
    ASSERT_TRUE(report.value().clips.has_value());
    EXPECT_EQ(report.value().clips->clips, 0);
    EXPECT_TRUE(std::filesystem::exists(dir / "PQSHEET.TXT"));
    const auto image = dc::cd::read_ddp(dir);
    ASSERT_TRUE(image.ok()) << image.error().message;
    ASSERT_EQ(image.value().layout.tracks.size(), 2U);
    EXPECT_EQ(image.value().layout.tracks[1].pregap, 75);
    EXPECT_EQ(image.value().layout.tracks[0].indexes, (std::vector<s32>{150}));
    EXPECT_EQ(image.value().layout.mcn, "4006381333931");
    {
        // The source keeps the image file open; close it before the folder is removed (Windows).
        auto source = dc::cd::ddp_audio_source(image.value());
        ASSERT_TRUE(source.ok());
        std::vector<u8> bytes(900 * 2352);
        ASSERT_TRUE(source.value()(bytes).ok());
        /// Reads the left sample of a frame.
        const auto left = [&](usize frame) {
            return static_cast<dc::s16>(static_cast<dc::u16>(bytes[frame * 4] | (bytes[frame * 4 + 1] << 8U)));
        };
        EXPECT_EQ(left(0), 0);
        EXPECT_EQ(left(500), 4096);              // 500/4000 × 32768
        EXPECT_EQ(left(450 * 588 + 10), 0);      // the pause
        EXPECT_EQ(left(525 * 588 + 250), 2048);  // track 2, frame 250
    }
    const auto checks = dc::cd::verify_ddp_checksums(dir);
    ASSERT_TRUE(checks.ok());
    EXPECT_TRUE(std::all_of(checks.value().begin(), checks.value().end(), [](const auto& c) { return c.ok; }));
    remove_dir(dir);
}

/// Checks the WAV and CUE export.
TEST(TimelineDisc, WavCueExport) {
    Disc d;
    const auto dir = temp_dir("wav");
    const auto report = export_timeline_wav_cue(dir, "Album", d.timeline.state(), d.audio);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto wav = dc::formats::read_wav(dir / "Album.wav");
    ASSERT_TRUE(wav.ok());
    EXPECT_EQ(wav.value().frames(), 900U * 588U);
    const auto cue = dc::formats::read_cue(dir / "Album.cue");
    ASSERT_TRUE(cue.ok());
    const auto& c = cue.value();
    EXPECT_EQ(c.catalog, "4006381333931");
    EXPECT_EQ(c.title, "Album");
    ASSERT_EQ(c.files.size(), 1U);
    EXPECT_EQ(c.files[0].path, "Album.wav");
    ASSERT_EQ(c.files[0].tracks.size(), 2U);
    const auto& t1 = c.files[0].tracks[0];
    EXPECT_EQ(t1.isrc, "USABC2600001");
    EXPECT_EQ(t1.flags, (std::vector<std::string>{"PRE"}));
    ASSERT_EQ(t1.indexes.size(), 2U);
    EXPECT_EQ(t1.indexes[1].number, 2);
    EXPECT_EQ(t1.indexes[1].frames, 150U);
    const auto& t2 = c.files[0].tracks[1];
    ASSERT_EQ(t2.indexes.size(), 2U);
    EXPECT_EQ(t2.indexes[0].number, 0);
    EXPECT_EQ(t2.indexes[0].frames, 450U);
    EXPECT_EQ(t2.indexes[1].frames, 525U);
    remove_dir(dir);
}

/// Checks that a clip stops the export, and that the mastering chain runs in place of the dither.
TEST(TimelineDisc, ClipsAndMastering) {
    Disc d;
    ASSERT_TRUE(d.timeline.set_gain(d.first, 6.0, false).ok());
    ASSERT_TRUE(d.timeline.set_gain(d.second, 6.0, false).ok());
    const auto dir = temp_dir("clip");
    auto audio = std::make_shared<PcmAudio>(*d.audio.begin()->second);
    for (usize k = 0; k < audio->samples.size(); ++k) {
        audio->samples[k] *= 4.0F;
    }
    d.audio.begin()->second = audio;
    const auto clipped = export_timeline_wav_cue(dir, "x", d.timeline.state(), d.audio);
    ASSERT_FALSE(clipped.ok());
    EXPECT_EQ(clipped.error().code, ErrorCode::conflict);
    EXPECT_NE(clipped.error().message.find("Possible digital clipping"), std::string::npos);

    DiscExportOptions options;
    options.audio.master = MasteringSettings{};
    options.audio.master->target_lufs = -16.0;
    const auto mastered = export_timeline_wav_cue(dir, "x", d.timeline.state(), d.audio, options);
    ASSERT_TRUE(mastered.ok()) << mastered.error().message;
    ASSERT_TRUE(mastered.value().mastering.has_value());
    EXPECT_EQ(mastered.value().clipped, 0);
    EXPECT_LT(mastered.value().mastering->output_true_peak_db, 0.0);
    options.audio.master->dither_bits = 24;
    EXPECT_EQ(export_timeline_wav_cue(dir, "x", d.timeline.state(), d.audio, options).error().code,
              ErrorCode::invalid_argument);
    remove_dir(dir);
}

/// Checks that a project goes through JSON and back without a change, and the refusals.
TEST(TimelineProject, JsonRoundTrip) {
    Disc d;
    ASSERT_TRUE(d.timeline.set_fades(d.first, Fade{FadeShape::smooth, 30}, Fade{FadeShape::sharp, 40}).ok());
    ASSERT_TRUE(d.timeline.set_volume_envelope(d.first, {{0, -3.0}, {100, silence_db}}).ok());
    ASSERT_TRUE(d.timeline.set_pan_envelope(d.second, {{10, 0.5}}).ok());
    ASSERT_TRUE(d.timeline.set_effects(d.second, {EventEffect{"eq3", {{"low", 2.5F}}, true}}).ok());
    const auto moved = d.timeline.move_event(d.second, 600, 1, false);
    ASSERT_TRUE(moved.ok()) << moved.error().message;
    const auto text = timeline_to_json(d.timeline.state());
    const auto back = timeline_from_json(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), d.timeline.state());
    const auto dir = temp_dir("project");
    ASSERT_TRUE(write_timeline_project(dir / "a.dccd", d.timeline.state()).ok());
    const auto read = read_timeline_project(dir / "a.dccd");
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value(), d.timeline.state());
    remove_dir(dir);
    EXPECT_EQ(timeline_from_json("{}").error().code, ErrorCode::parse);
    EXPECT_EQ(timeline_from_json("not json").error().code, ErrorCode::parse);
    EXPECT_EQ(timeline_from_json(R"({"format":"deckcast-cd-project","version":99})").error().code,
              ErrorCode::unsupported);
    EXPECT_FALSE(timeline_from_json(R"({"format":"deckcast-cd-project","version":1,"next_id":5,
        "events":[{"id":1,"media":7,"length":10}]})")
                     .ok());
}

/// Gives a media entry of a number of sectors.
Media media_sectors(s64 sectors) {
    Media m;
    m.name = "f";
    m.samples = sectors * 588;
    return m;
}

/// Checks the import of a sheet with one file: INDEX 00, INDEX 02, a PREGAP, text and flags.
TEST(TimelineProject, CueImportOneFile) {
    const auto sheet = dc::formats::parse_cue(
        "CATALOG 4006381333931\r\nPERFORMER \"Artist\"\r\nTITLE \"Album\"\r\nFILE \"a.wav\" WAVE\r\n"
        "  TRACK 01 AUDIO\r\n    TITLE \"One\"\r\n    ISRC USABC2600001\r\n    INDEX 01 00:00:00\r\n"
        "    INDEX 02 00:02:00\r\n"
        "  TRACK 02 AUDIO\r\n    FLAGS DCP\r\n    INDEX 00 00:10:00\r\n    INDEX 01 00:12:00\r\n"
        "  TRACK 03 AUDIO\r\n    PREGAP 00:01:00\r\n    INDEX 01 00:20:00\r\n");
    ASSERT_TRUE(sheet.ok());
    const std::vector<Media> files{media_sectors(30 * 75)};
    const auto state = timeline_from_cue(sheet.value(), files);
    ASSERT_TRUE(state.ok()) << state.error().message;
    const auto& s = state.value();
    ASSERT_EQ(s.events.size(), 2U);
    EXPECT_EQ(s.events[0].start, 0);
    EXPECT_EQ(s.events[0].length, 20 * 75);
    EXPECT_EQ(s.events[1].start, 21 * 75);
    EXPECT_EQ(s.events[1].offset, sector_to_samples(20 * 75));
    ASSERT_EQ(s.tracks.size(), 3U);
    EXPECT_EQ(s.tracks[0].data.title, "One");
    EXPECT_EQ(s.tracks[0].data.isrc, "USABC2600001");
    EXPECT_EQ(s.tracks[1].position, 12 * 75);
    EXPECT_EQ(s.tracks[1].pause, 2 * 75);
    EXPECT_TRUE(s.tracks[1].data.copy_permitted);
    EXPECT_EQ(s.tracks[2].position, 21 * 75);
    EXPECT_EQ(s.tracks[2].pause, 75);
    ASSERT_EQ(s.indexes.size(), 1U);
    EXPECT_EQ(s.indexes[0].position, 150);
    EXPECT_EQ(s.disc.upc, "4006381333931");
    EXPECT_EQ(s.disc.title, "Album");
    const auto disc = make_disc(s);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    EXPECT_EQ(disc.value().layout.tracks[2].pregap, 75);
}

/// Checks the import of an EAC sheet with one file for each track and INDEX 00 in the file before.
TEST(TimelineProject, CueImportEacFiles) {
    const auto sheet = dc::formats::parse_cue(
        "FILE \"01.wav\" WAVE\r\n  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n"
        "  TRACK 02 AUDIO\r\n    INDEX 00 00:08:00\r\nFILE \"02.wav\" WAVE\r\n    INDEX 01 00:00:00\r\n");
    ASSERT_TRUE(sheet.ok());
    const std::vector<Media> files{media_sectors(10 * 75), media_sectors(6 * 75)};
    const auto state = timeline_from_cue(sheet.value(), files);
    ASSERT_TRUE(state.ok()) << state.error().message;
    const auto& s = state.value();
    ASSERT_EQ(s.events.size(), 2U);
    EXPECT_EQ(s.events[1].start, 10 * 75);
    ASSERT_EQ(s.tracks.size(), 2U);
    EXPECT_EQ(s.tracks[1].position, 10 * 75);
    EXPECT_EQ(s.tracks[1].pause, 2 * 75);
    EXPECT_EQ(timeline_from_cue(sheet.value(), std::vector<Media>{files[0]}).error().code, ErrorCode::invalid_argument);
    const auto data =
        dc::formats::parse_cue("FILE \"x.bin\" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n");
    ASSERT_TRUE(data.ok());
    EXPECT_EQ(timeline_from_cue(data.value(), std::vector<Media>{files[0]}).error().code, ErrorCode::unsupported);
}

}  // namespace
