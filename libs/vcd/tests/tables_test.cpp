// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/byte_order.hpp>
#include <deckcast/vcd/tables.hpp>

#include <gtest/gtest.h>

namespace dc::vcd {
namespace {

using Kind = PlayRef::Kind;

/// INFO comes back with the same values.
TEST(VcdTables, InfoRoundTrip) {
    InfoTable info;
    info.album = "MY_ALBUM";
    info.disc_count = 3;
    info.disc_number = 2;
    info.tracks = {VideoSystem::ntsc, VideoSystem::pal};
    info.restriction = 2;
    info.next_disc_second_list = true;
    info.extended = true;
    info.psd_bytes = 88;
    info.first_segment = 225;
    info.highest_list = 4;
    info.segments = {{SoundContents::stereo, PictureKind::motion, VideoSystem::pal, false},
                     {SoundContents::stereo, PictureKind::motion, VideoSystem::pal, true},
                     {SoundContents::none, PictureKind::still_high, VideoSystem::ntsc, false}};
    const auto bytes = make_info(info);
    ASSERT_EQ(bytes.size(), kTableBytes);
    EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 8), "VIDEO_CD");
    EXPECT_EQ(bytes[8], 2);
    EXPECT_EQ(bytes[0x1E], 0x02);
    EXPECT_EQ(bytes[0x2B], 0x04 | 0x20 | 0x80);
    EXPECT_EQ(bytes[0x31], 0x05);  // 225 + 150 = 00:05:00.
    EXPECT_EQ(bytes[0x33], 8);
    EXPECT_EQ(bytes[0x38], 0x1E);
    EXPECT_EQ(bytes[0x39], 0x3E);
    EXPECT_EQ(bytes[0x3A], 0x08);
    auto back = read_info(bytes);
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(back.value().album, "MY_ALBUM");
    EXPECT_EQ(back.value().disc_count, 3);
    EXPECT_EQ(back.value().disc_number, 2);
    EXPECT_EQ(back.value().tracks[1], VideoSystem::pal);
    EXPECT_EQ(back.value().restriction, 2);
    EXPECT_TRUE(back.value().next_disc_second_list);
    EXPECT_FALSE(back.value().next_disc_second_track);
    EXPECT_TRUE(back.value().extended);
    EXPECT_EQ(back.value().psd_bytes, 88U);
    EXPECT_EQ(back.value().first_segment, 225U);
    EXPECT_EQ(back.value().segments, info.segments);
    EXPECT_FALSE(read_info(std::vector<u8>(kTableBytes, 0)).ok());
    EXPECT_FALSE(read_info(std::span<const u8>(bytes).first(100)).ok());
}

/// ENTRIES comes back with the same values.
TEST(VcdTables, EntriesRoundTrip) {
    const std::vector<EntryPlace> entries{{2, 450}, {2, 1200}, {12, 300000}};
    const auto bytes = make_entries(DiscKind::video_cd, entries);
    EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 8), "ENTRYVCD");
    EXPECT_EQ(bytes[11], 3);
    EXPECT_EQ(bytes[12 + 8], 0x12);
    auto back = read_entries(bytes);
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(back.value(), entries);
    auto bad = bytes;
    bad[10] = 0x20;
    EXPECT_FALSE(read_entries(bad).ok());
}

/// The wait times have two scales.
TEST(VcdTables, WaitTimes) {
    EXPECT_EQ(wait_byte(0), 0);
    EXPECT_EQ(wait_byte(60), 60);
    EXPECT_EQ(wait_byte(70), 61);
    EXPECT_EQ(wait_byte(2000), 254);
    EXPECT_EQ(wait_byte(9999), 254);
    EXPECT_EQ(wait_byte(kNoEnd), 255);
    for (s32 byte = 0; byte < 256; ++byte) {
        EXPECT_EQ(wait_byte(wait_seconds(static_cast<u8>(byte))), byte);
    }
}

/// The numbers of tracks, entries and segments go both ways.
TEST(VcdTables, ItemNumbers) {
    ItemNumbers numbers;
    numbers.first_entry = {0, 3};
    numbers.first_segment = {0, 4};
    for (const auto& [item, number] : std::vector<std::pair<PlayRef, u16>>{{{Kind::nothing, 0, 0}, u16{0}},
                                                                           {{Kind::track, 0, 0}, u16{2}},
                                                                           {{Kind::track, 97, 0}, u16{99}},
                                                                           {{Kind::entry, 0, 2}, u16{102}},
                                                                           {{Kind::entry, 1, 0}, u16{103}},
                                                                           {{Kind::segment, 0, 0}, u16{1000}},
                                                                           {{Kind::segment, 1, 0}, u16{1004}}}) {
        EXPECT_EQ(numbers.number_of(item), number);
        EXPECT_EQ(numbers.item_of(number), item);
    }
    EXPECT_EQ(numbers.item_of(1), PlayRef{});
    EXPECT_EQ(numbers.item_of(700), PlayRef{});
    EXPECT_EQ(numbers.item_of(5000), PlayRef{});
    const std::vector<EntryPlace> entries{{2, 450}, {2, 500}, {3, 900}};
    const std::vector<Contents> segments{{}, {SoundContents::none, PictureKind::none, VideoSystem::ntsc, true}, {}};
    const ItemNumbers read = ItemNumbers::from_tables(entries, segments);
    EXPECT_EQ(read.first_entry, (std::vector<u32>{0, 2}));
    EXPECT_EQ(read.first_segment, (std::vector<u32>{0, 2}));
}

/// Gives a menu, two play lists (one hidden) and an end list, with all fields in use.
std::vector<ControlList> sample_lists() {
    SelectionList menu;
    menu.item = {Kind::segment, 0, 0};
    menu.first_number = 3;
    menu.choices = {{1, {10, 20, 30, 40}}, {2, {50, 60, 70, 80}}, {}};
    menu.by_default = {1, {1, 2, 3, 4}};
    menu.timeout = {3, {}};
    menu.wait = 70;
    menu.plays = 0;
    menu.finish_item = true;
    PlayList first;
    first.items = {{Kind::track, 0, 0}, {Kind::entry, 1, 1}};
    first.wait = 5;
    first.pause_wait = kNoEnd;
    first.play_time = 300;
    PlayList second;
    second.items = {{Kind::segment, 1, 0}};
    return {{menu, {}, {1, {5, 6, 7, 8}}, {3, {}}, false},
            {first, {0, {}}, {2, {}}, {0, {}}, false},
            {second, {}, {0, {}}, {0, {}}, true},
            {EndList{}, {}, {}, {}, false}};
}

/// The lists come back from each form. The plain form has no areas.
TEST(VcdTables, ControlRoundTrip) {
    ItemNumbers numbers;
    numbers.first_entry = {0, 1};
    numbers.first_segment = {0, 1};
    const auto lists = sample_lists();
    for (const ControlForm form : {ControlForm::plain, ControlForm::extended, ControlForm::super_video}) {
        auto tables = make_control(lists, numbers, form);
        ASSERT_TRUE(tables.ok());
        const auto& psd = tables.value().psd;
        EXPECT_EQ(tables.value().lot.size(), kLotBytes);
        EXPECT_EQ(psd.size() % 8, 0U);
        EXPECT_EQ(psd[0], form == ControlForm::extended ? 0x1A : 0x18);
        EXPECT_EQ(psd[1], form == ControlForm::super_video ? 1 : 0);
        // List 3 is hidden, so the LOT does not have it.
        EXPECT_EQ(endian::be16(&tables.value().lot[6]), 0xFFFF);
        EXPECT_EQ(endian::be16(&tables.value().lot[10]), 0xFFFF);
        auto back = read_control(tables.value().lot, psd, numbers, form);
        ASSERT_TRUE(back.ok()) << back.error().message;
        // The hidden list comes last, so its index changes.
        ASSERT_EQ(back.value().size(), 4U);
        EXPECT_TRUE(back.value()[3].hidden);
        EXPECT_TRUE(std::holds_alternative<EndList>(back.value()[2].body));
        EXPECT_EQ(std::get<PlayList>(back.value()[1].body), std::get<PlayList>(lists[1].body));
        const auto& menu = std::get<SelectionList>(back.value()[0].body);
        EXPECT_EQ(menu.first_number, 3);
        EXPECT_EQ(menu.wait, 70);
        EXPECT_EQ(menu.plays, 0);
        EXPECT_TRUE(menu.finish_item);
        ASSERT_EQ(menu.choices.size(), 3U);
        EXPECT_EQ(menu.choices[1].list, 3U);
        EXPECT_FALSE(menu.choices[2].list);
        const bool areas = form != ControlForm::plain;
        EXPECT_EQ(menu.choices[0].area, areas ? (Area{10, 20, 30, 40}) : Area{});
        EXPECT_EQ(menu.by_default.area, areas ? (Area{1, 2, 3, 4}) : Area{});
        EXPECT_EQ(back.value()[0].next.area, areas ? (Area{5, 6, 7, 8}) : Area{});
    }
}

/// Damaged tables give an error or a smaller result, never a read after the end.
TEST(VcdTables, DamagedControl) {
    ItemNumbers numbers;
    numbers.first_entry = {0, 1};
    numbers.first_segment = {0, 1};
    auto tables = make_control(sample_lists(), numbers, ControlForm::super_video);
    ASSERT_TRUE(tables.ok());
    const auto& psd = tables.value().psd;
    for (usize size = 0; size < psd.size(); ++size) {
        std::vector<u8> cut(psd.begin(), psd.begin() + static_cast<ssize>(size));
        (void)read_control(tables.value().lot, cut, numbers, ControlForm::super_video);
    }
    for (usize at = 0; at < psd.size(); ++at) {
        for (const u8 value : {u8{0x00}, u8{0x10}, u8{0x1F}, u8{0xFF}}) {
            auto changed = psd;
            changed[at] = value;
            (void)read_control(tables.value().lot, changed, numbers, ControlForm::super_video);
        }
    }
    EXPECT_FALSE(read_control({}, psd, numbers, ControlForm::plain).ok());
}

}  // namespace
}  // namespace dc::vcd
