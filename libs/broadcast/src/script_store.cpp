// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/script_store.hpp>

#include "fit_text.hpp"
#include "open_store.hpp"

#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/db/read_rows.hpp>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>

namespace dc::broadcast {

namespace {

using db::Batch;
using db::ChangeType;
using db::column_enum;
using db::enum_value;
using db::read_rows;
using detail::fit;

constexpr usize max_part = 2000;  ///< The size of a part of a text, in bytes.
constexpr const char* story_missing = "The story does not exist.";
constexpr const char* script_missing = "The script does not exist.";

constexpr std::string_view story_columns =
    "SELECT s.id, s.channel_id, s.title, s.writer_name, s.story_state, s.changed_ms, s.revision FROM broadcast_story "
    "s ";
constexpr std::string_view text_columns =
    "SELECT t.story_id, t.part_text FROM broadcast_story_text t JOIN broadcast_story s ON s.id = t.story_id ";
constexpr std::string_view script_columns =
    "SELECT id, channel_id, title, airs_ms, length_ms, words_per_minute FROM broadcast_script ";

/// Finds the stories of one script.
constexpr std::string_view of_script =
    "WHERE s.id IN (SELECT i.story_id FROM broadcast_script_item i WHERE i.script_id = ?) ";

/// Reads a story without its text from a row of story_columns.
Story read_story(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1), s.column_text(2), s.column_text(3), {}, column_enum<StoryState>(s, 4),
            s.column_int(5), s.column_int(6)};
}

/// Reads a script without its stories from a row of script_columns.
Script read_script(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1), s.column_text(2), s.column_int(3), s.column_int(4), s.column_int(5), {}};
}

/// Reads a key and a part of a text.
std::pair<StoryId, std::string> read_part(const db::Statement& s) {
    return {s.column_int(0), s.column_text(1)};
}

/// Reads the keys of a script and of a story.
std::pair<ScriptId, StoryId> read_item(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1)};
}

/// Reads stories with their texts. The condition is the same for the two queries.
Result<std::vector<Story>> read_stories(db::Connection& db, std::string_view where, std::string_view order,
                                        std::initializer_list<db::Value> values) {
    auto stories = read_rows(db, story_columns, std::string(where).append(order), values, read_story);
    if (!stories) {
        return stories;
    }
    const auto parts =
        read_rows(db, text_columns, std::string(where) + "ORDER BY t.story_id, t.part_index", values, read_part);
    if (!parts) {
        return parts.error();
    }
    std::unordered_map<StoryId, std::string*> texts;
    for (Story& story : stories.value()) {
        texts.emplace(story.id, &story.text);
    }
    for (const auto& [story, text] : parts.value()) {
        if (const auto found = texts.find(story); found != texts.end()) {
            *found->second += text;
        }
    }
    return stories;
}

}  // namespace

/// Opens the connection, then the store.
Result<std::unique_ptr<ScriptStore>> ScriptStore::open(const db::Config& config, std::string_view origin) {
    return detail::open_store<ScriptStore>(config, origin);
}

/// Has the same tables as the other stores of the library.
Result<std::unique_ptr<ScriptStore>> ScriptStore::open(std::unique_ptr<db::Connection> connection,
                                                       std::string_view origin) {
    const auto steps = detail::schema_for(connection);
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<ScriptStore>(new ScriptStore(std::move(opened).value()));
}

/// Keeps the connection and the change log.
ScriptStore::ScriptStore(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// The condition of the UPDATE compares the revision.
Result<Story> ScriptStore::save(const Story& story) {
    if (story.title.empty() || story.text.size() > max_story_bytes) {
        return fail(ErrorCode::invalid_argument, "A story needs a title, and a text of at most 100,000 bytes.");
    }
    Story s = story;
    s.title = fit(s.title);
    s.writer = fit(s.writer);
    s.revision = story.revision + 1;
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (s.id == 0) {
        s.revision = 1;
        if (auto known = detail::require_channel(*db_, s.channel); !known) {
            return known.error();
        }
        if (auto ran = db_->run("INSERT INTO broadcast_story (channel_id, title, writer_name, story_state, changed_ms, "
                                "revision) VALUES (?, ?, ?, ?, ?, ?)",
                                {s.channel, s.title, s.writer, enum_value(s.state), s.changed_ms, s.revision});
            !ran) {
            return ran.error();
        }
        s.id = db_->last_insert_id();
        if (auto logged = changed("story", s.id, ChangeType::insert); !logged) {
            return logged.error();
        }
    } else {
        const auto known =
            db::read_row<Story>(*db_, story_columns, "WHERE s.id = ?", {s.id}, read_story, story_missing);
        if (!known) {
            return known.error();
        }
        s.channel = known.value().channel;
        auto ran = logged_one(
            "UPDATE broadcast_story SET title = ?, writer_name = ?, story_state = ?, changed_ms = ?, "
            "revision = ? WHERE id = ? AND revision = ?",
            {s.title, s.writer, enum_value(s.state), s.changed_ms, s.revision, s.id, story.revision}, story_missing,
            "story", s.id, ChangeType::update);
        if (!ran) {
            return ran.error().code == ErrorCode::not_found
                       ? fail(ErrorCode::conflict, "A different person changed the story. Read it again.")
                       : ran.error();
        }
    }
    if (auto written = write_text(s.id, s.text); !written) {
        return written.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return s;
}

/// Replaces all the parts.
Result<void> ScriptStore::write_text(StoryId story, std::string_view text) {
    if (auto ran = db_->run("DELETE FROM broadcast_story_text WHERE story_id = ?", {story}); !ran) {
        return ran.error();
    }
    for (s64 index = 0; !text.empty(); ++index) {
        std::string part = fit(text, max_part);
        if (part.empty()) {
            part = text.substr(0, max_part);  // Not UTF-8.
        }
        text.remove_prefix(part.size());
        if (auto ran = db_->run("INSERT INTO broadcast_story_text (story_id, part_index, part_text) VALUES (?, ?, ?)",
                                {story, index, std::move(part)});
            !ran) {
            return ran.error();
        }
    }
    return {};
}

/// Reads a list with one story.
Result<Story> ScriptStore::story(StoryId story) {
    auto found = read_stories(*db_, "WHERE s.id = ? ", "", {story});
    if (!found) {
        return found.error();
    }
    if (found.value().empty()) {
        return fail(ErrorCode::not_found, story_missing);
    }
    return std::move(found.value().front());
}

/// Uses the index with the time.
Result<std::vector<Story>> ScriptStore::stories(ChannelId channel, s64 changed_after_ms) {
    return read_stories(*db_, "WHERE s.channel_id = ? AND s.changed_ms >= ? ", "ORDER BY s.changed_ms DESC, s.id DESC",
                        {channel, changed_after_ms});
}

/// The database gives the stories by their key, so this function puts them in the order of the script.
Result<std::vector<Story>> ScriptStore::stories_of(ScriptId script) {
    auto stories = read_stories(*db_, of_script, "ORDER BY s.id", {script});
    if (!stories) {
        return stories;
    }
    const auto items = read_rows(*db_, "SELECT script_id, story_id FROM broadcast_script_item ",
                                 "WHERE script_id = ? ORDER BY item_index", {script}, read_item);
    if (!items) {
        return items.error();
    }
    std::unordered_map<StoryId, usize> places;
    for (const auto& item : items.value()) {
        places.emplace(item.second, places.size());
    }
    std::sort(stories.value().begin(), stories.value().end(),
              [&places](const Story& a, const Story& b) { return places[a.id] < places[b.id]; });
    return stories;
}

/// The scripts have no foreign key to the stories, because each table has one parent.
Result<void> ScriptStore::remove_story(StoryId story) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    const auto items = read_rows(*db_, "SELECT DISTINCT script_id, story_id FROM broadcast_script_item ",
                                 "WHERE story_id = ?", {story}, read_item);
    if (!items) {
        return items.error();
    }
    for (const auto& item : items.value()) {
        if (auto logged = changed("script", item.first, ChangeType::update); !logged) {
            return logged;
        }
    }
    if (auto ran = db_->run("DELETE FROM broadcast_script_item WHERE story_id = ?", {story}); !ran) {
        return ran.error();
    }
    if (auto ran = logged_one("DELETE FROM broadcast_story WHERE id = ?", {story}, story_missing, "story", story,
                              ChangeType::remove);
        !ran) {
        return ran;
    }
    return batch.value().commit();
}

/// Writes the list of the stories again after each change.
Result<ScriptId> ScriptStore::save(const Script& script) {
    if (script.title.empty() || script.length_ms < 0 || script.words_per_minute <= 0) {
        return fail(ErrorCode::invalid_argument, "A script needs a title, a length and a speed that are correct.");
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    ScriptId id = script.id;
    if (id == 0) {
        if (auto known = detail::require_channel(*db_, script.channel); !known) {
            return known.error();
        }
        if (auto ran = db_->run(
                "INSERT INTO broadcast_script (channel_id, title, airs_ms, length_ms, words_per_minute) "
                "VALUES (?, ?, ?, ?, ?)",
                {script.channel, fit(script.title), script.airs_ms, script.length_ms, script.words_per_minute});
            !ran) {
            return ran.error();
        }
        id = db_->last_insert_id();
        if (auto logged = changed("script", id, ChangeType::insert); !logged) {
            return logged.error();
        }
    } else {
        if (auto ran = logged_one(
                "UPDATE broadcast_script SET title = ?, airs_ms = ?, length_ms = ?, words_per_minute = ? WHERE id = ?",
                {fit(script.title), script.airs_ms, script.length_ms, script.words_per_minute, id}, script_missing,
                "script", id, ChangeType::update);
            !ran) {
            return ran.error();
        }
        if (auto ran = db_->run("DELETE FROM broadcast_script_item WHERE script_id = ?", {id}); !ran) {
            return ran.error();
        }
    }
    s64 index = 0;
    for (const StoryId story : script.stories) {
        if (auto ran = db_->run("INSERT INTO broadcast_script_item (script_id, item_index, story_id) VALUES (?, ?, ?)",
                                {id, index++, story});
            !ran) {
            return ran.error();
        }
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// Reads the stories of all the scripts with one query.
Result<std::vector<Script>> ScriptStore::scripts(ChannelId channel, s64 from_ms, s64 to_ms) {
    auto out =
        read_rows(*db_, script_columns, "WHERE channel_id = ? AND airs_ms >= ? AND airs_ms < ? ORDER BY airs_ms, id",
                  {channel, from_ms, to_ms}, read_script);
    if (!out) {
        return out;
    }
    const auto items = read_rows(*db_,
                                 "SELECT i.script_id, i.story_id FROM broadcast_script_item i "
                                 "JOIN broadcast_script s ON s.id = i.script_id ",
                                 "WHERE s.channel_id = ? AND s.airs_ms >= ? AND s.airs_ms < ? "
                                 "ORDER BY i.script_id, i.item_index",
                                 {channel, from_ms, to_ms}, read_item);
    if (!items) {
        return items.error();
    }
    std::unordered_map<ScriptId, Script*> index;
    for (Script& script : out.value()) {
        index.emplace(script.id, &script);
    }
    for (const auto& [script, story] : items.value()) {
        if (const auto found = index.find(script); found != index.end()) {
            found->second->stories.push_back(story);
        }
    }
    return out;
}

/// The foreign key removes the list of the stories.
Result<void> ScriptStore::remove_script(ScriptId script) {
    return logged_one("DELETE FROM broadcast_script WHERE id = ?", {script}, script_missing, "script", script,
                      ChangeType::remove);
}

}  // namespace dc::broadcast
