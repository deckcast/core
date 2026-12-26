// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The stories and the scripts of a channel in a database.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/script.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <memory>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// The largest text of a story, in bytes.
inline constexpr usize max_story_bytes = 100'000;

/// The stories and the scripts of the channels in one database. For one thread at a time, and not for the audio thread.
///
/// The writes record the entities "story" and "script" with the key of the row.
class ScriptStore final : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<ScriptStore>> open(const db::Config& config,
                                                                   std::string_view origin = {});

    /// Uses a connection that is already open.
    [[nodiscard]] static Result<std::unique_ptr<ScriptStore>> open(std::unique_ptr<db::Connection> connection,
                                                                   std::string_view origin = {});

    /// Adds a story when its key is 0, or changes it, and gives the story with its key and its new revision.
    ///
    /// Two persons can write the same story. A story with a revision that is not the revision in the database gives
    /// ErrorCode::conflict, so that no person loses text.
    [[nodiscard]] Result<Story> save(const Story& story);

    /// Gives a story, or ErrorCode::not_found.
    [[nodiscard]] Result<Story> story(StoryId story);

    /// Gives the stories of a channel that changed at a time or after it, the newest first.
    [[nodiscard]] Result<std::vector<Story>> stories(ChannelId channel, s64 changed_after_ms);

    /// Gives the stories of a script in their order, each one time.
    [[nodiscard]] Result<std::vector<Story>> stories_of(ScriptId script);

    /// Removes a story, also from the scripts.
    [[nodiscard]] Result<void> remove_story(StoryId story);

    /// Adds a script when its key is 0, or changes it, and gives its key.
    [[nodiscard]] Result<ScriptId> save(const Script& script);

    /// Gives the scripts of a channel that start on air in [from_ms, to_ms), in the order of their start.
    [[nodiscard]] Result<std::vector<Script>> scripts(ChannelId channel, s64 from_ms, s64 to_ms);

    /// Removes a script. Its stories stay.
    [[nodiscard]] Result<void> remove_script(ScriptId script);

private:
    /// Takes the open connection and its change log. Use open().
    explicit ScriptStore(Opened opened);

    /// Writes the text of a story in parts that fit in a column.
    [[nodiscard]] Result<void> write_text(StoryId story, std::string_view text);
};

}  // namespace dc::broadcast
