// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The now-playing metadata that a DeckCast NDI source sends, as one XML element.

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dc::ndi {

/// The track that plays now.
struct NowPlaying {
    std::string title;        ///< The track title.
    std::string artist;       ///< The artist.
    std::string album;        ///< The album. It can be empty.
    s64 duration_ms{0};       ///< The track length in milliseconds. 0 means unknown.
    s64 position_ms{0};       ///< The play position in milliseconds.
    std::string artwork_url;  ///< A URL of the cover image. It can be empty.
};

/// Gives the XML element of the now-playing metadata, for example
/// <deckcast_now_playing title="..." artist="..." album="..." duration_ms="..." position_ms="..."/>.
[[nodiscard]] std::string now_playing_xml(const NowPlaying& track);

/// Reads the now-playing metadata from a metadata text. Gives nothing when the text has no
/// deckcast_now_playing element.
[[nodiscard]] std::optional<NowPlaying> parse_now_playing(std::string_view xml);

/// Replaces the characters & < > " and ' with XML entities.
[[nodiscard]] std::string escape_xml(std::string_view text);

}  // namespace dc::ndi
