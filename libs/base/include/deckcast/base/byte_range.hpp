// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The part of a file that an HTTP request asks for. The programs that send files use it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace dc {

/// One range of bytes.
struct ByteRange {
    s64 offset{0};  ///< The first byte.
    s64 length{0};  ///< The number of bytes.

    /// Compares all the fields.
    friend bool operator==(const ByteRange&, const ByteRange&) = default;
};

/// Reads an HTTP `Range` header (RFC 9110, section 14) for a file of `size` bytes. It accepts one
/// range of bytes: "bytes=a-b", "bytes=a-" or "bytes=-n". A last byte after the end is the end. An
/// empty header gives no value: send the whole file. More than one range and a syntax error give
/// invalid_argument: send the whole file (status 200). A first byte at or after the end gives
/// conflict: answer with status 416.
[[nodiscard]] Result<std::optional<ByteRange>> parse_range_header(std::string_view header, s64 size);

/// Gives the value of the `Content-Range` header of a range: "bytes a-b/size".
[[nodiscard]] std::string content_range_value(const ByteRange& range, s64 size);

}  // namespace dc
