// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "synthetic_mpeg.hpp"

#include <deckcast/base/byte_order.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/vcd/writer.hpp>

#include <gtest/gtest.h>

namespace dc::vcd {
namespace {

using synthetic::make_stream;
using synthetic::StreamOptions;
using synthetic::TempFolder;

/// Gives a raw sector of an image.
std::span<const u8, fs::kRawSectorBytes> sector_of(const std::vector<u8>& image, u32 sector) {
    return std::span<const u8, fs::kRawSectorBytes>(image.data() + static_cast<usize>(sector) * fs::kRawSectorBytes,
                                                    fs::kRawSectorBytes);
}

/// Gives the 2048 user bytes of a Form 1 sector.
std::span<const u8> user_of(const std::vector<u8>& image, u32 sector) {
    return sector_of(image, sector).subspan(24, 2048);
}

/// Gives the subheader of a sector as one number: file, channel, submode, coding.
u32 subheader_of(const std::vector<u8>& image, u32 sector) {
    return endian::be32(sector_of(image, sector).data() + 16);
}

/// Gives the options of a Super Video CD stream.
StreamOptions super_options() {
    StreamOptions options;
    options.mpeg2 = true;
    options.width = 480;
    options.height = 480;
    options.scan = true;
    return options;
}

/// Gives a disc with two tracks, a menu with a still, and an end.
Disc sample_disc(const TempFolder& folder) {
    Disc disc;
    disc.label = "SAMPLE";
    disc.album = "ALBUM";
    disc.application = "CDI/PLAYER.APP;1";
    const auto movie = folder.file("movie.mpg", make_stream());
    StreamOptions still;
    still.video_id = 0xE1;
    still.groups = 1;
    still.sound = false;
    disc.tracks = {{movie, {15 * 3003, 40 * 3003}}, {movie, {}}};
    disc.segments = {{movie}, {folder.file("menu.mpg", make_stream(still))}};
    SelectionList menu;
    menu.item = {PlayRef::Kind::segment, 1, 0};
    menu.choices = {{1, {1, 2, 3, 4}}};
    PlayList play;
    play.items = {{PlayRef::Kind::entry, 0, 1}, {PlayRef::Kind::track, 1, 0}};
    disc.lists = {{menu, {}, {}, {2, {}}, false}, {play, {}, {0, {}}, {0, {}}, false}, {EndList{}, {}, {}, {}, false}};
    return disc;
}

/// Writes a disc to memory.
std::vector<u8> write_disc(DiscWriter& writer) {
    fs::MemorySink sink(fs::kRawSectorBytes);
    const auto ok = writer.write(sink);
    EXPECT_TRUE(ok.ok()) << (ok.ok() ? "" : ok.error().message);
    return sink.take();
}

/// The places of a Video CD, the subheaders and the EDC of each sector.
TEST(DiscWriter, VideoCd) {
    const TempFolder folder("dc_vcd_writer");
    PlanOptions options;
    options.date = {2026, 12, 23, 10, 0, 0, 0};
    options.files = {{"/CDI/PLAYER.APP", 3000, fs::bytes_reader(std::vector<u8>(3000, 0x42))},
                     {"/EMPTY.TXT", 0, fs::bytes_reader({})}};
    auto plan = DiscWriter::plan(sample_disc(folder), options);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    DiscWriter& writer = plan.value();
    EXPECT_TRUE(writer.problems().empty());
    // 180 packs need two segments, so the still is segment 2.
    ASSERT_EQ(writer.segments().size(), 2U);
    EXPECT_EQ(writer.segments()[0].sector, 225U);
    EXPECT_EQ(writer.segments()[1].first, 2U);
    EXPECT_EQ(writer.segments()[1].sector, 525U);
    // After the segments: LOT_X (32 sectors), PSD_X (1) and the CD-i program (2).
    EXPECT_EQ(writer.data_sectors(), 675U + 35U);
    ASSERT_EQ(writer.tracks().size(), 2U);
    EXPECT_EQ(writer.tracks()[0].sector, 710U + 150U);
    EXPECT_EQ(writer.tracks()[0].sectors, 30U + 180U + 45U);
    EXPECT_EQ(writer.tracks()[0].entries, (std::vector<u32>{860 + 30 + 45, 860 + 30 + 135}));
    EXPECT_EQ(writer.sectors(), 860U + 255U + 150U + 255U + 150U);

    const auto image = write_disc(writer);
    ASSERT_EQ(image.size(), static_cast<usize>(writer.sectors()) * fs::kRawSectorBytes);
    for (u32 s = 0; s < writer.sectors(); ++s) {
        ASSERT_TRUE(fs::check_cd_sector(sector_of(image, s))) << s;
        ASSERT_EQ(endian::be24(sector_of(image, s).data() + 12), [&] {
            const auto address = fs::bcd_address(s + 150);
            return (static_cast<u32>(address.minute) << 16U) | (static_cast<u32>(address.second) << 8U) | address.frame;
        }());
    }
    EXPECT_EQ(subheader_of(image, 150), 0x00008900U);
    EXPECT_EQ(subheader_of(image, 225), 0x0101620FU);        // Video of a segment.
    EXPECT_EQ(subheader_of(image, 225 + 179), 0x0101E57FU);  // The last pack is sound.
    EXPECT_EQ(subheader_of(image, 225 + 180), 0x01006000U);  // The rest of the segment.
    EXPECT_EQ(subheader_of(image, 525), 0x0102621FU);        // The still.
    EXPECT_EQ(subheader_of(image, 675), 0x01000800U);        // LOT_X.VCD.
    EXPECT_EQ(subheader_of(image, 710), 0x00002000U);        // The gap before track 2.
    EXPECT_EQ(subheader_of(image, 860), 0x01006000U);        // The margin.
    EXPECT_EQ(subheader_of(image, 890), 0x0101620FU);        // The stream.
    EXPECT_EQ(subheader_of(image, 890 + 179), 0x0101657FU);  // The end of the stream.
    EXPECT_EQ(subheader_of(image, 860 + 254), 0x0100E000U);  // The end of the file.
    EXPECT_EQ(subheader_of(image, 1265 + 30), 0x0201620FU);  // Track 3 has file number 2.
    EXPECT_EQ(subheader_of(image, writer.sectors() - 1), 0x00002000U);

    auto info = read_info(user_of(image, 150));
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().album, "ALBUM");
    EXPECT_EQ(info.value().segments.size(), 3U);
    EXPECT_TRUE(info.value().segments[1].continued);
    EXPECT_EQ(info.value().highest_list, 3);
    auto entries = read_entries(user_of(image, 151));
    ASSERT_TRUE(entries.ok());
    EXPECT_EQ(entries.value(), (std::vector<EntryPlace>{{2, 860}, {2, 935}, {2, 1025}, {3, 1265}}));
}

/// Another reader finds the files of the data track, and the lists agree with the model.
TEST(DiscWriter, VolumeReadsBack) {
    const TempFolder folder("dc_vcd_volume");
    PlanOptions options;
    options.files = {{"/CDI/PLAYER.APP", 3000, fs::bytes_reader(std::vector<u8>(3000, 0x42))}};
    auto plan = DiscWriter::plan(sample_disc(folder), options);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto image = write_disc(plan.value());
    std::vector<u8> cooked;
    for (u32 s = 0; s < plan.value().data_sectors(); ++s) {
        const auto user = user_of(image, s);
        cooked.insert(cooked.end(), user.begin(), user.end());
    }
    EXPECT_EQ(endian::le32(&cooked[16 * 2048 + 80]), plan.value().data_sectors());
    EXPECT_EQ(std::string(&cooked[16 * 2048 + 8], &cooked[16 * 2048 + 26]), "CD-RTOS CD-BRIDGE ");
    fs::MemorySource source(cooked, 2048);
    auto volume = fs::open_iso9660(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    for (const auto& [path, size] : std::vector<std::pair<const char*, u64>>{{"/CDI/PLAYER.APP", 3000},
                                                                             {"/VCD/INFO.VCD", 2048},
                                                                             {"/VCD/ENTRIES.VCD", 2048},
                                                                             {"/VCD/LOT.VCD", 65536},
                                                                             {"/EXT/LOT_X.VCD", 65536},
                                                                             {"/SEGMENT/ITEM0001.DAT", 180 * 2048},
                                                                             {"/SEGMENT/ITEM0003.DAT", 30 * 2048},
                                                                             {"/MPEGAV/AVSEQ01.DAT", 255 * 2048},
                                                                             {"/MPEGAV/AVSEQ02.DAT", 255 * 2048}}) {
        auto entry = volume.value().find(path);
        ASSERT_TRUE(entry.ok()) << path;
        EXPECT_EQ(entry.value().size, size) << path;
    }
    auto app = volume.value().find("/CDI/PLAYER.APP");
    const auto at = static_cast<usize>(app.value().extents.front().block) * 2048;
    EXPECT_EQ(cooked[at], 0x42);
    EXPECT_EQ(cooked[at + 2999], 0x42);
    EXPECT_EQ(cooked[at + 3000], 0);
}

/// A Super Video CD: its folders and tables, and the scan information in the video.
TEST(DiscWriter, SuperVideoCd) {
    const TempFolder folder("dc_vcd_super");
    Disc disc;
    disc.kind = DiscKind::super_video_cd;
    disc.tracks = {{folder.file("movie.mpg", make_stream(super_options())), {}}};
    auto plan = DiscWriter::plan(disc);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_EQ(plan.value().data_sectors(), 300U);
    EXPECT_EQ(plan.value().tracks()[0].sector, 450U);
    EXPECT_EQ(plan.value().tracks()[0].sectors, 180U);
    const auto image = write_disc(plan.value());
    const auto tracks = user_of(image, 152);
    EXPECT_EQ(std::string(tracks.begin(), tracks.begin() + 8), "TRACKSVD");
    EXPECT_EQ(tracks[10], 1);
    EXPECT_EQ(tracks[12], 0x02);  // 2.002 s.
    EXPECT_EQ(tracks[14], 0x01 | (3U << 2U));
    const auto search = user_of(image, 153);
    EXPECT_EQ(std::string(search.begin(), search.begin() + 8), "SEARCHSV");
    EXPECT_EQ(search[11], 5);
    EXPECT_EQ(search[12], 1);
    EXPECT_EQ(endian::be24(&search[13]), 0x000800U);  // 450 + 150.
    EXPECT_EQ(endian::be24(&search[16]), 0x000845U);  // The access point at 45 packs.
    EXPECT_EQ(subheader_of(image, 450), 0x01016280U);
    EXPECT_EQ(subheader_of(image, 452), 0x01016480U);
    EXPECT_EQ(subheader_of(image, 450 + 179), 0x0101E580U);
    // The second access point: the block has the points at 0 and at 90, then the first and the last point.
    const auto user = sector_of(image, 450 + 45).subspan(24, 2324);
    const std::vector<u8> tag{0, 0, 1, 0xB2, 0x10, 0x0E};
    const auto block = std::search(user.begin(), user.end(), tag.begin(), tag.end());
    ASSERT_NE(block, user.end());
    EXPECT_EQ(std::vector<u8>(block + 6, block + 18),
              (std::vector<u8>{0, 0x80, 0x80, 0, 0x81, 0x95, 0, 0x80, 0x80, 0, 0x81, 0xE0}));
    EXPECT_TRUE(fs::check_cd_sector(sector_of(image, 450 + 45)));
}

/// The jumps of the scan information are at most 10 seconds.
TEST(DiscWriter, ScanPositions) {
    std::vector<AccessPoint> points;
    for (u32 i = 0; i < 30; ++i) {
        points.push_back({i * 75, i * kTicksPerSecond});
    }
    const auto middle = scan_positions(points, 15, true);
    EXPECT_EQ(middle, (std::array<u8, 12>{0, 0x94, 0x80, 0, 0x96, 0x80, 0, 0x85, 0x80, 0, 0xA5, 0x80}));
    const auto later = scan_positions(points, 15, false);
    EXPECT_EQ(later[1], 0x95);
    const auto first = scan_positions(points, 0, true);
    EXPECT_EQ(first, (std::array<u8, 12>{0xFF, 0xFF, 0xFF, 0, 0x81, 0x80, 0, 0x80, 0x80, 0, 0x90, 0x80}));
    EXPECT_EQ(scan_positions(points, 30, true)[0], 0xFF);
}

/// The CUE sheet has the pregaps, and the entries as index points.
TEST(DiscWriter, CueSheet) {
    const TempFolder folder("dc_vcd_cue");
    Disc disc = sample_disc(folder);
    disc.segments.clear();
    disc.lists.clear();
    auto plan = DiscWriter::plan(disc);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_EQ(plan.value().cue_sheet("disc.bin"),
              "FILE \"disc.bin\" BINARY\r\n"
              "  TRACK 01 MODE2/2352\r\n    FLAGS DCP\r\n    INDEX 01 00:00:00\r\n"
              "  TRACK 02 MODE2/2352\r\n    FLAGS DCP\r\n    INDEX 00 00:04:00\r\n    INDEX 01 00:06:00\r\n"
              "    INDEX 02 00:07:00\r\n    INDEX 03 00:08:15\r\n"
              "  TRACK 03 MODE2/2352\r\n    FLAGS DCP\r\n    INDEX 00 00:09:30\r\n    INDEX 01 00:11:30\r\n");
}

/// The errors of the model and of the streams stop the plan. any_stream makes a stream error a warning.
TEST(DiscWriter, Errors) {
    const TempFolder folder("dc_vcd_errors");
    EXPECT_FALSE(DiscWriter::plan({}).ok());
    Disc disc = sample_disc(folder);
    disc.kind = DiscKind::super_video_cd;
    EXPECT_EQ(DiscWriter::plan(disc).error().code, ErrorCode::invalid_argument);
    PlanOptions any;
    any.any_stream = true;
    auto plan = DiscWriter::plan(disc, any);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_FALSE(plan.value().problems().empty());
    fs::MemorySink cooked(2048);
    EXPECT_FALSE(plan.value().write(cooked).ok());
    const std::atomic<bool> cancel{true};
    fs::MemorySink raw(fs::kRawSectorBytes);
    EXPECT_EQ(plan.value().write(raw, {}, &cancel).error().code, ErrorCode::conflict);
}

/// The checks of the model.
TEST(VcdDisc, Check) {
    Disc disc;
    disc.tracks = {{"a.mpg", {100, 200}}};
    EXPECT_TRUE(check_disc(disc).empty());
    /// Tells if a changed disc has an error.
    const auto fails = [&](const std::function<void(Disc&)>& change) {
        Disc changed = disc;
        change(changed);
        return has_errors(check_disc(changed));
    };
    EXPECT_TRUE(fails([](Disc& d) { d.tracks.clear(); }));
    EXPECT_TRUE(fails([](Disc& d) { d.tracks.resize(99); }));
    EXPECT_TRUE(fails([](Disc& d) { d.tracks[0].entries = {200, 100}; }));
    EXPECT_TRUE(fails([](Disc& d) { d.album = "lower case"; }));
    EXPECT_TRUE(fails([](Disc& d) { d.disc_number = 2; }));
    EXPECT_TRUE(fails([](Disc& d) { d.lists = {{PlayList{}, {}, {}, {}, false}}; }));
    EXPECT_TRUE(fails([](Disc& d) { d.lists = {{EndList{}, {4, {}}, {}, {}, false}}; }));
    EXPECT_TRUE(fails([](Disc& d) {
        PlayList play;
        play.items = {{PlayRef::Kind::entry, 0, 3}};
        d.lists = {{play, {}, {}, {}, false}};
    }));
    SelectionList by_entry;
    by_entry.item = {PlayRef::Kind::track, 0, 0};
    by_entry.default_mode = SelectionList::DefaultMode::by_entry;
    by_entry.choices.resize(3);
    EXPECT_FALSE(fails([&](Disc& d) { d.lists = {{by_entry, {}, {}, {}, false}}; }));
    by_entry.choices.resize(2);
    EXPECT_TRUE(fails([&](Disc& d) { d.lists = {{by_entry, {}, {}, {}, false}}; }));
}

}  // namespace
}  // namespace dc::vcd
