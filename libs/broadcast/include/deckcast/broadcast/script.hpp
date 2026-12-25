// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The stories and the scripts of a newsroom, and the time that a presenter needs to read them. These parts have no
/// database and no clock.

#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

using StoryId = s64;   ///< The key of a story.
using ScriptId = s64;  ///< The key of a script.

/// The state of a story. The values are in the database: do not change them.
enum class StoryState : u8 {
    draft = 0,     ///< A person writes it.
    ready = 1,     ///< It waits for an editor.
    approved = 2,  ///< It can go on air.
};

/// The usual speed of a presenter, in words for each minute.
inline constexpr s64 usual_words_per_minute = 180;

/// A text for a presenter. A part in square brackets is a note that the presenter does not read, for example
/// "[smile]". A note that ends with a time adds this time, for example "[Clip of the mayor 0:35]".
struct Story {
    StoryId id{0};                        ///< The key. 0 for a new story.
    ChannelId channel{0};                 ///< The channel. It does not change.
    std::string title;                    ///< The title, for the newsroom.
    std::string writer;                   ///< The person who wrote it.
    std::string text;                     ///< The text. At most 100,000 bytes.
    StoryState state{StoryState::draft};  ///< The state.
    s64 changed_ms{0};                    ///< The time of the last change, UTC.
    s64 revision{0};                      ///< The number of the change. The store sets it.

    friend bool operator==(const Story&, const Story&) = default;
};

/// The list of the stories of one program, for example the news at 18:00.
struct Script {
    ScriptId id{0};                                ///< The key. 0 for a new script.
    ChannelId channel{0};                          ///< The channel. It does not change.
    std::string title;                             ///< The title.
    s64 airs_ms{0};                                ///< The start on air, UTC.
    s64 length_ms{0};                              ///< The time that the program has, or 0.
    s64 words_per_minute{usual_words_per_minute};  ///< The speed of the presenter.
    std::vector<StoryId> stories;                  ///< The stories in their order.

    friend bool operator==(const Script&, const Script&) = default;
};

/// What a presenter must read.
struct ReadingSize {
    s64 words{0};       ///< The words. Two digits count as one word, and so do two characters of Chinese or Japanese.
    s64 inserts_ms{0};  ///< The sum of the times in the notes.
};

/// Counts the words and the times of a text.
[[nodiscard]] ReadingSize reading_size(std::string_view text) noexcept;

/// Gives the time to read a text, with the times in its notes. A speed of 0 or less uses the usual speed.
[[nodiscard]] s64 read_time_ms(std::string_view text, s64 words_per_minute = usual_words_per_minute) noexcept;

/// The times of a script.
struct ScriptTimes {
    std::vector<s64> offsets_ms;  ///< The start of each story after the start of the script.
    s64 total_ms{0};              ///< The time for all the stories.
    s64 over_ms{0};               ///< How much the script is too long. Negative when there is time left. 0 without a
                                  ///< length.
    usize not_approved{0};        ///< The stories that no editor approved, or that do not exist.
};

/// Finds the times of a script.
/// @param script   The script.
/// @param stories  Its stories, in any order. A story that is not in the list has no time.
[[nodiscard]] ScriptTimes script_times(const Script& script, std::span<const Story> stories);

}  // namespace dc::broadcast
