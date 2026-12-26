// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_range.hpp>

#include <gtest/gtest.h>

#include <optional>
#include <string_view>

namespace dc {
namespace {

/// Gives the range of a header for a file of 1000 bytes, or fails the test.
std::optional<ByteRange> range_of(std::string_view header) {
    auto parsed = parse_range_header(header, 1000);
    EXPECT_TRUE(parsed.ok()) << header;
    return parsed.ok() ? parsed.value() : std::nullopt;
}

/// Gives the error code of a header for a file of 1000 bytes.
ErrorCode error_of(std::string_view header, s64 size = 1000) {
    auto parsed = parse_range_header(header, size);
    EXPECT_FALSE(parsed.ok()) << header;
    return parsed.ok() ? ErrorCode::internal : parsed.error().code;
}

/// Reads the forms of one range, and refuses lists, bad syntax and ranges after the end.
TEST(ByteRanges, RangeHeader) {
    EXPECT_FALSE(range_of(""));
    EXPECT_EQ(range_of("bytes=0-99"), (ByteRange{0, 100}));
    EXPECT_EQ(range_of(" Bytes=500- "), (ByteRange{500, 500}));
    EXPECT_EQ(range_of("bytes=-100"), (ByteRange{900, 100}));
    EXPECT_EQ(range_of("bytes=-5000"), (ByteRange{0, 1000}));
    EXPECT_EQ(range_of("bytes=990-5000"), (ByteRange{990, 10}));
    EXPECT_EQ(range_of("bytes=999-999"), (ByteRange{999, 1}));
    EXPECT_EQ(error_of("bytes=0-1,5-6"), ErrorCode::invalid_argument);
    EXPECT_EQ(error_of("items=0-1"), ErrorCode::invalid_argument);
    EXPECT_EQ(error_of("bytes=5"), ErrorCode::invalid_argument);
    EXPECT_EQ(error_of("bytes=9-5"), ErrorCode::invalid_argument);
    EXPECT_EQ(error_of("bytes=a-5"), ErrorCode::invalid_argument);
    EXPECT_EQ(error_of("bytes=--5"), ErrorCode::invalid_argument);
    EXPECT_EQ(error_of("bytes=1000-"), ErrorCode::conflict);
    EXPECT_EQ(error_of("bytes=-0"), ErrorCode::conflict);
    EXPECT_EQ(error_of("bytes=0-", 0), ErrorCode::conflict);
    EXPECT_EQ(content_range_value(ByteRange{0, 100}, 1000), "bytes 0-99/1000");
    EXPECT_EQ(content_range_value(ByteRange{999, 1}, 1000), "bytes 999-999/1000");
}

}  // namespace
}  // namespace dc
