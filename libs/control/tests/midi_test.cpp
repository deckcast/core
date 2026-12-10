// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/midi.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace {

using dc::control::MessageType;
using dc::control::MidiMessage;
using dc::control::MidiParser;

/// Reads bytes with a parser and gives the messages.
std::vector<MidiMessage> parse(MidiParser& parser, const std::vector<std::uint8_t>& bytes) {
    std::vector<MidiMessage> out;
    parser.feed(bytes, [&out](const MidiMessage& m) { out.push_back(m); });
    return out;
}

/// The parser reads channel messages with one and two data bytes.
TEST(Midi, ChannelMessages) {
    MidiParser parser;
    const auto out =
        parse(parser, {0x91, 60, 100, 0x82, 61, 0, 0xB3, 7, 99, 0xC4, 5, 0xD5, 33, 0xE6, 0x00, 0x40, 0xA7, 1, 2});
    ASSERT_EQ(out.size(), 7U);
    EXPECT_EQ(out[0], dc::control::note_on(1, 60, 100));
    EXPECT_EQ(out[1], dc::control::note_off(2, 61, 0));
    EXPECT_EQ(out[2], dc::control::control_change(3, 7, 99));
    EXPECT_EQ(out[3].type, MessageType::program_change);
    EXPECT_EQ(out[3].data1, 5);
    EXPECT_EQ(out[4].type, MessageType::channel_pressure);
    EXPECT_EQ(out[4].channel, 5);
    EXPECT_EQ(out[5].type, MessageType::pitch_bend);
    EXPECT_EQ(out[5].value14(), 8192);
    EXPECT_EQ(out[6].type, MessageType::poly_pressure);
    EXPECT_EQ(parser.dropped(), 0U);
}

/// Running status repeats the last channel status. Real-time bytes between the data bytes do not
/// change it.
TEST(Midi, RunningStatusAndRealTime) {
    MidiParser parser;
    const auto out = parse(parser, {0xB0, 1, 10, 2, 0xF8, 20, 3, 30, 0xC0, 4, 5});
    ASSERT_EQ(out.size(), 6U);
    EXPECT_EQ(out[0], dc::control::control_change(0, 1, 10));
    EXPECT_EQ(out[1].type, MessageType::clock);
    EXPECT_EQ(out[2], dc::control::control_change(0, 2, 20));
    EXPECT_EQ(out[3], dc::control::control_change(0, 3, 30));
    EXPECT_EQ(out[4].data1, 4);
    EXPECT_EQ(out[5].data1, 5);
}

/// A data byte with no status is dropped. A system common message ends the running status.
TEST(Midi, DroppedBytesAndSystemCommon) {
    MidiParser parser;
    auto out = parse(parser, {5, 6, 0x90, 1, 2, 0xF2, 0x10, 0x01, 3});
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[1].type, MessageType::song_position);
    EXPECT_EQ(out[1].value14(), 0x90);
    EXPECT_EQ(parser.dropped(), 3U);
    out = parse(parser, {0xF1, 0x23, 0xF3, 4, 0xF6});
    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(out[0].type, MessageType::time_code);
    EXPECT_EQ(out[0].data1, 0x23);
    EXPECT_EQ(out[1].type, MessageType::song_select);
    EXPECT_EQ(out[2].type, MessageType::tune_request);
}

/// System exclusive data comes complete, also with a clock byte in it. Long data is dropped, and a
/// status byte ends data that has no F7.
TEST(Midi, SystemExclusive) {
    MidiParser parser(4);
    std::vector<std::vector<std::uint8_t>> data;
    const std::vector<std::uint8_t> bytes = {0xF0, 0x7E, 0xF8, 0x01, 0xF7, 0xF0, 1, 2, 3,
                                             4,    5,    0xF7, 0xF0, 1,    0x90, 1, 2, 0xF7};
    std::vector<MessageType> types;
    parser.feed(bytes, [&](const MidiMessage& m) {
        types.push_back(m.type);
        if (m.type == MessageType::system_exclusive) {
            data.emplace_back(parser.sysex().begin(), parser.sysex().end());
        }
    });
    ASSERT_EQ(types.size(), 3U);
    EXPECT_EQ(types[0], MessageType::clock);
    EXPECT_EQ(types[1], MessageType::system_exclusive);
    EXPECT_EQ(types[2], MessageType::note_on);
    ASSERT_EQ(data.size(), 1U);
    EXPECT_EQ(data[0], (std::vector<std::uint8_t>{0x7E, 0x01}));
    EXPECT_EQ(parser.dropped(), 3U);  // One byte over the limit, the 1 before 90, and the last F7.
}

/// The encoder gives the bytes that the parser reads back.
TEST(Midi, EncodeRoundTrip) {
    const std::vector<MidiMessage> messages = {
        dc::control::note_on(15, 127, 1),        dc::control::note_off(0, 0),
        dc::control::control_change(9, 64, 127), dc::control::pitch_bend(3, 16383),
        {MessageType::program_change, 2, 7, 0},  {MessageType::channel_pressure, 4, 9, 0},
        {MessageType::song_position, 0, 5, 6},   {MessageType::time_code, 0, 0x71, 0},
        {MessageType::clock, 0, 0, 0},           {MessageType::stop, 0, 0, 0},
    };
    std::vector<std::uint8_t> bytes;
    for (const auto& m : messages) {
        const auto e = dc::control::encode(m);
        bytes.insert(bytes.end(), e.view().begin(), e.view().end());
    }
    MidiParser parser;
    EXPECT_EQ(parse(parser, bytes), messages);
    EXPECT_EQ(dc::control::encode({MessageType::system_exclusive, 0, 0, 0}).size, 0U);
    const std::vector<std::uint8_t> payload = {0x41, 0x90};
    EXPECT_EQ(dc::control::encode_sysex(payload), (std::vector<std::uint8_t>{0xF0, 0x41, 0x10, 0xF7}));
    EXPECT_STREQ(dc::control::to_string(MessageType::continue_), "continue");
}

}  // namespace
