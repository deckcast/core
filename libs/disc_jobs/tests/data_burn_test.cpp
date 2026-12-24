// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/disc_jobs/data_burn.hpp>
#include <deckcast/disc_jobs/dvd_layer_break.hpp>
#include <deckcast/dvd/ifo.hpp>
#include <deckcast/dvd/layer_break.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "emulated_burner.hpp"
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

using cd::test::BurnerState;
using cd::test::make_drive;

/// Makes an ISO 9660 image with one file of 70000 bytes and the label DUB_TEST, and gives its bytes.
std::vector<u8> make_iso(const std::filesystem::path& file) {
    fs::IsoBuilder builder;
    std::vector<u8> text(70000);
    for (usize i = 0; i < text.size(); ++i) {
        text[i] = static_cast<u8>('a' + i % 26);
    }
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 13;
    EXPECT_TRUE(builder.add_file("/NOTES/README.TXT", text.size(), date, fs::bytes_reader(text)).ok());
    fs::IsoBuildOptions options;
    options.header.label = "DUB_TEST";
    {
        auto sink = fs::FileSink::create(file, 2048);
        EXPECT_TRUE(sink.ok());
        EXPECT_TRUE(builder.build(*sink.value(), options).ok());
    }
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Gives the sectors that the emulated writer has, in order, as one byte stream.
std::vector<u8> written(const BurnerState& state, usize sectors) {
    std::vector<u8> out;
    for (const auto& [lba, sector] : state.sectors) {
        if (out.size() < sectors * 2048) {
            out.insert(out.end(), sector.begin(), sector.end());
        }
    }
    return out;
}

/// Reads the label and the size of an ISO image, and refuses files that are not whole sectors.
TEST(DataBurn, ReadsImage) {
    test::TestDir dir;
    const auto iso = dir.path() / "disc.iso";
    const auto bytes = make_iso(iso);
    auto image = read_data_image(iso);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_TRUE(image.value().iso9660);
    EXPECT_EQ(image.value().label, "DUB_TEST");
    EXPECT_EQ(image.value().sectors, static_cast<s64>(bytes.size() / 2048));

    const auto raw = dir.path() / "raw.img";
    std::ofstream(raw, std::ios::binary) << std::string(4096, 'x');
    image = read_data_image(raw);
    ASSERT_TRUE(image.ok());
    EXPECT_FALSE(image.value().iso9660);
    EXPECT_EQ(image.value().sectors, 2);

    const auto odd = dir.path() / "odd.iso";
    std::ofstream(odd, std::ios::binary) << std::string(3000, 'x');
    EXPECT_EQ(read_data_image(odd).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(read_data_image(dir.path() / "none.iso").error().code, ErrorCode::not_found);

    EXPECT_TRUE(is_data_image_name("backup.ISO"));
    EXPECT_TRUE(is_data_image_name("disc.udf"));
    EXPECT_FALSE(is_data_image_name("album.cue"));
}

/// Burns an ISO image to a CD-R and to a DVD+R, and compares the sectors with the file.
TEST(DataBurn, BurnsCdAndDvd) {
    test::TestDir dir;
    const auto iso = dir.path() / "disc.iso";
    const auto bytes = make_iso(iso);
    for (const u16 kind : {cd::profile::cd_r, cd::profile::dvd_plus_r}) {
        auto state = std::make_shared<BurnerState>();
        state->profile = kind;
        state->last_lead_out = 2295104;
        auto drive = make_drive(state);
        f64 last = 0.0;
        auto result = DataBurnJob(drive, iso, {}).run(fraction_control([&](f64 p) { last = p; }));
        ASSERT_TRUE(result.ok()) << result.error().message;
        EXPECT_TRUE(state->error.empty()) << state->error;
        EXPECT_EQ(result.value().copies, 1);
        ASSERT_EQ(result.value().discs.size(), 1U);
        EXPECT_EQ(result.value().discs[0].profile, kind);
        EXPECT_EQ(written(*state, bytes.size() / 2048), bytes);
        EXPECT_DOUBLE_EQ(last, 1.0);
    }
}

/// Writes two copies (the job asks for the second disc), keeps a disc appendable, and gives the line of
/// each disc.
TEST(DataBurn, CopiesAndDescription) {
    test::TestDir dir;
    const auto iso = dir.path() / "disc.iso";
    (void)make_iso(iso);
    auto state = std::make_shared<BurnerState>();
    state->profile = cd::profile::bd_r_sequential;
    state->last_lead_out = 12219392;
    auto drive = make_drive(state);
    DataBurnSettings settings;
    settings.copies = 2;
    settings.keep_appendable = true;
    int asked = 0;
    auto result = DataBurnJob(drive, iso, settings, [&](int copy) {
                      asked = copy;
                      *state = BurnerState{};
                      state->profile = cd::profile::bd_r_sequential;
                      state->last_lead_out = 12219392;
                      return true;
                  }).run();
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(result.value().copies, 2);
    EXPECT_TRUE(result.value().discs[1].appendable);
    EXPECT_EQ(describe_data_disc(result.value().discs[1], false), "BD-R: 131.1 KB at LBA 0, appendable");
    EXPECT_EQ(describe_data_disc(result.value().discs[1], true), "BD-R: 131.1 KB at LBA 0, simulated");

    settings.keep_appendable = false;
    *state = BurnerState{};
    state->profile = cd::profile::bd_r_sequential;
    state->last_lead_out = 12219392;
    auto stopped = DataBurnJob(drive, iso, settings, [](int) { return false; }).run();
    ASSERT_TRUE(stopped.ok());
    EXPECT_TRUE(stopped.value().stopped);
    EXPECT_EQ(stopped.value().copies, 1);
}

/// Sets the layer break of a DVD+R DL, names it in the line of the disc, and keeps the value of the drive
/// for a balanced break of data that fits on layer 0 or of a disc with one layer.
TEST(DataBurn, LayerBreak) {
    test::TestDir dir;
    const auto iso = dir.path() / "disc.iso";
    (void)make_iso(iso);
    auto state = std::make_shared<BurnerState>();
    state->profile = cd::profile::dvd_plus_r_dl;
    state->last_lead_out = 4173824;
    state->l0_capacity = 32;
    auto drive = make_drive(state);
    DataBurnSettings settings;
    settings.layer_break = 32;
    auto result = DataBurnJob(drive, iso, settings).run();
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(state->layer_breaks, (std::vector<u32>{32}));
    EXPECT_EQ(describe_data_disc(result.value().discs[0], false),
              "DVD+R DL: 131.1 KB at LBA 0, closed, layer break at sector 32");

    for (const u16 kind : {cd::profile::dvd_plus_r_dl, cd::profile::dvd_plus_r}) {
        *state = BurnerState{};
        state->profile = kind;
        state->last_lead_out = 4173824;
        settings.layer_break = kBalancedLayerBreak;
        auto balanced = DataBurnJob(drive, iso, settings).run();
        ASSERT_TRUE(balanced.ok()) << balanced.error().message;
        EXPECT_TRUE(state->layer_breaks.empty());
        EXPECT_EQ(balanced.value().discs[0].layer_break, 0);
    }
}

/// Refuses a bad number of copies and a test write on DVD+R, and stops when cancel becomes true.
TEST(DataBurn, RefusalsAndCancel) {
    test::TestDir dir;
    const auto iso = dir.path() / "disc.iso";
    (void)make_iso(iso);
    auto state = std::make_shared<BurnerState>();
    state->profile = cd::profile::dvd_plus_r;
    state->last_lead_out = 2295104;
    auto drive = make_drive(state);
    DataBurnSettings settings;
    settings.copies = 0;
    EXPECT_EQ(DataBurnJob(drive, iso, settings).run().error().code, ErrorCode::invalid_argument);
    settings.copies = 1;
    settings.test_write = true;
    EXPECT_EQ(DataBurnJob(drive, iso, settings).run().error().code, ErrorCode::invalid_argument);

    settings.test_write = false;
    std::atomic<bool> cancel{false};
    auto result = DataBurnJob(drive, iso, settings).run(fraction_control([&](f64 p) { cancel = p > 0.2; }, &cancel));
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, ErrorCode::conflict);
    EXPECT_EQ(result.error().message, "The burn was cancelled");
}

/// Verifies each disc after the write: the same disc, a sector that cannot be read, and a sector that
/// reads different data.
TEST(DataBurn, VerifiesDisc) {
    test::TestDir dir;
    const auto iso = dir.path() / "disc.iso";
    const auto bytes = make_iso(iso);
    const auto sectors = static_cast<s64>(bytes.size() / 2048);
    auto state = std::make_shared<BurnerState>();
    state->profile = cd::profile::dvd_plus_r;
    state->last_lead_out = 2295104;
    auto drive = make_drive(state);
    DataBurnSettings settings;
    settings.verify = true;
    auto result = DataBurnJob(drive, iso, settings).run();
    ASSERT_TRUE(result.ok()) << result.error().message;
    ASSERT_EQ(result.value().verified.size(), 1U);
    const auto& same = result.value().verified[0];
    EXPECT_TRUE(same.ok());
    EXPECT_EQ(same.sectors, sectors);
    EXPECT_EQ(same.image_md5, same.disc_md5);
    EXPECT_EQ(same.image_md5.size(), 32U);
    EXPECT_EQ(describe_data_verify(same), "Verify: the disc is the same as the image (MD5 " + same.disc_md5 + ")");

    state->bad_reads.insert(3);
    state->sectors.at(20)[100] ^= 0xFF;
    auto checked = verify_data_disc(drive, iso, 0, sectors);
    ASSERT_TRUE(checked.ok()) << checked.error().message;
    EXPECT_FALSE(checked.value().ok());
    EXPECT_EQ(checked.value().different, (std::vector<s32>{3, 20}));
    EXPECT_EQ(checked.value().different_count, 2);
    EXPECT_EQ(checked.value().unreadable, 1);
    EXPECT_NE(checked.value().image_md5, checked.value().disc_md5);
    EXPECT_EQ(
        describe_data_verify(checked.value()),
        "Verify: 2 of " + std::to_string(sectors) + " sectors are not the same, 1 could not be read, first at LBA 3");

    settings.test_write = true;
    *state = BurnerState{};
    auto simulated = DataBurnJob(drive, iso, settings).run();
    ASSERT_TRUE(simulated.ok()) << simulated.error().message;
    EXPECT_TRUE(simulated.value().verified.empty());
}

/// Checks the preset for MP3 players: one closed session with the write type of the drive.
TEST(DataBurn, Mp3DiscPreset) {
    DataBurnSettings burn;
    burn.keep_appendable = true;
    burn.mode = cd::DataWriteMode::incremental;
    apply_mp3_disc_preset(burn);
    EXPECT_FALSE(burn.keep_appendable);
    EXPECT_EQ(burn.mode, cd::DataWriteMode::automatic);
}

/// Finds the layer break of a DVD-Video volume: a VOBU on an ECC block after the middle of the disc.
TEST(DataBurn, FindsTheLayerBreakOfADvdVideo) {
    dvd::TitleSetIfo vts;
    dvd::IfoPgc pgc;
    pgc.programs = {1};
    pgc.cells.resize(1);
    vts.title_pgcs.push_back(pgc);
    vts.chapters.push_back({{1, 1}});
    vts.title_cells = {{1, 1, 0, 2'999'999}};
    // 16 VOBUs in a row, so that one of them is on an ECC block at each start of the title.
    vts.title_vobus = {0};
    for (u32 i = 0; i < dvd::kEccSectors; ++i) {
        vts.title_vobus.push_back(1'600'000 + i);
    }
    vts.time_maps.push_back({});
    vts.title_vob_sectors = 3'000'000;
    const auto ifo = dvd::write_title_set_ifo(vts);

    const test::TestDir dir;
    const auto file = dir.path() / "dvd.iso";
    fs::IsoBuilder builder;
    const fs::DateTime date{2026, 12, 24, 0, 0, 0, 0};
    ASSERT_TRUE(builder.add_folder("/VIDEO_TS", date).ok());
    ASSERT_TRUE(builder.add_file("/VIDEO_TS/VTS_01_0.IFO", ifo.size(), date, fs::bytes_reader(ifo)).ok());
    {
        auto sink = fs::FileSink::create(file, 2048);
        ASSERT_TRUE(sink.ok());
        ASSERT_TRUE(builder.build(*sink.value(), {}).ok());
    }
    auto source = fs::FileSource::open(file, 2048);
    ASSERT_TRUE(source.ok());
    auto volume = fs::open_iso9660(*source.value());
    ASSERT_TRUE(volume.ok());
    const u64 found = dvd_video_layer_break(volume.value(), 3'000'000);
    EXPECT_EQ(found % dvd::kEccSectors, 0U);
    EXPECT_GE(found, 1'600'000U);
    EXPECT_LT(found, 1'601'000U);
    // An image that fits on one layer has no break.
    EXPECT_EQ(dvd_video_layer_break(volume.value(), 1'000'000), 0U);
}

}  // namespace
}  // namespace dc::disc_jobs
