// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include "deckcast/cd/offset.hpp"
#include "emulated_disc.hpp"

#include <cstring>

namespace dc::cd {
namespace {

using test::EmulatedDisc;

/// A drive with a read offset: it gives the sample j of the disc at the raw position j - correction,
/// so the correction `correction` gives the correct audio.
class OffsetReader final : public SectorReader {
public:
    /// Makes a reader of a disc for a drive that needs the correction.
    OffsetReader(const EmulatedDisc& disc, std::int32_t correction) : disc_(disc), correction_(correction) {}

    /// Gives the shifted bytes. A read outside the disc fails.
    Result<void> read(std::int32_t lba, std::uint32_t count, std::span<std::uint8_t> audio,
                      std::span<std::uint8_t> /*c2*/) override {
        ++reads;
        if (lba < 0 || lba + static_cast<std::int32_t>(count) > disc_.toc.leadout || lba == fail_lba) {
            return fail(ErrorCode::io, "Emulated read error");
        }
        const auto bytes = disc_.bytes(std::int64_t{lba} * std::int64_t{sector_bytes} - 4 * std::int64_t{correction_},
                                       std::int64_t{count} * std::int64_t{sector_bytes});
        std::memcpy(audio.data(), bytes.data(), bytes.size());
        return {};
    }

    /// Gives no C2 pointers.
    bool has_c2() const noexcept override { return false; }

    int reads{0};               ///< The number of read commands.
    std::int32_t fail_lba{-1};  ///< A first LBA whose read fails.

private:
    const EmulatedDisc& disc_;
    std::int32_t correction_;
};

/// Makes the database entry of a pressing whose audio is `shift` samples later than the disc.
AccurateRipEntry make_entry(const EmulatedDisc& disc, std::int32_t shift, int confidence) {
    AccurateRipEntry e;
    e.id = accuraterip_disc_id(disc.toc).value();
    for (const auto index : disc.toc.audio_tracks()) {
        const std::int64_t first = (std::int64_t{disc.toc.tracks[index].lba} + 450) * std::int64_t{sector_bytes};
        AccurateRipTrack t;
        t.confidence = confidence;
        t.checksum = 1;
        t.frame450 = frame_checksum(disc.bytes(first - 4 * std::int64_t{shift}, sector_bytes));
        e.tracks.push_back(t);
    }
    return e;
}

/// Checks the frame checksum: the multipliers 1 to 588.
TEST(Offset, FrameChecksum) {
    std::vector<std::uint8_t> frame(sector_bytes, 0);
    for (std::size_t i = 0; i < frame.size(); i += 4) {
        frame[i] = 1;
    }
    EXPECT_EQ(frame_checksum(frame), 588U * 589U / 2U);
    frame.assign(sector_bytes, 0);
    frame[587 * 4 + 3] = 0x80;  // The last sample is 0x80000000.
    EXPECT_EQ(frame_checksum(frame), 588U * 0x80000000U);
    EXPECT_EQ(offset_margin_sectors(1), 1);
    EXPECT_EQ(offset_margin_sectors(588), 1);
    EXPECT_EQ(offset_margin_sectors(589), 2);
    EXPECT_EQ(offset_margin_sectors(3000), 6);
}

/// Finds the read offset of drives with several corrections, also at the ends of the range.
TEST(Offset, FindsTheReadOffset) {
    EmulatedDisc disc({0, 600, 1300}, 1800);
    const std::vector<AccurateRipEntry> entries = {make_entry(disc, 0, 7)};
    for (const std::int32_t correction : {0, 6, 667, -1164, 1858, 3000, -3000}) {
        OffsetReader reader(disc, correction);
        const auto votes = detect_read_offset(reader, disc.toc, entries);
        ASSERT_TRUE(votes.ok()) << correction;
        ASSERT_FALSE(votes.value().empty()) << correction;
        EXPECT_EQ(votes.value()[0].offset, correction);
        EXPECT_EQ(votes.value()[0].tracks, 3);
        EXPECT_EQ(votes.value()[0].confidence, 21);
        EXPECT_EQ(reader.reads, 3);
    }
    // A correction out of the range is not found.
    OffsetReader far(disc, 3100);
    const auto none = detect_read_offset(far, disc.toc, entries);
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().empty());
}

/// A second pressing gives a second offset with less confidence; entries of other discs are ignored.
TEST(Offset, PressingsAndOtherDiscs) {
    EmulatedDisc disc({0, 600, 1300}, 1800);
    auto other = make_entry(disc, 0, 50);
    other.id.id1 += 1;
    const std::vector<AccurateRipEntry> entries = {make_entry(disc, 0, 9), make_entry(disc, 30, 2), other};
    OffsetReader reader(disc, 102);
    const auto votes = detect_read_offset(reader, disc.toc, entries);
    ASSERT_TRUE(votes.ok());
    ASSERT_EQ(votes.value().size(), 2U);
    EXPECT_EQ(votes.value()[0].offset, 102);
    EXPECT_EQ(votes.value()[0].confidence, 27);
    EXPECT_EQ(votes.value()[1].offset, 72);
    EXPECT_EQ(votes.value()[1].confidence, 6);
}

/// Tracks that are too short are not read, and frame checksums of 0 are not used.
TEST(Offset, ShortTracksAndRefusals) {
    EmulatedDisc disc({0, 600, 1100}, 1400);  // Track 3 has 300 sectors.
    auto entry = make_entry(disc, 0, 1);
    entry.tracks[1].frame450 = 0;
    OffsetReader reader(disc, -48);
    const auto votes = detect_read_offset(reader, disc.toc, {entry});
    ASSERT_TRUE(votes.ok());
    EXPECT_EQ(reader.reads, 2);
    ASSERT_FALSE(votes.value().empty());
    EXPECT_EQ(votes.value()[0].offset, -48);
    EXPECT_EQ(votes.value()[0].tracks, 1);

    EXPECT_EQ(detect_read_offset(reader, disc.toc, {entry}, 0).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(detect_read_offset(reader, disc.toc, {entry}, 5881).error().code, ErrorCode::invalid_argument);
    reader.fail_lba = 444;
    EXPECT_EQ(detect_read_offset(reader, disc.toc, {entry}).error().code, ErrorCode::io);
    EXPECT_EQ(detect_read_offset(reader, Toc{}, {entry}).error().code, ErrorCode::invalid_argument);
}

/// The finder needs two discs and three tracks at one offset, and no tie.
TEST(Offset, FinderDecides) {
    OffsetFinder finder;
    EXPECT_FALSE(finder.decision().found);
    finder.add_disc({{667, 3, 30}, {697, 1, 2}});
    EXPECT_FALSE(finder.decision().found);
    EXPECT_EQ(finder.decision().discs, 1);
    finder.add_disc({{667, 2, 10}});
    const auto d = finder.decision();
    EXPECT_TRUE(d.found);
    EXPECT_EQ(d.offset, 667);
    EXPECT_EQ(d.tracks, 5);
    EXPECT_EQ(d.discs, 2);
    EXPECT_EQ(finder.votes().size(), 2U);

    OffsetFinder tie(1, 1);
    tie.add_disc({{6, 2, 5}, {48, 2, 1}});
    EXPECT_FALSE(tie.decision().found);
    tie.add_disc({{6, 1, 1}});
    EXPECT_TRUE(tie.decision().found);
    EXPECT_EQ(tie.decision().offset, 6);
}

/// Reads and finds drives in a drive offset list.
TEST(Offset, DriveOffsetList) {
    DriveIdentity id;
    id.vendor = "PLEXTOR";
    id.product = "DVDR   PX-716A";
    EXPECT_EQ(accuraterip_drive_name(id), "PLEXTOR  - DVDR   PX-716A");
    id.vendor = "HL-DT-ST";
    id.product = "DVDRAM GH24NSD1 ";
    EXPECT_EQ(accuraterip_drive_name(id), "HL-DT-ST - DVDRAM GH24NSD1");

    std::vector<std::uint8_t> data(2 * 69, 0);
    const auto put = [&data](std::size_t record, std::int16_t offset, std::string_view name) {
        const std::size_t at = record * 69;
        data[at] = static_cast<std::uint8_t>(static_cast<std::uint16_t>(offset) & 0xFFU);
        data[at + 1] = static_cast<std::uint8_t>(static_cast<std::uint16_t>(offset) >> 8U);
        std::memcpy(data.data() + at + 2, name.data(), name.size());
        data[at + 40] = 0x7F;  // The other bytes are not read.
    };
    put(0, 30, "PLEXTOR  - DVDR   PX-716A");
    put(1, -1164, "SOME     - DRIVE");
    const auto list = parse_drive_offsets(data);
    ASSERT_TRUE(list.ok());
    ASSERT_EQ(list.value().size(), 2U);
    EXPECT_EQ(list.value()[1].name, "SOME     - DRIVE");
    EXPECT_EQ(find_drive_offset(list.value(), "plextor  - dvdr   px-716a"), 30);
    EXPECT_EQ(find_drive_offset(list.value(), "SOME     - DRIVE"), -1164);
    EXPECT_FALSE(find_drive_offset(list.value(), "OTHER").has_value());
    data.push_back(0);
    EXPECT_EQ(parse_drive_offsets(data).error().code, ErrorCode::parse);
    EXPECT_EQ(drive_offsets_url(), "https://www.accuraterip.com/accuraterip/DriveOffsets.bin");
}

}  // namespace
}  // namespace dc::cd
