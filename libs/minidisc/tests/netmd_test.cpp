// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/netmd.hpp>
#include <deckcast/minidisc/titles.hpp>

#include "emulated_netmd.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

using test::EmulatedNetmd;
using test::EmulatedTrack;

/// Gives the bytes of a frame as a list, for comparisons.
std::vector<u8> bytes(std::initializer_list<u8> list) {
    return list;
}

/// The frame builders give the bytes of the clean-room description.
TEST(Netmd, Frames) {
    EXPECT_EQ(read_title_frame(descriptor::disc_title, 0),
              bytes({0x00, 0x18, 0x06, 0x02, 0x20, 0x18, 0x01, 0x00, 0x00, 0x30, 0x00, 0x0A, 0x00, 0xFF, 0x00, 0x00,
                     0x00, 0x00, 0x00}));
    EXPECT_EQ(open_descriptor_frame(descriptor::disc_title, DescriptorAction::open_write),
              bytes({0x00, 0x18, 0x08, 0x18, 0x01, 0x03, 0x00}));
    EXPECT_EQ(move_track_frame(2, 0),
              bytes({0x00, 0x18, 0x43, 0xFF, 0x00, 0x00, 0x20, 0x10, 0x01, 0x00, 0x02, 0x20, 0x10, 0x01, 0x00, 0x00}));
    EXPECT_EQ(track_length_frame(3), bytes({0x00, 0x18, 0x06, 0x02, 0x20, 0x10, 0x01, 0x00, 0x03, 0x30, 0x00, 0x01,
                                            0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00}));
    EXPECT_EQ(erase_track_frame(1), bytes({0x00, 0x18, 0x40, 0xFF, 0x01, 0x00, 0x20, 0x10, 0x01, 0x00, 0x01}));
    EXPECT_EQ(play_frame(PlayMode::pause), bytes({0x00, 0x18, 0xC3, 0xFF, 0x7D, 0x00, 0x00, 0x00}));
    const auto write = write_title_frame(descriptor::track_titles, 1, "Hi", 5);
    EXPECT_EQ(write, bytes({0x00, 0x18, 0x07, 0x02, 0x20, 0x18, 0x02, 0x00, 0x01, 0x30, 0x00, 0x0A,
                            0x00, 0x50, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x05, 'H',  'i'}));
}

/// The device list has the models of the driver files.
TEST(Netmd, Models) {
    const NetmdModel* model = find_netmd_model(sony_vendor_id, 0x0086);
    ASSERT_NE(model, nullptr);
    EXPECT_STREQ(model->name, "MZ-N707");
    EXPECT_EQ(find_netmd_model(sony_vendor_id, 0x0001), nullptr);
    EXPECT_EQ(find_netmd_model(0x1234, 0x0086), nullptr);
    EXPECT_GE(netmd_models().size(), 28U);
}

/// Titles, counts, lengths and encodings read from the emulated device.
TEST(Netmd, ReadDisc) {
    EmulatedNetmd usb;
    usb.disc_title = "0;Mix//1-2;Side A//";
    usb.tracks = {EmulatedTrack{"One", {0, 3, 25, 40}, 0x90, 0x00}, EmulatedTrack{"Two", {0, 4, 1, 2}, 0x92, 0x00},
                  EmulatedTrack{"Three", {0, 0, 59, 0}, 0x90, 0x01}};
    NetmdDevice device(usb);
    auto title = device.disc_title();
    ASSERT_TRUE(title.ok()) << title.error().message;
    EXPECT_EQ(title.value(), usb.disc_title);
    auto parsed = parse_disc_title(title.value());
    ASSERT_TRUE(parsed.ok());
    EXPECT_EQ(parsed.value().groups.size(), 1U);
    auto count = device.track_count();
    ASSERT_TRUE(count.ok());
    EXPECT_EQ(count.value(), 3);
    auto name = device.track_title(2);
    ASSERT_TRUE(name.ok());
    EXPECT_EQ(name.value(), "Three");
    auto length = device.track_length(0);
    ASSERT_TRUE(length.ok());
    EXPECT_EQ(length.value().minutes, 3);
    EXPECT_EQ(length.value().seconds, 25);
    EXPECT_EQ(length.value().samples(), (3 * 60 + 25) * 44100 + 40 * 512);
    auto lp2 = device.track_encoding(1);
    ASSERT_TRUE(lp2.ok());
    EXPECT_EQ(lp2.value().mode, Mode::lp2);
    auto mono = device.track_encoding(2);
    ASSERT_TRUE(mono.ok());
    EXPECT_EQ(mono.value().mode, Mode::sp_mono);
}

/// A long title comes in more than one reply.
TEST(Netmd, LongTitleInParts) {
    EmulatedNetmd usb;
    usb.max_chunk = 20;
    usb.disc_title = std::string(100, 'x') + "end";
    NetmdDevice device(usb);
    auto title = device.disc_title();
    ASSERT_TRUE(title.ok()) << title.error().message;
    EXPECT_EQ(title.value(), usb.disc_title);
}

/// Writes change the titles; erase and move change the tracks; INTERIM replies are skipped.
TEST(Netmd, EditDisc) {
    EmulatedNetmd usb;
    usb.interim_replies = 2;
    usb.tracks = {EmulatedTrack{"A", {}, 0x90, 0}, EmulatedTrack{"B", {}, 0x90, 0}, EmulatedTrack{"C", {}, 0x90, 0}};
    NetmdDevice device(usb);
    ASSERT_TRUE(device.set_disc_title("0;New//1-2;G//").ok());
    EXPECT_EQ(usb.disc_title, "0;New//1-2;G//");
    ASSERT_TRUE(device.set_track_title(1, "Bee").ok());
    EXPECT_EQ(usb.tracks[1].title, "Bee");
    ASSERT_TRUE(device.move_track(2, 0).ok());
    EXPECT_EQ(usb.tracks[0].title, "C");
    ASSERT_TRUE(device.erase_track(1).ok());
    ASSERT_EQ(usb.tracks.size(), 2U);
    EXPECT_EQ(usb.tracks[1].title, "Bee");
    ASSERT_TRUE(device.go_to_track(1).ok());
    EXPECT_EQ(usb.position, 1);
    ASSERT_TRUE(device.play().ok());
    EXPECT_EQ(usb.play_mode, 0x75);
    ASSERT_TRUE(device.stop().ok());
    EXPECT_EQ(usb.play_mode, -1);
}

/// REJECTED and NOT IMPLEMENTED replies become errors.
TEST(Netmd, Errors) {
    EmulatedNetmd usb;
    NetmdDevice device(usb);
    auto erase = device.erase_track(5);
    ASSERT_FALSE(erase.ok());
    EXPECT_EQ(erase.error().code, ErrorCode::conflict);
    auto eject = device.exchange(eject_frame());
    ASSERT_FALSE(eject.ok());
    EXPECT_EQ(eject.error().code, ErrorCode::unsupported);
    EXPECT_FALSE(device.exchange(std::vector<u8>{0x00}).ok());
}

/// A device that never replies gives a time-out.
TEST(Netmd, TimeOut) {
    class Silent final : public UsbControl {
    public:
        Result<void> control_out(u8, u8, u16, u16, std::span<const u8>) override { return {}; }
        Result<std::vector<u8>> control_in(u8, u8, u16, u16, usize) override { return std::vector<u8>{0, 0, 0, 0}; }
        void wait_ms(s32) override {}
    } silent;
    NetmdDevice device(silent, NetmdOptions{10, 100});
    auto reply = device.exchange(stop_frame());
    ASSERT_FALSE(reply.ok());
    EXPECT_EQ(reply.error().code, ErrorCode::io);
}

}  // namespace
}  // namespace dc::minidisc
