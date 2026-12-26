// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_range.hpp>
#include <deckcast/base/text.hpp>

#include <algorithm>
#include <charconv>

namespace dc {

namespace {

/// Reads a whole text as a number that is not negative. Other text gives no value.
std::optional<s64> read_number(std::string_view text) noexcept {
    if (text.empty()) {
        return std::nullopt;
    }
    s64 value = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || value < 0) {
        return std::nullopt;
    }
    return value;
}

}  // namespace

/// Reads "bytes=" and one range; refuses lists and bad syntax.
Result<std::optional<ByteRange>> parse_range_header(std::string_view header, s64 size) {
    header = text::trim(header);
    if (header.empty()) {
        return std::optional<ByteRange>{};
    }
    constexpr std::string_view unit = "bytes=";
    if (header.size() < unit.size() || text::ascii_lower(header.substr(0, unit.size())) != unit) {
        return Error{ErrorCode::invalid_argument, "The range unit is not bytes."};
    }
    const std::string_view spec = text::trim(header.substr(unit.size()));
    if (spec.find(',') != std::string_view::npos) {
        return Error{ErrorCode::invalid_argument, "More than one range is not supported."};
    }
    const auto dash = spec.find('-');
    if (dash == std::string_view::npos) {
        return Error{ErrorCode::invalid_argument, "The range has no \"-\"."};
    }
    const std::string_view first_text = text::trim(spec.substr(0, dash));
    const std::string_view last_text = text::trim(spec.substr(dash + 1));
    if (first_text.empty()) {
        // A suffix: the last n bytes.
        const auto n = read_number(last_text);
        if (!n) {
            return Error{ErrorCode::invalid_argument, "The suffix range is not a number."};
        }
        if (*n == 0 || size == 0) {
            return Error{ErrorCode::conflict, "The range is not satisfiable."};
        }
        const s64 length = std::min(*n, size);
        return std::optional<ByteRange>{ByteRange{size - length, length}};
    }
    const auto first = read_number(first_text);
    if (!first) {
        return Error{ErrorCode::invalid_argument, "The first byte of the range is not a number."};
    }
    s64 last = size - 1;
    if (!last_text.empty()) {
        const auto value = read_number(last_text);
        if (!value || *value < *first) {
            return Error{ErrorCode::invalid_argument, "The last byte of the range is not valid."};
        }
        last = std::min(*value, size - 1);
    }
    if (*first >= size) {
        return Error{ErrorCode::conflict, "The range is not satisfiable."};
    }
    return std::optional<ByteRange>{ByteRange{*first, last - *first + 1}};
}

/// Writes "bytes <first>-<last>/<size>".
std::string content_range_value(const ByteRange& range, s64 size) {
    return "bytes " + std::to_string(range.offset) + "-" + std::to_string(range.offset + range.length - 1) + "/" +
           std::to_string(size);
}

}  // namespace dc
