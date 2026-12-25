// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The names and the sentences of the screens of a station.

#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/as_run.hpp>
#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast_ui/channel_clock.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast_ui {

/// Gives a text with a capital first letter, for example "Voice track".
[[nodiscard]] std::string capitalized(std::string_view text);

/// Gives the name of a kind for people, for example "Voice track".
[[nodiscard]] std::string kind_name(broadcast::ItemKind kind);

/// Gives the name of a start mode: "Hard" or "Soft".
[[nodiscard]] const char* name_of(broadcast::StartMode mode) noexcept;

/// Gives the name of a kind of slot, for example "Song".
[[nodiscard]] const char* name_of(broadcast::SlotKind kind) noexcept;

/// Gives the title and the artist. An item without a title gives its source.
[[nodiscard]] std::string title_text(const std::string& title, const std::string& artist, const std::string& source);

/// Gives the title of an item of a rundown, of an entry of a log or of an item of a library. An item without a name
/// gives the name of its kind.
template <class Item>
[[nodiscard]] std::string title_of(const Item& item) {
    std::string source;
    if constexpr (requires { item.source; }) {
        source = item.source;
    }
    std::string text = title_text(item.title, item.artist, source);
    return text.empty() ? kind_name(item.kind) : text;
}

/// Gives a number with its noun, for example "1 item" or "12 items".
[[nodiscard]] std::string count_text(usize count, std::string_view noun);

/// Gives one sentence for a problem of a rundown.
[[nodiscard]] std::string problem_text(const broadcast::RundownProblem& problem, const ChannelClock& clock);

/// Gives one sentence for the first problem and the number of the others. No problem gives an empty text.
[[nodiscard]] std::string problems_text(const std::vector<broadcast::RundownProblem>& problems,
                                        const ChannelClock& clock);

}  // namespace dc::broadcast_ui
