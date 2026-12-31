// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/disc_codes.hpp>
#include <deckcast/db/connection.hpp>

#include <gtest/gtest.h>

#include <algorithm>

#include "analog_test_util.hpp"

namespace dc::analog {
namespace {

using namespace test;

/// A grey picture whose level tells the row.
Yuv row_ramp(u32 row, f64) {
    return {row / 700.0, 0.0, 0.0};
}

/// Runs SQL on a new or an existing database.
void run_sql(const std::filesystem::path& file, const char* sql) {
    db::Config config;
    config.file = file;
    config.wal = false;
    auto db = db::Connection::open(config);
    ASSERT_TRUE(db.ok()) << db.error().message;
    const auto done = db.value()->execute(sql);
    ASSERT_TRUE(done.ok()) << done.error().message;
}

/// Tests the names of the systems.
TEST(Capture, SystemNames) {
    EXPECT_EQ(parse_video_system("PAL_M"), VideoSystem::pal_m);
    EXPECT_EQ(parse_video_system("PAL-M"), VideoSystem::pal_m);
    EXPECT_EQ(parse_video_system("ntsc"), VideoSystem::ntsc);
    EXPECT_EQ(parse_video_system("MESECAM"), VideoSystem::secam);
    EXPECT_EQ(parse_video_system("405"), VideoSystem::other);
    for (const auto system : {VideoSystem::ntsc, VideoSystem::pal, VideoSystem::pal_m, VideoSystem::secam}) {
        EXPECT_EQ(parse_video_system(to_string(system)), system);
    }
}

/// Tests which file names belong to a set.
TEST(Capture, FileNames) {
    for (const char* name : {"a.tbc", "a.TBC", "a.tbc.json", "a.tbc.db", "a_chroma.tbc", "a.cvbs", "a.cvbsy"}) {
        EXPECT_TRUE(is_capture_file(name)) << name;
    }
    for (const char* name : {".tbc", "a.json", "a.db", "a.ldf", "a.wav", "tbc"}) {
        EXPECT_FALSE(is_capture_file(name)) << name;
    }
}

/// Tests a .tbc set with JSON metadata: the facts, the order of the rows and the levels.
TEST(Capture, ReadsTbcWithJson) {
    const ScratchFolder folder;
    TbcSetOptions options;
    options.field_extra =
        R"(,"audioSamples":735,"efmTValues":10,"vbi":{"vbiData":[1,2,3]},"dropOuts":{"fieldLine":[30],"startx":[200],"endx":[950]})";
    const auto file = write_tbc_set(folder, "disc", options, row_ramp);
    write_bytes(folder / "disc.pcm", std::vector<u8>(4 * 735 * 4));
    write_bytes(folder / "disc.efm", std::vector<u8>(40, 3));
    // Each file of the set opens it.
    for (const char* name : {"disc.tbc", "disc.tbc.json"}) {
        ASSERT_TRUE(open_capture(folder / name).ok()) << name;
    }
    auto opened = open_capture(file);
    Capture& capture = *opened.value();
    EXPECT_EQ(capture.info().system, VideoSystem::ntsc);
    EXPECT_EQ(capture.info().frames, 2U);
    EXPECT_EQ(capture.info().lines, 526U);
    EXPECT_EQ(capture.sound(0).frames, 2940U);
    EXPECT_EQ(capture.sound_position(0, 1), 1470U);
    EXPECT_EQ(capture.sound_position(0, 2), 2940U);
    EXPECT_EQ(capture.digital_span(1).offset, 20U);
    EXPECT_EQ(capture.digital_span(1).size, 20U);

    CompositeFrame frame;
    ASSERT_TRUE(capture.read(1, frame).ok());
    for (u32 row = 44; row < 520; ++row) {
        ASSERT_NEAR(frame.row(row)[500], row / 700.0, 1e-3) << row;
    }
    EXPECT_EQ(frame.codes[1], (FieldCodes{1, 2, 3}));
    ASSERT_EQ(frame.dropouts.size(), 2U);
    EXPECT_EQ(frame.dropouts[0].row, 58U);  // Line 30 of the first field.
    EXPECT_EQ(frame.dropouts[1].row, 59U);
    EXPECT_EQ(frame.dropouts[0].end, 910U);  // The end of the line limits the dropout.
    EXPECT_EQ(capture.read(2, frame).error().code, ErrorCode::invalid_argument);
}

/// Tests that a file that starts with a second field gives only complete frames.
TEST(Capture, SkipsFieldsWithoutPartner) {
    const ScratchFolder folder;
    TbcSetOptions options;
    options.starts_second = true;
    options.fields = 4;
    auto capture = open_capture(write_tbc_set(folder, "late", options, row_ramp));
    ASSERT_TRUE(capture.ok());
    ASSERT_EQ(capture.value()->info().frames, 1U);
    CompositeFrame frame;
    ASSERT_TRUE(capture.value()->read(0, frame).ok());
    EXPECT_NEAR(frame.row(100)[500], 100 / 700.0, 1e-3);
    EXPECT_NEAR(frame.row(101)[500], 101 / 700.0, 1e-3);
}

/// Tests that a video file that is shorter than its metadata has fewer frames.
TEST(Capture, ShortVideoFile) {
    const ScratchFolder folder;
    const auto file = write_tbc_set(folder, "short", {}, row_ramp);
    std::filesystem::resize_file(file, std::filesystem::file_size(file) / 4 * 3);
    auto capture = open_capture(file);
    ASSERT_TRUE(capture.ok());
    EXPECT_EQ(capture.value()->info().frames, 1U);
}

/// Tests the SQLite metadata of a .tbc set. It is used before the JSON metadata.
TEST(Capture, ReadsTbcWithDatabase) {
    const ScratchFolder folder;
    const auto file = write_tbc_set(folder, "disc", {}, row_ramp);
    run_sql(folder / "disc.tbc.db", R"sql(
        CREATE TABLE capture(capture_id INTEGER PRIMARY KEY, system TEXT, decoder TEXT, capture_notes TEXT,
            is_widescreen INT, video_sample_rate REAL, field_width INT, field_height INT, active_video_start INT,
            active_video_end INT, colour_burst_start INT, colour_burst_end INT, black_16b_ire INT, white_16b_ire INT);
        INSERT INTO capture VALUES(1,'NTSC','ld-decode','note',1,14318181.8,910,263,134,894,74,110,18048,51200);
        CREATE TABLE pcm_audio_parameters(capture_id INT, bits INT, sample_rate REAL);
        CREATE TABLE field_record(capture_id INT, field_id INT, is_first_field INT, audio_samples INT, efm_t_values INT);
        INSERT INTO field_record VALUES(1,0,1,735,5),(1,1,0,736,6),(1,2,1,735,7),(1,3,0,736,8);
        CREATE TABLE vbi(capture_id INT, field_id INT, vbi0 INT, vbi1 INT, vbi2 INT);
        INSERT INTO vbi VALUES(1,2,0,16252929,16252929),(1,99,1,1,1);
        CREATE TABLE drop_outs(capture_id INT, field_id INT, field_line INT, startx INT, endx INT);
        INSERT INTO drop_outs VALUES(1,3,41,10,20),(1,98,1,1,2);)sql");
    auto opened = open_capture(file);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    Capture& capture = *opened.value();
    EXPECT_TRUE(capture.info().widescreen);
    EXPECT_EQ(capture.info().decoder, "ld-decode");
    EXPECT_EQ(capture.info().notes, "note");
    ASSERT_EQ(capture.info().frames, 2U);
    EXPECT_EQ(capture.read_codes(1).value()[0][1], 0xF80001U);
    CompositeFrame frame;
    ASSERT_TRUE(capture.read(1, frame).ok());
    ASSERT_EQ(frame.dropouts.size(), 1U);
    EXPECT_EQ(frame.dropouts[0].row, 81U);
}

/// Tests a tape set, which has the chroma in a second file.
TEST(Capture, ReadsTapeSet) {
    const ScratchFolder folder;
    TbcSetOptions options;
    options.tape = true;
    options.video_extra = R"(,"tapeFormat":"VHS")";
    write_tbc_set(folder, "tape", options, row_ramp);
    auto capture = open_capture(folder / "tape_chroma.tbc");
    ASSERT_TRUE(capture.ok()) << capture.error().message;
    EXPECT_TRUE(capture.value()->info().separate_chroma);
    EXPECT_EQ(capture.value()->info().tape_format, "VHS");
    CompositeFrame frame;
    ASSERT_TRUE(capture.value()->read(0, frame).ok());
    ASSERT_EQ(frame.chroma.size(), frame.signal.size());
    EXPECT_NEAR(frame.chroma_row(100)[500], 0.0F, 1e-4F);
}

/// Tests the errors for sets that are not complete or are damaged.
TEST(Capture, Errors) {
    const ScratchFolder folder;
    EXPECT_EQ(open_capture(folder / "none.tbc").error().code, ErrorCode::not_found);
    EXPECT_EQ(open_capture(folder / "file.wav").error().code, ErrorCode::unsupported);
    const auto file = write_tbc_set(folder, "disc", {}, row_ramp);
    std::filesystem::resize_file(folder / "disc.tbc.json", 300);
    EXPECT_EQ(open_capture(file).error().code, ErrorCode::parse);
    std::filesystem::remove(folder / "disc.tbc.json");
    EXPECT_EQ(open_capture(file).error().code, ErrorCode::not_found);
    TbcSetOptions options;
    options.shape.width = 40;
    EXPECT_EQ(open_capture(write_tbc_set(folder, "narrow", options, row_ramp)).error().code, ErrorCode::parse);
}

/// Tests a CVBS set of both line shapes: the rows, the codes from the lines, and the dropouts.
TEST(Capture, ReadsCvbs) {
    for (const bool pal : {false, true}) {
        const ScratchFolder folder;
        const std::array<FieldCodes, 2> codes = {FieldCodes{0x8BA08D, 0xF80001, 0xF80001},
                                                 FieldCodes{0x8BA08D, 0x881DDD, 0x881DDD}};
        const auto file = write_cvbs_set(folder, "disc", pal, 2, codes, row_ramp);
        // The dropout goes from the end of line 40 (from 0) to the start of line 41.
        const u32 start = (pal ? 46536 : 37310) - 10;
        run_sql(folder / "disc.dropouts.meta",
                ("CREATE TABLE dropout_run(cvbs_file_id INT, frame_id INT, sample_start INT, sample_count INT, "
                 "severity INT); INSERT INTO dropout_run VALUES(1,1," +
                 std::to_string(start) + ",30,100),(1,7,1,1,100);")
                    .c_str());
        auto opened = open_capture(file);
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        Capture& capture = *opened.value();
        ASSERT_EQ(capture.info().frames, 2U);
        CompositeFrame frame;
        ASSERT_TRUE(capture.read(1, frame).ok());
        EXPECT_EQ(frame.codes, codes) << pal;
        EXPECT_EQ(capture.read_codes(1).value(), codes);
        for (u32 row = 44; row < 520; ++row) {
            ASSERT_NEAR(frame.row(row)[500], row / 700.0, 1e-3) << row;
            ASSERT_GE(frame.row_offset[row], 0.0F);
            ASSERT_LT(frame.row_offset[row], 1.0F);
        }
        ASSERT_EQ(frame.dropouts.size(), 2U);
        EXPECT_EQ(frame.dropouts[0].row, 80U);
        EXPECT_EQ(frame.dropouts[1].row, 82U);
        EXPECT_EQ(frame.dropouts[1].start, 0U);
        EXPECT_EQ(frame.dropouts[1].end, 20U);
    }
}

/// Tests that a raw capture gives a clear error.
TEST(Capture, RejectsRawCapture) {
    const ScratchFolder folder;
    const auto file = write_cvbs_set(folder, "raw", false, 1, {}, row_ramp, "RAW_S16_40M");
    EXPECT_EQ(open_capture(file).error().code, ErrorCode::unsupported);
}

/// Tests the meaning of the codes of LaserDiscs.
TEST(DiscCodes, Meaning) {
    const auto one = [](u32 code, VideoSystem system = VideoSystem::ntsc) {
        return decode_disc_codes({FieldCodes{0, code, code}, FieldCodes{}}, system);
    };
    EXPECT_TRUE(one(0x88FFFF).lead_in);
    EXPECT_TRUE(one(0x80EEEE).lead_out);
    EXPECT_TRUE(one(0x82CFFF).picture_stop);
    EXPECT_EQ(one(0xF80001).picture, 1U);
    EXPECT_EQ(one(0xF80001, VideoSystem::pal).picture, 80001U);
    EXPECT_EQ(one(0xF52499, VideoSystem::pal).picture, 52499U);
    EXPECT_FALSE(one(0xF0000A).picture);
    EXPECT_EQ(one(0x8A7DDD).chapter, 27U);
    const auto time = one(0xF1DD19);
    EXPECT_TRUE(time.constant_velocity);
    EXPECT_EQ(time.hours, 1U);
    EXPECT_EQ(time.minutes, 19U);
    const auto seconds = one(0x8BE429);
    EXPECT_EQ(seconds.seconds, 14U);
    EXPECT_EQ(seconds.second_picture, 29U);
    EXPECT_EQ(one(0x8DC000).cx, true);
    EXPECT_EQ(one(0x8BA000).cx, false);
    EXPECT_EQ(one(0x80D123).user, 0x80D123U);
}

/// Tests that a line without a code, or with noise, gives no code.
TEST(DiscCodes, BiphaseNoise) {
    std::vector<f32> line(910, 0.0F);
    EXPECT_EQ(read_biphase_code(line, 14318181.8), 0U);
    std::minstd_rand random(1);
    for (f32& value : line) {
        value = static_cast<f32>(random() % 1000) / 1000.0F;
    }
    EXPECT_EQ(read_biphase_code(line, 14318181.8), 0U);
    EXPECT_EQ(read_biphase_code({}, 14318181.8), 0U);
}

}  // namespace
}  // namespace dc::analog
