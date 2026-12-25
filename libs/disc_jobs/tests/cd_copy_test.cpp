// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/formats/cue.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include <deckcast/disc_jobs/cd_copy.hpp>
#include <deckcast/disc_jobs/cue_burn.hpp>
#include "emulated_burner.hpp"
#include "emulated_disc.hpp"
#include "raw_disc.hpp"
#include "reading_burner.hpp"
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

using cd::test::BurnerState;
using cd::test::EmulatedDisc;
using cd::test::EmulatedReader;
using cd::test::make_drive;

/// The layout of the test disc: three tracks, a pregap of 1 s before track 2, an index mark in
/// track 3, an ISRC on track 1 and a catalogue number.
cd::DiscLayout truth() {
    cd::DiscLayout layout;
    cd::BurnTrack one;
    one.sectors = 400;
    one.isrc = "GBAYE9900001";
    cd::BurnTrack two;
    two.sectors = 350;
    two.pregap = 75;
    cd::BurnTrack three;
    three.sectors = 500;
    three.pregap = 150;
    three.indexes = {200};
    layout.tracks = {one, two, three};
    layout.mcn = "0724384960650";
    return layout;
}

/// Gives the TOC of a layout.
cd::Toc toc_of(const cd::DiscLayout& layout) {
    cd::Toc toc;
    const auto starts = cd::layout_track_starts(layout);
    for (usize t = 0; t < starts.size(); ++t) {
        cd::TocTrack track;
        track.number = static_cast<int>(t) + 1;
        track.lba = starts[t];
        toc.tracks.push_back(track);
    }
    toc.leadout = cd::layout_sectors(layout);
    return toc;
}

/// Gives the Q sub-channel of a layout: an ISRC at sectors 7 mod 50, the catalogue number at sectors
/// 3 mod 97, and otherwise the position with the index.
cd::QSource q_of(const cd::DiscLayout& layout) {
    return [layout](s32 lba) -> Result<cd::QSubchannel> {
        const auto starts = cd::layout_track_starts(layout);
        usize t = 0;
        while (t + 1 < starts.size() && lba >= starts[t + 1] - layout.tracks[t + 1].pregap) {
            ++t;
        }
        cd::QSubchannel q;
        q.crc_ok = true;
        if (lba % 50 == 7 && !layout.tracks[t].isrc.empty()) {
            q.kind = cd::QKind::isrc;
            q.isrc = layout.tracks[t].isrc;
            return q;
        }
        if (lba % 97 == 3 && !layout.mcn.empty()) {
            q.kind = cd::QKind::catalog;
            q.catalog = layout.mcn;
            return q;
        }
        q.kind = cd::QKind::position;
        q.track = static_cast<int>(t) + 1;
        q.absolute = lba;
        if (lba < starts[t]) {
            q.index = 0;
            q.relative = starts[t] - lba;
        } else {
            const auto& indexes = layout.tracks[t].indexes;
            q.index = 1 + static_cast<int>(std::count_if(indexes.begin(), indexes.end(),
                                                         [&](s32 i) { return i <= lba - starts[t]; }));
            q.relative = lba - starts[t];
        }
        return q;
    };
}

/// Gives the CD-TEXT of the test disc.
cd::CdText text_of() {
    cd::CdTextBlock block;
    block.language = 0x09;
    block.album.title = "Rip. Tag. Mix.";
    block.album.performer = "The Example Band";
    for (const char* title : {"One", "Two", "Three"}) {
        cd::CdTextEntry entry;
        entry.title = title;
        block.tracks.push_back(entry);
    }
    cd::CdText text;
    text.blocks.push_back(block);
    return text;
}

/// Gives the program area that the emulated writer has, from LBA 0.
std::vector<u8> program_area(const BurnerState& state) {
    std::vector<u8> out;
    for (const auto& [lba, sector] : state.sectors) {
        if (lba >= 0) {
            out.insert(out.end(), sector.begin(), sector.end());
        }
    }
    return out;
}

/// The parts of a copy test: the source disc, its reader and the settings.
struct Fixture {
    test::TestDir dir;
    cd::DiscLayout layout{truth()};
    EmulatedDisc disc{{}, 0};
    std::unique_ptr<EmulatedReader> reader;
    CopySource source;
    CopySettings settings;

    /// Makes the disc of the layout and the source.
    Fixture() {
        disc.toc = toc_of(layout);
        reader = std::make_unique<EmulatedReader>(disc, true);
        source.toc = disc.toc;
        source.q = q_of(layout);
        source.reader = reader.get();
        source.cd_text = text_of();
        settings.temp_dir = dir.path();
        settings.rip.defeat_cache = false;
    }
};

/// Reads the test disc to an image, checks the layout, the BIN file and the CUE sheet, and checks
/// that the burn plan of the CUE sheet gives the same layout.
TEST(CdCopy, ReadsImage) {
    Fixture f;
    auto image = read_copy_image(f.source, f.settings);
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& layout = image.value().layout;
    ASSERT_EQ(layout.tracks.size(), 3U);
    EXPECT_EQ(layout.mcn, "0724384960650");
    EXPECT_EQ(layout.tracks[0].isrc, "GBAYE9900001");
    EXPECT_EQ(layout.tracks[1].pregap, 75);
    EXPECT_EQ(layout.tracks[2].indexes, std::vector<s32>{200});
    ASSERT_TRUE(layout.cd_text.has_value());
    EXPECT_TRUE(image.value().rip.ok());
    const auto sectors = cd::layout_sectors(layout);
    EXPECT_EQ(std::filesystem::file_size(image.value().bin), static_cast<std::uintmax_t>(sectors) * 2352U);

    auto plan = read_cue_burn(image.value().cue);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto& replanned = plan.value().layout;
    ASSERT_EQ(replanned.tracks.size(), 3U);
    for (usize t = 0; t < 3; ++t) {
        EXPECT_EQ(replanned.tracks[t].sectors, layout.tracks[t].sectors) << t;
        EXPECT_EQ(replanned.tracks[t].pregap, layout.tracks[t].pregap) << t;
        EXPECT_EQ(replanned.tracks[t].indexes, layout.tracks[t].indexes) << t;
        EXPECT_EQ(replanned.tracks[t].isrc, layout.tracks[t].isrc) << t;
    }
    EXPECT_EQ(replanned.mcn, layout.mcn);
    ASSERT_TRUE(replanned.cd_text.has_value());
    EXPECT_EQ(replanned.cd_text->blocks[0].tracks[2].title, "Three");
}

/// Writes two copies from the image with one drive: the job asks for the first disc too.
TEST(CdCopy, WritesCopiesWithOneDrive) {
    Fixture f;
    auto image = read_copy_image(f.source, f.settings);
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto expected = f.disc.bytes(0, s64{cd::layout_sectors(image.value().layout)} * 2352);

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    f.settings.copies = 2;
    std::vector<int> asked;
    int good = 0;
    auto report = CopyWriteJob(drive, image.value(), f.settings, true, [&](int copy) {
                      asked.push_back(copy);
                      good += program_area(*state) == expected ? 1 : 0;
                      *state = BurnerState{};
                      return true;
                  }).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().copies, 2);
    EXPECT_EQ(asked, (std::vector<int>{1, 2}));
    EXPECT_EQ(good, 1);
    EXPECT_EQ(program_area(*state), expected);
    EXPECT_TRUE(state->error.empty()) << state->error;
}

/// Writes one copy with a second drive: no question, and a stop before the second disc.
TEST(CdCopy, TwoDrivesAndStop) {
    Fixture f;
    f.source.cd_text.reset();
    auto image = read_copy_image(f.source, f.settings);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_FALSE(image.value().layout.cd_text.has_value());
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    f.settings.copies = 3;
    int asked = 0;
    auto report = CopyWriteJob(drive, image.value(), f.settings, false, [&](int) {
                      ++asked;
                      return false;
                  }).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().copies, 1);
    EXPECT_TRUE(report.value().stopped);
    EXPECT_EQ(asked, 1);
}

/// Writes one copy with verify on: the copy is read again and is the same as the image.
TEST(CdCopy, VerifiesCopy) {
    Fixture f;
    auto image = read_copy_image(f.source, f.settings);
    ASSERT_TRUE(image.ok()) << image.error().message;
    auto state = std::make_shared<BurnerState>();
    cd::Drive drive(std::make_unique<test::ReadingBurner>(state));
    f.settings.verify = true;
    std::vector<f64> steps;
    auto report =
        CopyWriteJob(drive, image.value(), f.settings, false).run(fraction_control([&](f64 p) { steps.push_back(p); }));
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().verified.size(), 1U);
    EXPECT_TRUE(report.value().verified[0].ok());
    EXPECT_EQ(report.value().verified[0].disc_md5, report.value().verified[0].image_md5);
    EXPECT_TRUE(std::is_sorted(steps.begin(), steps.end()));
}

/// Checks the space check and a folder that does not exist.
TEST(CdCopy, TempSpace) {
    test::TestDir dir;
    EXPECT_TRUE(check_temp_space(dir.path(), 1000).ok());
    const auto full = check_temp_space(dir.path(), u64{1} << 60U);
    ASSERT_FALSE(full.ok());
    EXPECT_EQ(full.error().code, ErrorCode::conflict);
    EXPECT_NE(full.error().message.find("free"), std::string::npos);
    EXPECT_EQ(check_temp_space(dir.path() / "missing", 1).error().code, ErrorCode::not_found);

    Fixture f;
    f.settings.temp_dir = f.dir.path() / "missing";
    EXPECT_EQ(read_copy_image(f.source, f.settings).error().code, ErrorCode::not_found);
}

/// Stops the read when cancel is set, and leaves no image file.
TEST(CdCopy, Cancel) {
    Fixture f;
    std::atomic<bool> cancel{false};
    auto image = read_copy_image(f.source, f.settings, fraction_control([&](f64 p) { cancel = p > 0.3; }, &cancel));
    ASSERT_FALSE(image.ok());
    EXPECT_EQ(image.error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(f.dir.path() / "copy.bin"));
}

/// Copies the R-W data of a CD+G disc: the image gets copy.cdg, and each written sector has its packs.
/// The delayed symbols of the packs of the last 2 sectors are in the lead-out, so those packs are
/// zeros. A disc with no packs gives no copy.cdg, and the settings can turn the R-W copy off.
TEST(CdCopy, CopiesCdg) {
    Fixture f;
    const auto sectors = cd::layout_sectors(f.layout);
    const auto packs = test::make_cdg_packs(sectors);
    test::RawDisc raw(sectors);
    raw.set_subchannel(cd::encode_rw(packs, cd::RwLayout::swap_delay));
    f.source.raw = &raw;
    auto image = read_copy_image(f.source, f.settings);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_TRUE(image.value().layout.rw_subcode);
    ASSERT_EQ(image.value().cdg, f.dir.path() / "copy.cdg");
    std::vector<u8> file;
    {
        // Close the file before remove_copy_image(): Windows does not remove an open file.
        std::ifstream in(image.value().cdg, std::ios::binary);
        file.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    constexpr s32 kTail = 2;
    const auto body = static_cast<usize>(sectors - kTail) * 96;
    ASSERT_EQ(file.size(), packs.size());
    EXPECT_TRUE(std::equal(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(body), packs.begin()));

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    auto report = CopyWriteJob(drive, image.value(), f.settings, false).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    int good = 0;
    for (s32 lba = 0; lba < sectors; ++lba) {
        const auto& sector = state->sectors.at(lba);
        ASSERT_EQ(sector.size(), 2448U);
        good += std::equal(sector.begin() + 2352, sector.end(), file.begin() + lba * 96) ? 1 : 0;
    }
    EXPECT_EQ(good, sectors);

    auto plan = read_cue_burn(image.value().cue);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_TRUE(plan.value().layout.rw_subcode);
    remove_copy_image(image.value());
    EXPECT_FALSE(std::filesystem::exists(f.dir.path() / "copy.cdg"));

    test::RawDisc plain(sectors);
    f.source.raw = &plain;
    image = read_copy_image(f.source, f.settings);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_FALSE(image.value().layout.rw_subcode);
    EXPECT_TRUE(image.value().cdg.empty());

    f.source.raw = &raw;
    f.settings.cdg = false;
    image = read_copy_image(f.source, f.settings);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_FALSE(image.value().layout.rw_subcode);
}

}  // namespace
}  // namespace dc::disc_jobs
