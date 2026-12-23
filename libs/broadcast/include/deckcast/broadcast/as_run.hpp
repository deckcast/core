// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// One entry of the as-run log: what a channel played, or did not play, and when.

#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/broadcast/schedule.hpp>

#include <string>
#include <string_view>

namespace dc::broadcast {

using AsRunId = s64;  ///< The key of an as-run entry.

/// What happened to an item. The values are in the database: do not change them.
enum class AsRunState : u8 {
    played = 0,   ///< The item played to its end.
    cut = 1,      ///< A hard start or a person stopped the item before its end.
    skipped = 2,  ///< The item did not play, because it had no time or a person removed it.
    failed = 3,   ///< The program could not play the item.
};

/// Gives the name of a state in English, for logs and reports.
[[nodiscard]] std::string_view name_of(AsRunState state) noexcept;

/// One entry of the log. The texts are a copy, because the library can change later.
struct AsRunEntry {
    AsRunId id{0};                         ///< The key. 0 for a new entry.
    ItemKind kind{ItemKind::song};         ///< The kind of the item.
    AsRunState state{AsRunState::played};  ///< What happened.
    s64 planned_ms{0};                     ///< The planned start, UTC. 0 for an item that was not in the rundown.
    s64 starts_ms{0};                      ///< The real start, UTC. For a skipped item, the time of the decision.
    s64 ends_ms{0};                        ///< The real end, UTC.
    ShowId show{0};                        ///< The show, or 0.
    ShowTimeId show_time{0};               ///< The show time, or 0.
    MediaId media{0};                      ///< The library item, or 0.
    std::string title;                     ///< The title.
    std::string artist;                    ///< The artist.
    std::string album;                     ///< The album.
    std::string source;                    ///< The live source or the graphic template.
    std::string person;                    ///< The person who started or stopped the item. Empty for the automation.
    s64 listeners{-1};                     ///< The number of listeners, or -1 when it is not known.

    friend bool operator==(const AsRunEntry&, const AsRunEntry&) = default;
};

}  // namespace dc::broadcast
