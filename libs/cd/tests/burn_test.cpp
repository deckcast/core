// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/cdtext.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "cd_test_util.hpp"

namespace {

using dc::ErrorCode;
using dc::Result;
using dc::cd::BurnOptions;
using dc::cd::BurnTrack;
using dc::cd::Cdb;
using dc::cd::DataDirection;
using dc::cd::DiscLayout;
using dc::cd::ScsiStatus;

/// Gives a status with CHECK CONDITION and sense data.
ScsiStatus check(int key, int asc, int ascq = 0) {
    ScsiStatus status;
    status.status = 2;
    status.sense.key = key;
    status.sense.asc = asc;
    status.sense.ascq = ascq;
    return status;
}

/// Reads a big-endian 32-bit LBA from a CDB.
std::int32_t cdb_lba(const Cdb& cdb) {
    return static_cast<std::int32_t>((std::uint32_t{cdb.bytes[2]} << 24U) | (std::uint32_t{cdb.bytes[3]} << 16U) |
                                     (std::uint32_t{cdb.bytes[4]} << 8U) | cdb.bytes[5]);
}

/// An emulated CD writer: it keeps what the program sends and checks the order of the writes.
struct BurnerState {
    bool blank{true};                    ///< The disc is blank.
    bool erasable{false};                ///< The disc is a CD-RW.
    std::int32_t lead_in_start{-11634};  ///< The lead-in start (ATIP 97:26:66).
    std::int32_t last_lead_out{359849};  ///< The capacity (79:59:74).
    int busy_writes{0};                  ///< Each n-th write reports "long write in progress" once.
    int busy_polls{0};  ///< TEST UNIT READY reports "in progress" this many times after a sync or blank.
    std::vector<std::uint8_t> mode_page;                        ///< The page of the last MODE SELECT.
    std::vector<std::uint8_t> cue_sheet;                        ///< The last cue sheet.
    std::uint16_t write_speed{0};                               ///< The last write speed.
    std::map<std::int32_t, std::vector<std::uint8_t>> sectors;  ///< The written sectors by LBA.
    std::int32_t next_lba{0};                                   ///< The LBA that the next write must have.
    bool writing{false};                                        ///< A write has started.
    bool synced{false};                                         ///< SYNCHRONIZE CACHE was received.
    int blanked{-1};                                            ///< The last blanking type, or -1.
    int write_count{0};                                 ///< The number of WRITE commands that were accepted or refused.
    int pending_busy{0};                                ///< TEST UNIT READY answers left with "in progress".
    std::string error;                                  ///< The first protocol error that the emulator found.
    std::vector<std::vector<std::uint8_t>> mode_pages;  ///< The pages of all MODE SELECT commands.
    std::vector<std::int32_t> track_nwas;               ///< The next writable addresses given for track at once.
    std::int32_t written_end{0};                        ///< The LBA after the last written sector.
    int link_sectors{0};      ///< Track at once: the link sectors between two tracks, after the pregap.
    bool nwa_invalid{false};  ///< READ TRACK INFORMATION gives NWA_V = 0.
    int close_function{-1};   ///< The close function of the last CLOSE TRACK/SESSION, or -1.
};

/// The SCSI transport of the emulated writer.
class EmulatedBurner final : public dc::cd::ScsiTransport {
public:
    /// Makes a writer with a shared state.
    explicit EmulatedBurner(std::shared_ptr<BurnerState> state) : state_(std::move(state)) {}

    /// Answers one command.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<std::uint8_t> data, DataDirection direction,
                               std::chrono::milliseconds) override {
        BurnerState& s = *state_;
        switch (cdb.bytes[0]) {
            case 0x00:
                if (s.pending_busy > 0) {
                    --s.pending_busy;
                    return check(2, 0x04, 0x08);
                }
                return ScsiStatus{};
            case 0x51: {
                std::vector<std::uint8_t> info(34, 0);
                info[1] = 32;
                info[2] = static_cast<std::uint8_t>((s.blank ? 0 : 2) | (s.erasable ? 0x10 : 0));
                const auto put_msf = [&](std::size_t at, std::int32_t lba) {
                    const std::int32_t raw = lba < -150 ? lba + 450150 : lba + 150;
                    info[at] = static_cast<std::uint8_t>(raw / 4500);
                    info[at + 1] = static_cast<std::uint8_t>((raw / 75) % 60);
                    info[at + 2] = static_cast<std::uint8_t>(raw % 75);
                };
                put_msf(17, s.lead_in_start);
                put_msf(21, s.last_lead_out);
                std::copy_n(info.begin(), std::min(info.size(), data.size()), data.begin());
                return ScsiStatus{};
            }
            case 0xBB:
                s.write_speed = static_cast<std::uint16_t>((cdb.bytes[4] << 8) | cdb.bytes[5]);
                return ScsiStatus{};
            case 0x5A: {
                // Header (8 bytes, no block descriptors) and a Write Parameters page from the drive.
                std::vector<std::uint8_t> sense(8 + 0x34, 0);
                sense[8] = 0x85;  // PS and page 05h.
                sense[9] = 0x32;
                sense[10] = 0x21;  // LS_V and TAO, as an old value.
                sense[11] = 0xC4;
                sense[12] = 0x08;
                sense[16] = 0x20;
                sense[22] = 0x00;
                sense[23] = 0x96;  // Audio pause length 150.
                std::copy_n(sense.begin(), std::min(sense.size(), data.size()), data.begin());
                return ScsiStatus{};
            }
            case 0x55:
                expect(direction == DataDirection::to_device, "MODE SELECT without data");
                s.mode_page.assign(data.begin() + 8, data.end());
                s.mode_pages.push_back(s.mode_page);
                return ScsiStatus{};
            case 0x52: return track_information(cdb, data);
            case 0x5B:
                s.close_function = cdb.bytes[2];
                expect((cdb.bytes[1] & 0x01) != 0, "CLOSE TRACK/SESSION without IMMED");
                if (s.close_function == 2) {
                    s.blank = false;
                }
                s.pending_busy = s.busy_polls;
                return ScsiStatus{};
            case 0x5D: s.cue_sheet.assign(data.begin(), data.end()); return ScsiStatus{};
            case 0x2A: return write(cdb, data);
            case 0x35:
                s.synced = true;
                s.pending_busy = s.busy_polls;
                if (s.writing) {
                    s.blank = false;
                }
                return ScsiStatus{};
            case 0xA1:
                s.blanked = cdb.bytes[1] & 0x07;
                expect((cdb.bytes[1] & 0x10) != 0, "BLANK without IMMED");
                s.blank = true;
                s.pending_busy = s.busy_polls;
                return ScsiStatus{};
            default: return check(5, 0x20);
        }
    }

private:
    /// Notes the first protocol error.
    void expect(bool condition, const std::string& error) {
        if (!condition && state_->error.empty()) {
            state_->error = error;
        }
    }

    /// Answers READ TRACK INFORMATION for the invisible track: the next writable address is after the
    /// last track, its pregap of 150 sectors and the link sectors.
    Result<ScsiStatus> track_information(const Cdb& cdb, std::span<std::uint8_t> data) {
        BurnerState& s = *state_;
        expect(
            cdb.bytes[1] == 0x01 && cdb.bytes[2] == 0 && cdb.bytes[3] == 0 && cdb.bytes[4] == 0 && cdb.bytes[5] == 0xFF,
            "READ TRACK INFORMATION not for the invisible track");
        const std::int32_t nwa = s.track_nwas.empty() ? 0 : s.written_end + 150 + s.link_sectors;
        s.track_nwas.push_back(nwa);
        s.writing = true;
        s.next_lba = nwa;
        std::vector<std::uint8_t> info(36, 0);
        info[1] = 34;
        info[2] = static_cast<std::uint8_t>(s.track_nwas.size());
        info[6] = 0x40;  // Blank.
        info[7] = s.nwa_invalid ? 0x00 : 0x01;
        const auto put = [&](std::size_t at, std::int32_t value) {
            for (std::size_t i = 0; i < 4; ++i) {
                info[at + i] = static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) >> (24U - 8U * i));
            }
        };
        put(8, nwa);
        put(12, nwa);
        put(16, s.last_lead_out - nwa);
        std::copy_n(info.begin(), std::min(info.size(), data.size()), data.begin());
        return ScsiStatus{};
    }

    /// Takes one WRITE (10): the lead-in is 96 bytes for each sector, the program area 2352 bytes.
    Result<ScsiStatus> write(const Cdb& cdb, std::span<std::uint8_t> data) {
        BurnerState& s = *state_;
        ++s.write_count;
        if (s.busy_writes > 0 && s.write_count % s.busy_writes == 0) {
            return check(2, 0x04, 0x08);  // The buffer is full: send the command again later.
        }
        const std::int32_t lba = cdb_lba(cdb);
        const int count = (cdb.bytes[7] << 8) | cdb.bytes[8];
        const bool tao = s.mode_page.size() > 2 && (s.mode_page[2] & 0x0F) == 0x01;
        expect(tao || !s.cue_sheet.empty(), "WRITE before SEND CUE SHEET");
        expect(!tao || !s.track_nwas.empty(), "WRITE before READ TRACK INFORMATION");
        if (!s.writing) {
            s.writing = true;
            s.next_lba = lba;
        }
        expect(lba == s.next_lba,
               "WRITE at LBA " + std::to_string(lba) + " but expected " + std::to_string(s.next_lba));
        bool rw = false;  // The tracks have R-W data when their cue sheet entries have data form 40h.
        for (std::size_t e = 0; e + 8 <= s.cue_sheet.size(); e += 8) {
            const std::uint8_t tno = s.cue_sheet[e + 1];
            if ((s.cue_sheet[e] & 0x0F) == 0x01 && tno >= 1 && tno <= 99) {
                rw = rw || (s.cue_sheet[e + 3] & 0xC0) == 0x40;
            }
        }
        const std::size_t size = lba < -150 ? 96 : (rw ? 2448 : 2352);
        expect(data.size() == size * static_cast<std::size_t>(count), "WRITE with a bad data size");
        for (int i = 0; i < count; ++i) {
            s.sectors[lba + i].assign(
                data.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(i) * size),
                data.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(i + 1) * size));
        }
        s.next_lba = lba + count;
        s.written_end = s.next_lba;
        return ScsiStatus{};
    }

    std::shared_ptr<BurnerState> state_;
};

/// Makes a drive with an emulated writer.
dc::cd::Drive make_drive(const std::shared_ptr<BurnerState>& state) {
    return dc::cd::Drive(std::make_unique<EmulatedBurner>(state));
}

/// Gives a two-track layout: track 2 has a 2-second pregap, an index 2, an ISRC and pre-emphasis.
DiscLayout two_tracks() {
    DiscLayout layout;
    BurnTrack first;
    first.sectors = 400;
    BurnTrack second;
    second.sectors = 500;
    second.pregap = 150;
    second.indexes = {300};
    second.isrc = "USABC2600001";
    second.pre_emphasis = true;
    layout.tracks = {first, second};
    layout.mcn = "0123456789012";
    return layout;
}

/// Gives a source of audio where each byte depends on its position in the stream.
dc::cd::BurnSource counting_source(std::size_t& position) {
    return [&position](std::span<std::uint8_t> out) -> Result<void> {
        for (auto& b : out) {
            b = static_cast<std::uint8_t>((position * 7 + position / 2352) & 0xFF);
            ++position;
        }
        return {};
    };
}

/// Gives the expected byte of the counting source at a stream position.
std::uint8_t counting_byte(std::size_t position) {
    return static_cast<std::uint8_t>((position * 7 + position / 2352) & 0xFF);
}

/// Gives the options of a fast test: no waits.
BurnOptions fast_options() {
    BurnOptions options;
    options.poll_interval = std::chrono::milliseconds(0);
    return options;
}

/// Gives a CD-TEXT with an album and two tracks.
dc::cd::CdText sample_text() {
    dc::cd::CdTextBlock block;
    block.language = 0x09;
    block.album.title = "Caf\xc3\xa9 Night";
    block.album.performer = "The Testers";
    block.album.code = "0123456789012";
    block.tracks.resize(2);
    block.tracks[0].title = "Opening";
    block.tracks[0].performer = "The Testers";
    block.tracks[1].title = "A long second title that needs more than one pack";
    block.tracks[1].performer = "Guest";
    block.tracks[1].code = "USABC2600001";
    block.disc_id = "CAT-001";
    block.genre_code = 0x0011;
    block.genre_text = "Electronic";
    dc::cd::CdText text;
    text.blocks.push_back(block);
    return text;
}

/// Checks the new command blocks.
TEST(BurnCommands, CommandBlocks) {
    const auto write = dc::cd::write10_cdb(-11634, 600);
    EXPECT_EQ(write.size, 10U);
    EXPECT_EQ(write.bytes[0], 0x2A);
    EXPECT_EQ(cdb_lba(write), -11634);
    EXPECT_EQ(write.bytes[7], 0x02);
    EXPECT_EQ(write.bytes[8], 0x58);
    const auto cue = dc::cd::send_cue_sheet_cdb(0x012345);
    EXPECT_EQ(cue.bytes[0], 0x5D);
    EXPECT_EQ(cue.bytes[6], 0x01);
    EXPECT_EQ(cue.bytes[7], 0x23);
    EXPECT_EQ(cue.bytes[8], 0x45);
    EXPECT_EQ(dc::cd::synchronize_cache_cdb(true).bytes[1], 0x02);
    EXPECT_EQ(dc::cd::blank_cdb(dc::cd::BlankType::minimal, true).bytes[1], 0x11);
    EXPECT_EQ(dc::cd::blank_cdb(dc::cd::BlankType::full, false).bytes[1], 0x00);
    const auto sense = dc::cd::mode_sense10_cdb(0x05, 0x40);
    EXPECT_EQ(sense.bytes[0], 0x5A);
    EXPECT_EQ(sense.bytes[2], 0x05);
    EXPECT_EQ(sense.bytes[8], 0x40);
    const auto select = dc::cd::mode_select10_cdb(0x3C);
    EXPECT_EQ(select.bytes[1], 0x10);
    EXPECT_EQ(select.bytes[8], 0x3C);
    EXPECT_EQ(dc::cd::read_disc_information_cdb().bytes[8], 34);
}

/// Checks READ DISC INFORMATION decoding and the lead-in times of the ATIP.
TEST(BurnCommands, DiscInformation) {
    EXPECT_EQ(dc::cd::atip_msf_to_lba(97, 26, 66), -11634);
    EXPECT_EQ(dc::cd::atip_msf_to_lba(79, 59, 74), 359849);
    std::vector<std::uint8_t> data(34, 0);
    data[2] = 0x10;  // Erasable, empty.
    data[17] = 97;
    data[18] = 26;
    data[19] = 66;
    data[21] = 79;
    data[22] = 59;
    data[23] = 74;
    const auto info = dc::cd::parse_disc_information(data);
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().status, dc::cd::DiscStatus::empty);
    EXPECT_TRUE(info.value().erasable);
    EXPECT_EQ(info.value().lead_in_start, -11634);
    EXPECT_EQ(info.value().last_lead_out, 359849);
    data[2] = 0x02;
    EXPECT_EQ(dc::cd::parse_disc_information(data).value().status, dc::cd::DiscStatus::complete);
    EXPECT_FALSE(dc::cd::parse_disc_information(std::span<const std::uint8_t>(data).first(20)).ok());
}

/// Checks the changes to the Write Parameters mode page.
TEST(BurnCommands, WriteParameters) {
    std::vector<std::uint8_t> page(0x34, 0);
    page[0] = 0x85;
    page[1] = 0x32;
    page[2] = 0x21;
    page[3] = 0xC4;
    page[4] = 0x08;
    page[8] = 0x20;
    page[15] = 0x96;
    dc::cd::WriteParameters parameters;
    parameters.test_write = true;
    parameters.raw_subchannel_blocks = true;
    ASSERT_TRUE(dc::cd::apply_write_parameters(page, parameters).ok());
    EXPECT_EQ(page[0], 0x05);
    EXPECT_EQ(page[2], 0x52);  // BUFE, test write, SAO.
    EXPECT_EQ(page[3], 0x00);
    EXPECT_EQ(page[4], 0x03);
    EXPECT_EQ(page[8], 0x00);
    EXPECT_EQ(page[15], 0x96);  // The audio pause length stays.
    page[0] = 0x2A;
    EXPECT_FALSE(dc::cd::apply_write_parameters(page, parameters).ok());
}

/// Checks the cue sheet of a two-track disc, entry by entry.
TEST(CueSheet, TwoTracks) {
    const auto cue = dc::cd::make_cue_sheet(two_tracks());
    const std::vector<std::vector<std::uint8_t>> expected = {
        {0x01, 0x00, 0x00, 0x01, 0, 0, 0, 0},        // Lead-in, generated by the drive.
        {0x02, '0', '1', '2', '3', '4', '5', '6'},   // MCN, part 1.
        {0x02, '7', '8', '9', '0', '1', '2', 0x00},  // MCN, part 2.
        {0x01, 0x01, 0x00, 0x00, 0, 0, 0, 0},        // Track 1 index 0 at 00:00:00.
        {0x01, 0x01, 0x01, 0x00, 0, 0, 2, 0},        // Track 1 index 1 at 00:02:00 (LBA 0).
        {0x13, 0x02, 'U', 'S', 'A', 'B', 'C', '2'},  // ISRC, part 1, with pre-emphasis.
        {0x13, 0x02, '6', '0', '0', '0', '0', '1'},  // ISRC, part 2.
        {0x11, 0x02, 0x00, 0x00, 0, 0, 7, 25},       // Track 2 index 0 at LBA 400.
        {0x11, 0x02, 0x01, 0x00, 0, 0, 9, 25},       // Track 2 index 1 at LBA 550.
        {0x11, 0x02, 0x02, 0x00, 0, 0, 13, 25},      // Track 2 index 2 at LBA 850.
        {0x11, 0xAA, 0x01, 0x01, 0, 0, 16, 0},       // Lead-out at LBA 1050.
    };
    ASSERT_EQ(cue.size(), expected.size() * 8);
    for (std::size_t e = 0; e < expected.size(); ++e) {
        EXPECT_EQ(std::vector<std::uint8_t>(cue.begin() + static_cast<std::ptrdiff_t>(e * 8),
                                            cue.begin() + static_cast<std::ptrdiff_t>(e * 8 + 8)),
                  expected[e])
            << "entry " << e;
    }
    // With CD-TEXT, the lead-in entry has data form 41h and the lead-in start time.
    const auto with_text = dc::cd::make_cue_sheet(two_tracks(), -11634);
    EXPECT_EQ(std::vector<std::uint8_t>(with_text.begin(), with_text.begin() + 8),
              (std::vector<std::uint8_t>{0x01, 0x00, 0x00, 0x41, 0, 97, 26, 66}));
}

/// Checks that bad layouts are refused with a reason.
TEST(CueSheet, RejectsBadLayouts) {
    const auto refused = [](DiscLayout layout) {
        const auto result = dc::cd::validate_layout(layout);
        return !result.ok() && result.error().code == ErrorCode::invalid_argument;
    };
    EXPECT_TRUE(dc::cd::validate_layout(two_tracks()).ok());
    EXPECT_TRUE(refused(DiscLayout{}));
    auto layout = two_tracks();
    layout.tracks[0].sectors = 299;
    EXPECT_TRUE(refused(layout));
    layout = two_tracks();
    layout.tracks[0].pregap = 150;
    EXPECT_TRUE(refused(layout));
    layout = two_tracks();
    layout.tracks[1].indexes = {300, 200};
    EXPECT_TRUE(refused(layout));
    layout = two_tracks();
    layout.tracks[1].indexes = {500};
    EXPECT_TRUE(refused(layout));
    layout = two_tracks();
    layout.tracks[1].isrc = "usabc2600001";
    EXPECT_TRUE(refused(layout));
    layout = two_tracks();
    layout.mcn = "12345";
    EXPECT_TRUE(refused(layout));
    EXPECT_EQ(dc::cd::layout_sectors(two_tracks()), 1050);
    EXPECT_EQ(dc::cd::layout_track_starts(two_tracks()), (std::vector<std::int32_t>{0, 550}));
}

/// Checks that encoded CD-TEXT reads back as the same text, through the READ TOC format 5 parser.
TEST(CdTextEncode, RoundTrip) {
    const auto text = sample_text();
    const auto packs = dc::cd::encode_cd_text(text);
    ASSERT_TRUE(packs.ok()) << packs.error().message;
    ASSERT_EQ(packs.value().size() % 18, 0U);
    std::vector<std::uint8_t> response{0, 0, 0, 0};
    response.insert(response.end(), packs.value().begin(), packs.value().end());
    dc::cd::test::set_length(response);
    const auto parsed = dc::cd::parse_cd_text(response);
    ASSERT_TRUE(parsed.ok());
    EXPECT_EQ(parsed.value().bad_packs, 0);
    ASSERT_EQ(parsed.value().blocks.size(), 1U);
    const auto& block = parsed.value().blocks[0];
    EXPECT_EQ(block.language, 0x09);
    EXPECT_EQ(block.album.title, "Caf\xc3\xa9 Night");
    EXPECT_EQ(block.album.performer, "The Testers");
    EXPECT_EQ(block.album.code, "0123456789012");
    ASSERT_EQ(block.tracks.size(), 2U);
    EXPECT_EQ(block.tracks[0].title, "Opening");
    EXPECT_EQ(block.tracks[1].title, "A long second title that needs more than one pack");
    EXPECT_EQ(block.tracks[1].performer, "Guest");
    EXPECT_EQ(block.tracks[0].code, "");
    EXPECT_EQ(block.tracks[1].code, "USABC2600001");
    EXPECT_EQ(block.disc_id, "CAT-001");
    EXPECT_EQ(block.genre_code, 0x0011);
    EXPECT_EQ(block.genre_text, "Electronic");

    // The sequence numbers count from 0, and the size information is last.
    const auto& bytes = packs.value();
    const std::size_t count = bytes.size() / 18;
    for (std::size_t p = 0; p < count; ++p) {
        EXPECT_EQ(bytes[p * 18 + 2], p);
    }
    EXPECT_EQ(bytes[(count - 3) * 18], 0x8F);
    EXPECT_EQ(bytes[(count - 2) * 18 + 4 + 8], count - 1);  // Info byte 20 (pack 1, byte 8): the last sequence number.
}

/// Checks the character position byte and that a character outside ISO 8859-1 becomes "?".
TEST(CdTextEncode, CharacterPositionsAndFallback) {
    dc::cd::CdText text;
    dc::cd::CdTextBlock block;
    block.tracks.resize(1);
    block.album.title = "ABCDEFGHIJKLMNOPQRSTU";  // 21 characters: the second pack starts at position 12.
    block.tracks[0].title = "\xe2\x82\xac";       // The euro sign is not in ISO 8859-1.
    text.blocks.push_back(block);
    const auto packs = dc::cd::encode_cd_text(text);
    ASSERT_TRUE(packs.ok());
    const auto& b = packs.value();
    EXPECT_EQ(b[0], 0x80);
    EXPECT_EQ(b[1], 0);
    EXPECT_EQ(b[3], 0);
    EXPECT_EQ(b[18 + 1], 0);   // The second pack starts in the album title.
    EXPECT_EQ(b[18 + 3], 12);  // At character 12.
    std::vector<std::uint8_t> response{0, 0, 0, 0};
    response.insert(response.end(), b.begin(), b.end());
    dc::cd::test::set_length(response);
    const auto parsed = dc::cd::parse_cd_text(response);
    ASSERT_TRUE(parsed.ok());
    EXPECT_EQ(parsed.value().blocks[0].tracks[0].title, "?");

    dc::cd::CdText bad;
    EXPECT_FALSE(dc::cd::encode_cd_text(bad).ok());
    bad.blocks.push_back(dc::cd::CdTextBlock{});
    EXPECT_FALSE(dc::cd::encode_cd_text(bad).ok());  // No tracks.
    dc::cd::CdText big;
    dc::cd::CdTextBlock many;
    many.tracks.resize(99);
    for (auto& t : many.tracks) {
        t.title = std::string(40, 'x');
    }
    big.blocks.push_back(many);
    EXPECT_FALSE(dc::cd::encode_cd_text(big).ok());  // More than 256 packs.
}

/// Unpacks one 96-byte lead-in sector to its 72 bytes (4 packs).
std::vector<std::uint8_t> unpack_sector(const std::uint8_t* sector) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < 96; i += 4) {
        const std::uint32_t bits = (std::uint32_t{sector[i]} << 18U) | (std::uint32_t{sector[i + 1]} << 12U) |
                                   (std::uint32_t{sector[i + 2]} << 6U) | sector[i + 3];
        out.push_back(static_cast<std::uint8_t>(bits >> 16U));
        out.push_back(static_cast<std::uint8_t>((bits >> 8U) & 0xFFU));
        out.push_back(static_cast<std::uint8_t>(bits & 0xFFU));
    }
    return out;
}

/// Checks the 6-bit packing of the lead-in and the length of its cycle.
TEST(CdTextEncode, LeadInPacking) {
    for (const std::size_t count : {4U, 5U, 6U, 8U}) {
        std::vector<std::uint8_t> packs(count * 18);
        for (std::size_t i = 0; i < packs.size(); ++i) {
            packs[i] = static_cast<std::uint8_t>(i * 13 + 1);
        }
        const auto lead_in = dc::cd::cd_text_lead_in(packs);
        const std::size_t expected_sectors = count % 4 == 0 ? count / 4 : (count % 2 == 0 ? count / 2 : count);
        ASSERT_EQ(lead_in.size(), expected_sectors * 96) << count;
        for (std::size_t s = 0; s < expected_sectors; ++s) {
            const auto data = unpack_sector(lead_in.data() + s * 96);
            for (std::size_t j = 0; j < 4; ++j) {
                const std::size_t pack = (s * 4 + j) % count;
                EXPECT_TRUE(std::equal(data.begin() + static_cast<std::ptrdiff_t>(j * 18),
                                       data.begin() + static_cast<std::ptrdiff_t>(j * 18 + 18),
                                       packs.begin() + static_cast<std::ptrdiff_t>(pack * 18)));
            }
            for (std::size_t i = 0; i < 96; ++i) {
                EXPECT_EQ(lead_in[s * 96 + i] & 0xC0, 0);
            }
        }
    }
    EXPECT_TRUE(dc::cd::cd_text_lead_in({}).empty());
}

/// Checks a whole write: commands, pregap, audio, lead-out and the retries of a busy drive.
TEST(WriteDisc, WritesLayoutAndAudio) {
    auto state = std::make_shared<BurnerState>();
    state->busy_writes = 5;
    state->busy_polls = 3;
    auto drive = make_drive(state);
    std::size_t position = 0;
    std::vector<double> steps;
    auto options = fast_options();
    options.write_kbps = 1764;
    const auto result = dc::cd::write_disc(drive, two_tracks(), counting_source(position), options, [&](double p) {
        steps.push_back(p);
        return true;
    });
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(state->write_speed, 1764);
    EXPECT_EQ(state->mode_page[2], 0x42);  // BUFE and SAO.
    EXPECT_EQ(state->mode_page[4], 0x00);  // 2352-byte blocks without CD-TEXT.
    EXPECT_EQ(state->cue_sheet, dc::cd::make_cue_sheet(two_tracks()));
    EXPECT_TRUE(state->synced);
    EXPECT_EQ(state->pending_busy, 0);
    EXPECT_EQ(position, 1050U * 2352U);
    ASSERT_EQ(state->sectors.size(), 150U + 1050U);
    EXPECT_EQ(state->sectors.begin()->first, -150);
    EXPECT_TRUE(std::all_of(state->sectors[-1].begin(), state->sectors[-1].end(), [](auto b) { return b == 0; }));
    for (const std::int32_t lba : {0, 1, 549, 1049}) {
        const auto& sector = state->sectors[lba];
        for (std::size_t i = 0; i < sector.size(); i += 97) {
            ASSERT_EQ(sector[i], counting_byte(static_cast<std::size_t>(lba) * 2352 + i)) << lba;
        }
    }
    ASSERT_FALSE(steps.empty());
    EXPECT_TRUE(std::is_sorted(steps.begin(), steps.end()));
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
}

/// Checks the CD-TEXT lead-in: it starts at the lead-in start and repeats the packs.
TEST(WriteDisc, WritesCdTextLeadIn) {
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    auto layout = two_tracks();
    layout.cd_text = sample_text();
    std::size_t position = 0;
    ASSERT_TRUE(dc::cd::write_disc(drive, layout, counting_source(position), fast_options()).ok());
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(state->mode_page[4], 0x03);
    EXPECT_EQ(state->cue_sheet[3], 0x41);
    EXPECT_EQ(state->sectors.begin()->first, -11634);
    const auto expected = dc::cd::cd_text_lead_in(dc::cd::encode_cd_text(*layout.cd_text).value());
    const std::size_t cycle = expected.size() / 96;
    for (std::int32_t lba = -11634; lba < -150; lba += 1001) {
        const auto& sector = state->sectors[lba];
        ASSERT_EQ(sector.size(), 96U);
        const std::size_t k = static_cast<std::size_t>(lba + 11634) % cycle;
        EXPECT_TRUE(std::equal(sector.begin(), sector.end(), expected.begin() + static_cast<std::ptrdiff_t>(k * 96)));
    }
    EXPECT_EQ(state->sectors.size(), 11484U + 150U + 1050U);
}

/// Checks that the write offset moves the audio and keeps the length of the stream.
TEST(WriteDisc, AppliesWriteOffset) {
    for (const int offset : {30, -30}) {
        auto state = std::make_shared<BurnerState>();
        auto drive = make_drive(state);
        std::size_t position = 0;
        auto options = fast_options();
        options.write_offset = offset;
        ASSERT_TRUE(dc::cd::write_disc(drive, two_tracks(), counting_source(position), options).ok());
        EXPECT_EQ(position, 1050U * 2352U);  // The source gives the whole stream once.
        const std::size_t shift = 30 * 4;
        const auto& first = state->sectors[0];
        const auto& last = state->sectors[1049];
        if (offset > 0) {
            EXPECT_TRUE(std::all_of(first.begin(), first.begin() + shift, [](auto b) { return b == 0; }));
            EXPECT_EQ(first[shift], counting_byte(0));
            EXPECT_EQ(last[2351], counting_byte(1050U * 2352U - 1 - shift));
        } else {
            EXPECT_EQ(first[0], counting_byte(shift));
            EXPECT_TRUE(std::all_of(last.end() - shift, last.end(), [](auto b) { return b == 0; }));
        }
    }
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    std::size_t position = 0;
    auto options = fast_options();
    options.write_offset = dc::cd::max_write_offset + 1;
    EXPECT_FALSE(dc::cd::write_disc(drive, two_tracks(), counting_source(position), options).ok());
}

/// Checks the refusals: a disc that is not blank, a disc that is too small, a cancel and a source failure.
TEST(WriteDisc, Refusals) {
    std::size_t position = 0;
    {
        auto state = std::make_shared<BurnerState>();
        state->blank = false;
        auto drive = make_drive(state);
        const auto result = dc::cd::write_disc(drive, two_tracks(), counting_source(position), fast_options());
        ASSERT_FALSE(result.ok());
        EXPECT_EQ(result.error().code, ErrorCode::conflict);
        EXPECT_TRUE(state->cue_sheet.empty());
    }
    {
        auto state = std::make_shared<BurnerState>();
        state->last_lead_out = 1000;
        auto drive = make_drive(state);
        const auto result = dc::cd::write_disc(drive, two_tracks(), counting_source(position), fast_options());
        ASSERT_FALSE(result.ok());
        EXPECT_EQ(result.error().code, ErrorCode::invalid_argument);
    }
    {
        auto state = std::make_shared<BurnerState>();
        auto drive = make_drive(state);
        const auto result = dc::cd::write_disc(drive, two_tracks(), counting_source(position), fast_options(),
                                               [](double p) { return p < 0.5; });
        ASSERT_FALSE(result.ok());
        EXPECT_EQ(result.error().code, ErrorCode::conflict);
        EXPECT_TRUE(state->synced);  // The drive is told to stop.
    }
    {
        auto state = std::make_shared<BurnerState>();
        auto drive = make_drive(state);
        const dc::cd::BurnSource broken = [](std::span<std::uint8_t>) -> Result<void> {
            return dc::fail(ErrorCode::io, "The source file is gone");
        };
        const auto result = dc::cd::write_disc(drive, two_tracks(), broken, fast_options());
        ASSERT_FALSE(result.ok());
        EXPECT_EQ(result.error().message, "The source file is gone");
    }
}

/// Checks the erasure of a CD-RW, and the refusal for a CD-R.
TEST(BlankDisc, ErasesRewritableDiscs) {
    auto state = std::make_shared<BurnerState>();
    state->erasable = true;
    state->blank = false;
    state->busy_polls = 4;
    auto drive = make_drive(state);
    ASSERT_TRUE(dc::cd::blank_disc(drive, dc::cd::BlankType::minimal, fast_options()).ok());
    EXPECT_EQ(state->blanked, 1);
    EXPECT_EQ(state->pending_busy, 0);
    EXPECT_TRUE(state->error.empty()) << state->error;

    auto cdr = std::make_shared<BurnerState>();
    auto cdr_drive = make_drive(cdr);
    const auto result = dc::cd::blank_disc(cdr_drive, dc::cd::BlankType::full, fast_options());
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, ErrorCode::unsupported);
    EXPECT_EQ(cdr->blanked, -1);
}

/// Checks R-W subcode in the program area: data form 40h, 2448-byte sectors, and the subcode after the audio.
TEST(WriteDisc, WritesRwSubcode) {
    auto layout = two_tracks();
    layout.rw_subcode = true;
    const auto cue = dc::cd::make_cue_sheet(layout);
    EXPECT_EQ(cue[3], 0x01);                   // The lead-in: generated by the drive.
    EXPECT_EQ(cue[3 * 8 + 3], 0x40);           // Track 1 index 0.
    EXPECT_EQ(cue[cue.size() - 8 + 3], 0x01);  // The lead-out.

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    std::size_t position = 0;
    std::size_t sub_position = 0;
    const dc::cd::BurnSource subcode = [&sub_position](std::span<std::uint8_t> out) -> Result<void> {
        for (auto& b : out) {
            b = static_cast<std::uint8_t>((sub_position / 96 + sub_position) & 0x3F);
            ++sub_position;
        }
        return {};
    };
    ASSERT_TRUE(dc::cd::write_disc(drive, layout, counting_source(position), subcode, fast_options()).ok());
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(state->mode_page[4], 0x03);
    EXPECT_EQ(sub_position, 1050U * 96U);
    EXPECT_EQ(position, 1050U * 2352U);
    ASSERT_EQ(state->sectors[-150].size(), 2448U);
    EXPECT_TRUE(std::all_of(state->sectors[-150].begin(), state->sectors[-150].end(), [](auto b) { return b == 0; }));
    for (const std::int32_t lba : {0, 77, 1049}) {
        const auto& sector = state->sectors[lba];
        ASSERT_EQ(sector.size(), 2448U);
        const auto base = static_cast<std::size_t>(lba);
        EXPECT_EQ(sector[0], counting_byte(base * 2352));
        EXPECT_EQ(sector[2351], counting_byte(base * 2352 + 2351));
        for (std::size_t i = 0; i < 96; ++i) {
            const std::size_t at = base * 96 + i;
            ASSERT_EQ(sector[2352 + i], static_cast<std::uint8_t>((at / 96 + at) & 0x3F));
        }
    }

    // The subcode source must be there exactly when the layout has R-W subcode.
    auto other = std::make_shared<BurnerState>();
    auto other_drive = make_drive(other);
    EXPECT_FALSE(dc::cd::write_disc(other_drive, layout, counting_source(position), fast_options()).ok());
    EXPECT_FALSE(
        dc::cd::write_disc(other_drive, two_tracks(), counting_source(position), subcode, fast_options()).ok());
}

}  // namespace

namespace {

/// Gives the two-track layout for track at once: the same as two_tracks(), without the index 2.
DiscLayout tao_tracks() {
    DiscLayout layout = two_tracks();
    layout.tracks[1].indexes.clear();
    return layout;
}

/// Checks the command blocks and the track information of track at once.
TEST(BurnTao, CommandBlocks) {
    const auto info = dc::cd::read_track_information_cdb(dc::cd::invisible_track, 36);
    EXPECT_EQ(info.size, 10U);
    EXPECT_EQ(info.bytes[0], 0x52);
    EXPECT_EQ(info.bytes[1], 0x01);
    EXPECT_EQ(info.bytes[5], 0xFF);
    EXPECT_EQ(info.bytes[8], 36);
    const auto close = dc::cd::close_track_session_cdb(dc::cd::CloseFunction::session, 0, true);
    EXPECT_EQ(close.bytes[0], 0x5B);
    EXPECT_EQ(close.bytes[1], 0x01);
    EXPECT_EQ(close.bytes[2], 0x02);
    const auto track = dc::cd::close_track_session_cdb(dc::cd::CloseFunction::track, 0x0102, false);
    EXPECT_EQ(track.bytes[1], 0x00);
    EXPECT_EQ(track.bytes[2], 0x01);
    EXPECT_EQ(track.bytes[4], 0x01);
    EXPECT_EQ(track.bytes[5], 0x02);

    std::vector<std::uint8_t> data(36, 0);
    data[2] = 3;
    data[6] = 0x40;
    data[7] = 0x01;
    data[11] = 0x10;  // Track start 16.
    data[14] = 0x01;  // NWA 300 (012Ch).
    data[15] = 0x2C;
    data[17] = 0x05;  // Free blocks 0005C350h.
    data[18] = 0xC3;
    data[19] = 0x50;
    const auto parsed = dc::cd::parse_track_information(data);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value().track, 3);
    EXPECT_TRUE(parsed.value().blank);
    EXPECT_TRUE(parsed.value().next_writable_valid);
    EXPECT_EQ(parsed.value().track_start, 16);
    EXPECT_EQ(parsed.value().next_writable, 300);
    EXPECT_EQ(parsed.value().free_blocks, 0x05C350);
    EXPECT_FALSE(dc::cd::parse_track_information(std::span<const std::uint8_t>(data).first(19)));
}

/// Checks the Write Parameters page for track at once: control bits, audio pause, MCN and ISRC.
TEST(BurnTao, WriteParametersPage) {
    std::vector<std::uint8_t> page(52, 0xEE);
    page[0] = 0x05;
    dc::cd::WriteParameters parameters;
    parameters.write_type = dc::cd::WriteType::track_at_once;
    parameters.pre_emphasis = true;
    parameters.copy_permitted = true;
    parameters.mcn = "0123456789012";
    parameters.isrc = "USABC2600001";
    ASSERT_TRUE(dc::cd::apply_write_parameters(page, parameters));
    EXPECT_EQ(page[2] & 0x0F, 0x01);
    EXPECT_EQ(page[3], 0x03);
    EXPECT_EQ(page[4] & 0x0F, 0x00);
    EXPECT_EQ(page[14], 0x00);
    EXPECT_EQ(page[15], 150);
    EXPECT_EQ(page[16], 0x80);
    EXPECT_EQ(std::string(page.begin() + 17, page.begin() + 30), "0123456789012");
    EXPECT_EQ(page[30], 0x00);
    EXPECT_EQ(page[32], 0x80);
    EXPECT_EQ(std::string(page.begin() + 33, page.begin() + 45), "USABC2600001");
    EXPECT_EQ(page[45], 0x00);

    parameters.mcn.clear();
    parameters.isrc.clear();
    parameters.pre_emphasis = false;
    ASSERT_TRUE(dc::cd::apply_write_parameters(page, parameters));
    EXPECT_EQ(page[3], 0x02);
    EXPECT_EQ(page[16], 0x00);
    EXPECT_EQ(page[32], 0x00);
    EXPECT_FALSE(dc::cd::apply_write_parameters(std::span<std::uint8_t>(page).first(47), parameters));
}

/// Writes two tracks at once: one mode page and one next writable address for each track, the audio
/// of each track without its pregap, and the close of the session.
TEST(BurnTao, WritesTracks) {
    auto state = std::make_shared<BurnerState>();
    state->link_sectors = 2;
    state->busy_writes = 7;
    state->busy_polls = 2;
    auto drive = make_drive(state);
    std::size_t position = 0;
    double last_progress = -1.0;
    const auto result =
        dc::cd::write_disc_tao(drive, tao_tracks(), counting_source(position), fast_options(), [&](double p) {
            last_progress = p;
            return true;
        });
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_EQ(state->error, "");
    EXPECT_TRUE(state->cue_sheet.empty());
    EXPECT_EQ(state->track_nwas, (std::vector<std::int32_t>{0, 400 + 150 + 2}));
    ASSERT_EQ(state->mode_pages.size(), 2U);
    EXPECT_EQ(state->mode_pages[0][2] & 0x0F, 0x01);
    EXPECT_EQ(state->mode_pages[0][3], 0x00);
    EXPECT_EQ(state->mode_pages[0][16], 0x80);
    EXPECT_EQ(state->mode_pages[0][32], 0x00);
    EXPECT_EQ(state->mode_pages[1][3], 0x01);  // Pre-emphasis.
    EXPECT_EQ(state->mode_pages[1][32], 0x80);
    EXPECT_EQ(std::string(state->mode_pages[1].begin() + 33, state->mode_pages[1].begin() + 45), "USABC2600001");
    EXPECT_EQ(state->close_function, 2);
    EXPECT_FALSE(state->blank);
    EXPECT_EQ(last_progress, 1.0);
    EXPECT_EQ(position, std::size_t{1050} * 2352);
    ASSERT_EQ(state->sectors.size(), 900U);
    for (const std::int32_t lba : {0, 399}) {
        EXPECT_EQ(state->sectors[lba][5], counting_byte(static_cast<std::size_t>(lba) * 2352 + 5));
    }
    for (const std::int32_t i : {0, 499}) {
        const auto& sector = state->sectors[552 + i];
        EXPECT_EQ(sector[9], counting_byte(static_cast<std::size_t>(550 + i) * 2352 + 9));
    }
}

/// Track at once refuses CD-TEXT, R-W subcode, indexes and pregaps that are not 150 sectors.
TEST(BurnTao, RefusesLayouts) {
    auto layout = tao_tracks();
    EXPECT_TRUE(dc::cd::validate_tao_layout(layout));
    layout.cd_text = sample_text();
    EXPECT_FALSE(dc::cd::validate_tao_layout(layout));
    layout = tao_tracks();
    layout.rw_subcode = true;
    EXPECT_FALSE(dc::cd::validate_tao_layout(layout));
    layout = tao_tracks();
    layout.tracks[1].indexes = {100};
    EXPECT_FALSE(dc::cd::validate_tao_layout(layout));
    layout = tao_tracks();
    layout.tracks[1].pregap = 100;
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    std::size_t position = 0;
    const auto result = dc::cd::write_disc_tao(drive, layout, counting_source(position), fast_options());
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(state->mode_pages.empty());
}

/// A drive without a valid next writable address stops the write before the first WRITE.
TEST(BurnTao, NeedsAValidNextWritableAddress) {
    auto state = std::make_shared<BurnerState>();
    state->nwa_invalid = true;
    auto drive = make_drive(state);
    std::size_t position = 0;
    const auto result = dc::cd::write_disc_tao(drive, tao_tracks(), counting_source(position), fast_options());
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::parse);
    EXPECT_TRUE(state->sectors.empty());
}

/// Cancelling a track-at-once write stops the writes and ends the track.
TEST(BurnTao, CanBeCancelled) {
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    std::size_t position = 0;
    int calls = 0;
    const auto result = dc::cd::write_disc_tao(drive, tao_tracks(), counting_source(position), fast_options(),
                                               [&](double) { return ++calls < 3; });
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::conflict);
    EXPECT_TRUE(state->synced);
    EXPECT_EQ(state->close_function, -1);
}

}  // namespace
