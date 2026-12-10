// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "frame.hpp"

namespace {

using namespace dc::obs::detail;

/// Reads all the frames from bytes, fed in one part.
std::vector<Frame> read_all(const std::vector<std::uint8_t>& bytes) {
    FrameReader reader;
    reader.feed(bytes);
    std::vector<Frame> out;
    while (true) {
        auto frame = reader.next();
        EXPECT_TRUE(frame.ok());
        if (!frame.ok() || !frame.value()) {
            return out;
        }
        out.push_back(std::move(*frame.value()));
    }
}

/// The accept key of the example in RFC 6455, section 1.3.
TEST(WebSocketFrame, AcceptKeyOfRfc6455) {
    EXPECT_EQ(accept_key("dGhlIHNhbXBsZSBub25jZQ=="), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

/// A short unmasked text frame has the bytes of RFC 6455, section 5.7.
TEST(WebSocketFrame, ShortTextOfRfc6455) {
    EXPECT_EQ(encode_text("Hello", std::nullopt),
              (std::vector<std::uint8_t>{0x81, 0x05, 0x48, 0x65, 0x6c, 0x6c, 0x6f}));
    const std::array<std::uint8_t, 4> mask{0x37, 0xfa, 0x21, 0x3d};
    EXPECT_EQ(encode_text("Hello", mask),
              (std::vector<std::uint8_t>{0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58}));
}

/// Each length form encodes and reads back, with and without a mask.
TEST(WebSocketFrame, LengthsRoundTrip) {
    const std::array<std::uint8_t, 4> mask{1, 2, 3, 4};
    for (const std::size_t size :
         {std::size_t{0}, std::size_t{125}, std::size_t{126}, std::size_t{65535}, std::size_t{65536}}) {
        std::vector<std::uint8_t> payload(size);
        for (std::size_t i = 0; i < size; ++i) {
            payload[i] = static_cast<std::uint8_t>(i * 7);
        }
        for (const bool masked : {false, true}) {
            const auto bytes = encode_frame(Opcode::binary, payload, true,
                                            masked ? std::optional<std::array<std::uint8_t, 4>>(mask) : std::nullopt);
            const auto frames = read_all(bytes);
            ASSERT_EQ(frames.size(), 1u) << size;
            EXPECT_EQ(frames[0].opcode, Opcode::binary);
            EXPECT_EQ(frames[0].payload, payload) << size;
        }
    }
}

/// Bytes fed one at a time give the frames when they are complete.
TEST(WebSocketFrame, ReadsBytesOneAtATime) {
    auto bytes = encode_text("first", std::nullopt);
    const auto second = encode_frame(Opcode::ping, std::vector<std::uint8_t>{9}, true, std::nullopt);
    bytes.insert(bytes.end(), second.begin(), second.end());
    FrameReader reader;
    std::vector<Frame> frames;
    for (const std::uint8_t byte : bytes) {
        reader.feed(std::vector<std::uint8_t>{byte});
        auto frame = reader.next();
        ASSERT_TRUE(frame.ok());
        if (frame.value()) {
            frames.push_back(std::move(*frame.value()));
        }
    }
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(std::string(frames[0].payload.begin(), frames[0].payload.end()), "first");
    EXPECT_EQ(frames[1].opcode, Opcode::ping);
}

/// A frame that breaks the protocol gives a parse error.
TEST(WebSocketFrame, RefusesBadFrames) {
    FrameReader reserved;
    reserved.feed(std::vector<std::uint8_t>{0xC1, 0x00});
    EXPECT_FALSE(reserved.next().ok());

    FrameReader opcode;
    opcode.feed(std::vector<std::uint8_t>{0x83, 0x00});
    EXPECT_FALSE(opcode.next().ok());

    FrameReader long_ping;
    long_ping.feed(encode_frame(Opcode::ping, std::vector<std::uint8_t>(126), true, std::nullopt));
    EXPECT_FALSE(long_ping.next().ok());

    FrameReader small(10);
    small.feed(encode_text("eleven char", std::nullopt));
    EXPECT_FALSE(small.next().ok());
}

/// The close payload has the code in big-endian and the reason.
TEST(WebSocketFrame, ClosePayload) {
    EXPECT_EQ(close_payload(4009, "x"), (std::vector<std::uint8_t>{0x0F, 0xA9, 'x'}));
}

}  // namespace
