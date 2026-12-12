// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small reader for the XML answers of the S3 API, and the times of the S3 API. Internal to dc_object.

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::object::detail {

/// Gives the content of each element with a name, in order. An element with the same name inside
/// another one is not supported; the S3 answers do not have it.
[[nodiscard]] std::vector<std::string_view> xml_elements(std::string_view xml, std::string_view name);

/// Gives the text of the first element with a name, with the entities decoded, or an empty string.
[[nodiscard]] std::string xml_text(std::string_view xml, std::string_view name);

/// Decodes the five named entities and the numeric character references of XML text.
[[nodiscard]] std::string xml_unescape(std::string_view text);

/// Encodes text for XML: &, <, >, " and ' become entities.
[[nodiscard]] std::string xml_escape(std::string_view text);

/// Reads a time in the ISO 8601 form of the S3 API, for example "2009-10-12T17:50:30.000Z", as
/// milliseconds since 1970 (UTC).
[[nodiscard]] std::optional<s64> parse_iso_time(std::string_view text);

/// Reads an HTTP date (RFC 9110), for example "Wed, 12 Oct 2009 17:50:00 GMT", as milliseconds since
/// 1970 (UTC).
[[nodiscard]] std::optional<s64> parse_http_date(std::string_view text);

}  // namespace dc::object::detail
