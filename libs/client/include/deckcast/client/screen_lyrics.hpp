// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes the lyrics of a screen from an LRC text. The programs use it before they send the lyrics, and the player uses
/// it for a file on the screen.

#include <deckcast/client/screen_message.hpp>

#include <string_view>

namespace dc::client {

/// Reads lyrics in LRC format. Lines with word times light each word at its time. In other lines the words get equal
/// times. A line with no text ends the line before it. A text with no timed lines gives no lines.
[[nodiscard]] LyricsContent lyrics_from_lrc(std::string_view lrc);

}  // namespace dc::client
