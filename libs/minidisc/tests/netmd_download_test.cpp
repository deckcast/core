// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/netmd_download.hpp>

#include "emulated_netmd.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

// The values in this file are the dummy values of dub/clean-room/netmd-download.md, section 11.
// They are not NetMD keys. A real device refuses them.

namespace dc::minidisc {
namespace {

/// Gives the bytes of a frame as a list, for comparisons.
std::vector<u8> bytes(std::initializer_list<u8> list) {
    return list;
}

/// The secure header with a sub-command and the FF status byte.
std::vector<u8> header(u8 sub_command) {
    return {0x00, 0x18, 0x00, 0x08, 0x00, 0x46, 0xF0, 0x03, 0x01, 0x03, sub_command, 0xFF};
}

/// Appends b to a.
std::vector<u8> join(std::vector<u8> a, const std::vector<u8>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

constexpr std::array<u8, 16> dummy_root_key = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF,
                                               0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54, 0x32, 0x10};
constexpr DesBlock dummy_host_nonce = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
constexpr DesBlock dummy_device_nonce = {0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22};
constexpr DesBlock dummy_kek = {0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8};
constexpr std::array<u8, 20> dummy_content_id = {0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39,
                                                 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43};
constexpr DesBlock dummy_session_key = {0xF5, 0xE4, 0xEF, 0x7D, 0xB1, 0x19, 0x11, 0xA2};

/// The session key is the retail MAC of the two nonces (section 11.2).
TEST(NetmdDownload, SessionKey) {
    EXPECT_EQ(session_key(dummy_root_key, dummy_host_nonce, dummy_device_nonce), dummy_session_key);
}

/// The setup frame holds the content id and the KEK, encrypted with the session key (section 11.3).
TEST(NetmdDownload, SetupFrame) {
    const auto expected = join(
        header(0x22),
        bytes({0x00, 0x00, 0xA9, 0x45, 0xD8, 0xC6, 0x35, 0x1E, 0xA9, 0x2B, 0x5B, 0x22, 0xDE, 0xBA, 0x5F, 0x78, 0xE4,
               0x79, 0x56, 0x63, 0x0C, 0x87, 0x43, 0xFC, 0x4F, 0x70, 0x65, 0x38, 0x81, 0x92, 0xC4, 0xA1, 0x57, 0x29}));
    const auto frame = setup_download_frame(dummy_session_key, dummy_content_id, dummy_kek);
    EXPECT_EQ(frame.size(), 46u);
    EXPECT_EQ(frame, expected);
}

/// The bulk header wraps the data key, and the audio is one CBC chain over all parts (section 11.4).
TEST(NetmdDownload, BulkStream) {
    const DesBlock data_key = {0x0F, 0x1E, 0x2D, 0x3C, 0x4B, 0x5A, 0x69, 0x78};
    const DesBlock iv = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
    const auto expected_cipher =
        bytes({0x41, 0xDC, 0x19, 0xF9, 0x70, 0xE7, 0x63, 0x99, 0x9D, 0x72, 0x37, 0x9A, 0xD7, 0x82, 0x29, 0x40});
    std::vector<u8> audio =
        bytes({0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F});

    BulkStream stream(audio.size(), dummy_kek, data_key, iv);
    const auto head = stream.header();
    EXPECT_EQ(std::vector<u8>(head.begin(), head.end()),
              bytes({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x36, 0x13, 0xC0, 0xEF,
                     0xFB, 0xCE, 0x82, 0x19, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07}));

    std::vector<u8> whole = audio;
    stream.encrypt(whole);
    EXPECT_EQ(whole, expected_cipher);

    BulkStream parts(audio.size(), dummy_kek, data_key, iv);
    std::vector<u8> split = audio;
    parts.encrypt(std::span<u8>(split).first(8));
    parts.encrypt(std::span<u8>(split).subspan(8));
    EXPECT_EQ(split, expected_cipher);
}

/// The commit frame holds the authenticator E_SK(0) (section 11.5).
TEST(NetmdDownload, CommitFrame) {
    EXPECT_EQ(
        commit_track_frame(3, dummy_session_key),
        join(header(0x48), bytes({0x00, 0x10, 0x01, 0x00, 0x03, 0xEA, 0x42, 0x13, 0x84, 0xBF, 0x9A, 0x98, 0x33})));
}

/// The final reply of 28 gives the track number, the UUID and the content id (section 11.6).
TEST(NetmdDownload, TrackReply) {
    std::vector<u8> reply = join(header(0x28), bytes({0x00, 0x01, 0x00, 0x10, 0x01, 0x00, 0x05, 0x00, 0x94, 0x02, 0x00,
                                                      0x00, 0x00, 0x64, 0x00, 0x00, 0x4B, 0x18}));
    reply[0] = 0x09;
    reply[11] = 0x00;
    reply = join(
        reply, bytes({0xD2, 0xBB, 0x02, 0x61, 0x12, 0xCE, 0x6D, 0x73, 0x3C, 0x39, 0x4A, 0x0B, 0xFC, 0x21, 0x1B, 0xA9,
                      0xBD, 0x4E, 0xBE, 0xDC, 0x29, 0xC1, 0xCF, 0x79, 0x4D, 0x63, 0x92, 0x37, 0x9A, 0x88, 0x71, 0xAF}));
    auto receipt = parse_send_track_reply(reply, dummy_session_key);
    ASSERT_TRUE(receipt);
    EXPECT_EQ(receipt.value().track, 5);
    EXPECT_EQ(receipt.value().uuid, (DesBlock{0xC0, 0xC1, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7}));
    EXPECT_EQ(receipt.value().content_id, dummy_content_id);

    reply.resize(40);
    EXPECT_EQ(parse_send_track_reply(reply, dummy_session_key).error().code, ErrorCode::parse);
}

/// The frames that need no keys (section 11.7, sections 4 and 5).
TEST(NetmdDownload, KeylessFrames) {
    EXPECT_EQ(send_track_frame(WireFormat::lp2, DiscFormat::lp2, 100),
              join(header(0x28), bytes({0x00, 0x01, 0x00, 0x10, 0x01, 0xFF, 0xFF, 0x00, 0x94, 0x02, 0x00, 0x00, 0x00,
                                        0x64, 0x00, 0x00, 0x4B, 0x18})));
    EXPECT_EQ(send_track_frame(WireFormat::pcm, DiscFormat::sp_stereo, 87),
              join(header(0x28), bytes({0x00, 0x01, 0x00, 0x10, 0x01, 0xFF, 0xFF, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00,
                                        0x57, 0x00, 0x02, 0xB8, 0x18})));
    EXPECT_EQ(exchange_nonces_frame(dummy_host_nonce),
              join(header(0x20), bytes({0x00, 0x00, 0x00, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11})));
    EXPECT_EQ(secure_frame(secure::enter_session), header(0x80));
    EXPECT_EQ(disable_protection_frame(), join(header(0x2B), bytes({0x00, 0x01})));
    EXPECT_EQ(forget_session_key_frame(), join(header(0x21), bytes({0x00, 0x00, 0x00})));
    EXPECT_EQ(acquire_frame(),
              bytes({0x00, 0xFF, 0x01, 0x0C, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}));
    EXPECT_EQ(release_frame(),
              bytes({0x00, 0xFF, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}));
}

/// The EKB frame has the lengths, the key count, the depth, the id, the chain and the signature.
TEST(NetmdDownload, KeyDataFrame) {
    Ekb ekb;
    ekb.depth = 9;
    ekb.id = 0x01020304;
    ekb.chain.assign(32, 0xC0);
    ekb.signature.fill(0x5A);
    auto frame = send_key_data_frame(ekb);
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame.value().size(), 90u);
    const std::vector<u8> start(frame.value().begin(), frame.value().begin() + 34);
    EXPECT_EQ(start, join(header(0x12), bytes({0x00, 0x48, 0x00, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00,
                                               0x00, 0x00, 0x09, 0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00})));
    EXPECT_EQ(frame.value()[34], 0xC0);
    EXPECT_EQ(frame.value()[66], 0x5A);

    ekb.chain.resize(20);
    EXPECT_EQ(send_key_data_frame(ekb).error().code, ErrorCode::invalid_argument);
}

/// PCM goes big-endian and is padded to whole 2048-byte frames (section 9.4).
TEST(NetmdDownload, PcmTrack) {
    std::vector<s16> samples(44100 * 2, 0);
    samples[0] = 0x1234;
    samples[1] = -2;
    auto track = make_pcm_track(samples);
    ASSERT_TRUE(track);
    EXPECT_EQ(track.value().frame_count, 87u);
    EXPECT_EQ(track.value().data.size(), 178176u);
    EXPECT_EQ(track.value().data[0], 0x12);
    EXPECT_EQ(track.value().data[1], 0x34);
    EXPECT_EQ(track.value().data[2], 0xFF);
    EXPECT_EQ(track.value().data[3], 0xFE);

    EXPECT_FALSE(make_pcm_track(std::vector<s16>(3)));
    EXPECT_FALSE(make_pcm_track(samples, DiscFormat::lp2));
    EXPECT_FALSE(make_atrac3_track(WireFormat::pcm, std::vector<u8>(10)));
    auto lp4 = make_atrac3_track(WireFormat::lp4, std::vector<u8>(100, 1));
    ASSERT_TRUE(lp4);
    EXPECT_EQ(lp4.value().frame_count, 2u);
    EXPECT_EQ(lp4.value().disc, DiscFormat::lp4);
    EXPECT_EQ(lp4.value().data[100], 0);
}

/// A key file with entries in memory.
struct KeyMap {
    std::map<std::string, std::vector<u8>, std::less<>> entries;

    /// Gives an entry, or an empty span.
    std::span<const u8> operator()(std::string_view name) const {
        auto found = entries.find(name);
        return found == entries.end() ? std::span<const u8>{} : std::span<const u8>(found->second);
    }
};

/// Makes a key map with the dummy values.
KeyMap dummy_keys() {
    KeyMap map;
    map.entries["root_key"].assign(dummy_root_key.begin(), dummy_root_key.end());
    map.entries["ekb_id"] = {0x00, 0x01, 0x00, 0x02};
    map.entries["ekb_depth"] = {0x00, 0x00, 0x00, 0x09};
    map.entries["ekb_chain"].assign(32, 0xC0);
    map.entries["ekb_signature"].assign(24, 0x5A);
    map.entries["kek"].assign(dummy_kek.begin(), dummy_kek.end());
    map.entries["content_id"].assign(dummy_content_id.begin(), dummy_content_id.end());
    return map;
}

/// The keys load from the entries, and each length is checked.
TEST(NetmdDownload, LoadKeys) {
    KeyMap map = dummy_keys();
    auto keys = load_download_keys(map);
    ASSERT_TRUE(keys);
    EXPECT_EQ(keys.value().main.id, 0x00010002u);
    EXPECT_EQ(keys.value().main.depth, 9u);
    EXPECT_EQ(keys.value().main.chain.size(), 32u);
    EXPECT_FALSE(keys.value().alternative);

    map.entries["kek"].pop_back();
    EXPECT_EQ(load_download_keys(map).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(load_download_keys(KeyMap{}).error().code, ErrorCode::unsupported);
}

/// The alternative EKB is used only for a blank leaf id on product 0x0081.
TEST(NetmdDownload, SelectEkb) {
    KeyMap map = dummy_keys();
    map.entries["alt_root_key"].assign(16, 0x77);
    map.entries["alt_ekb_id"] = {0, 0, 0, 7};
    map.entries["alt_ekb_depth"] = {0, 0, 0, 1};
    map.entries["alt_ekb_chain"].assign(16, 0x01);
    map.entries["alt_ekb_signature"].assign(24, 0x02);
    auto keys = load_download_keys(map);
    ASSERT_TRUE(keys);
    ASSERT_TRUE(keys.value().alternative);
    const std::vector<u8> blank(8, 0xFF);
    const std::vector<u8> leaf = {0x01, 0x00, 0x00, 0x12, 0x34, 0x56, 0x00, 0x00};
    EXPECT_EQ(select_ekb(keys.value(), blank, 0x0081).id, 7u);
    EXPECT_EQ(select_ekb(keys.value(), blank, 0x0086).id, 0x00010002u);
    EXPECT_EQ(select_ekb(keys.value(), leaf, 0x0081).id, 0x00010002u);
}

/// Gives counting bytes for the nonce and the data key, so that a test can repeat.
void counting_random(std::span<u8> out) {
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>(0x10 + i);
    }
}

/// A full download to the emulated device: the device gets the plain audio back, the title and the commit.
TEST(NetmdDownload, DownloadToEmulatedDevice) {
    test::EmulatedNetmd usb;
    usb.root_key = dummy_root_key;
    usb.device_nonce = dummy_device_nonce;
    usb.uuid = {0xC0, 0xC1, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7};
    usb.tracks.push_back({"Old", {}, 0x90, 0});
    NetmdDevice device(usb);
    auto keys = load_download_keys(dummy_keys());
    ASSERT_TRUE(keys);

    std::vector<s16> samples(5000 * 2);
    for (usize i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<s16>(i * 7);
    }
    auto track = make_pcm_track(samples);
    ASSERT_TRUE(track);
    DownloadOptions options;
    options.random = counting_random;
    options.transfer_size = 4096;
    auto receipt = download_track(device, keys.value(), track.value(), "New song", options);
    ASSERT_TRUE(receipt) << receipt.error().message;

    EXPECT_EQ(receipt.value().track, 1);
    EXPECT_EQ(receipt.value().uuid, usb.uuid);
    EXPECT_EQ(receipt.value().content_id, dummy_content_id);
    EXPECT_EQ(usb.downloaded, track.value().data);
    EXPECT_EQ(usb.received_kek, std::vector<u8>(dummy_kek.begin(), dummy_kek.end()));
    ASSERT_EQ(usb.tracks.size(), 2u);
    EXPECT_EQ(usb.tracks[1].title, "New song");
    EXPECT_EQ(usb.committed, std::vector<s32>{1});
    EXPECT_FALSE(usb.in_session);
    EXPECT_EQ(usb.acquired, 0);
    // 24 header bytes and 10 frames of 2048 audio bytes, in transfers of at most 4096 bytes.
    EXPECT_EQ(track.value().frame_count, 10u);
    ASSERT_EQ(usb.bulk_transfers.size(), 6u);
    EXPECT_EQ(usb.bulk_transfers[0], 4096u);
    EXPECT_EQ(usb.bulk_transfers[5], 20480u + 24u - 5u * 4096u);
}

/// A device that refuses the session gives an error, and the session ends.
TEST(NetmdDownload, RefusedSession) {
    test::EmulatedNetmd usb;
    usb.root_key = dummy_root_key;
    NetmdDevice device(usb);
    auto keys = load_download_keys(dummy_keys());
    ASSERT_TRUE(keys);
    auto track = make_atrac3_track(WireFormat::lp2, std::vector<u8>(192 * 4, 3));
    ASSERT_TRUE(track);
    keys.value().main.chain.clear();  // The EKB frame cannot be made.
    DownloadOptions options;
    options.random = counting_random;
    auto receipt = download_track(device, keys.value(), track.value(), "", options);
    ASSERT_FALSE(receipt);
    EXPECT_EQ(receipt.error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(usb.in_session);
    EXPECT_EQ(usb.acquired, 0);
    EXPECT_TRUE(usb.tracks.empty());
}

}  // namespace
}  // namespace dc::minidisc
