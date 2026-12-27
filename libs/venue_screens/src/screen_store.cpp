// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_screens/screen_store.hpp>

#include <deckcast/db/portable_schema.hpp>
#include <deckcast/db/read_rows.hpp>

#include <span>
#include <utility>
#include <vector>

namespace dc::venue_screens {

namespace {

/// The name of the module in the schema versions and in the change log.
constexpr std::string_view module = "venue_screens";

/// The key of the only row with the settings of the room.
constexpr const char* room_key = "room";

/// Version 1 (see db::PortableStep for the marks): the choices of the screens and the settings of the room.
constexpr std::string_view v1 = R"sql(
{TABLE} venue_screen (
    screen_name {TEXT}(200) NOT NULL PRIMARY KEY,
    show_kind INTEGER NOT NULL,
    layout_name {TEXT}(60) NOT NULL,
    corner_name {TEXT}(60) NOT NULL,
    window_percent INTEGER NOT NULL
){END};

{TABLE} venue_screen_room (
    room_key {TEXT}(60) NOT NULL PRIMARY KEY,
    venue_name {TEXT}(200) DEFAULT '' NOT NULL,
    video_source {TEXT}(1000) DEFAULT '' NOT NULL,
    backup_source {TEXT}(1000) DEFAULT '' NOT NULL
){END};
)sql";

/// A row of the table with the choices.
using Row = std::pair<std::string, ScreenChoice>;

/// Reads a choice. The database can be from a newer version, so each value is checked.
Row read_choice(const db::Statement& s) {
    ScreenChoice choice;
    if (const s64 kind = s.column_int(1); kind >= 0 && kind <= static_cast<s64>(ScreenShow::black)) {
        choice.show = static_cast<ScreenShow>(kind);
    }
    choice.karaoke.layout = client::karaoke_layout_from(s.column_text(2)).value_or(choice.karaoke.layout);
    choice.karaoke.corner = client::zone_anchor_from(s.column_text(3)).value_or(choice.karaoke.corner);
    choice.karaoke.window_width = static_cast<f64>(s.column_int(4)) / 100.0;
    return {s.column_text(0), choice};
}

/// Reads the settings of the room.
RoomSettings read_room(const db::Statement& s) {
    return {s.column_text(0), s.column_text(1), s.column_text(2)};
}

}  // namespace

/// Runs the migrations.
Result<std::unique_ptr<ScreenStore>> ScreenStore::open(std::unique_ptr<db::Connection> connection,
                                                       std::string_view origin) {
    static const db::PortableSchema schema{{1, "choices of the screens", v1, ""}};
    const auto steps = connection ? schema.steps(connection->backend()) : std::span<const db::Migration>{};
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<ScreenStore>(new ScreenStore(std::move(opened).value()));
}

/// Uses the name of the module.
ScreenStore::ScreenStore(Opened opened) noexcept : ChangeTracked(std::move(opened), module) {}

/// Reads all the rows.
Result<ScreenChoices> ScreenStore::choices() {
    auto rows = db::read_rows<Row>(
        *db_, "SELECT screen_name, show_kind, layout_name, corner_name, window_percent FROM venue_screen", "", {},
        read_choice);
    if (!rows) {
        return rows.error();
    }
    return ScreenChoices(rows.value().begin(), rows.value().end());
}

/// Keeps the size of the window in whole percent.
Result<void> ScreenStore::save(const std::string& screen, const ScreenChoice& choice) {
    return replace("DELETE FROM venue_screen WHERE screen_name = ?", screen,
                   "INSERT INTO venue_screen (screen_name, show_kind, layout_name, corner_name, window_percent) "
                   "VALUES (?, ?, ?, ?, ?)",
                   {screen, db::enum_value(choice.show), std::string(client::to_string(choice.karaoke.layout)),
                    std::string(client::to_string(choice.karaoke.corner)),
                    static_cast<s64>(choice.karaoke.window_width * 100.0 + 0.5)},
                   "screen");
}

/// Removes the row.
Result<void> ScreenStore::forget(const std::string& screen) {
    return replace("DELETE FROM venue_screen WHERE screen_name = ?", screen, "", {}, "screen");
}

/// A table with no row gives the default.
Result<RoomSettings> ScreenStore::room() {
    auto rows = db::read_rows<RoomSettings>(
        *db_, "SELECT venue_name, video_source, backup_source FROM venue_screen_room WHERE room_key = ?", "",
        {std::string(room_key)}, read_room);
    if (!rows) {
        return rows.error();
    }
    return rows.value().empty() ? RoomSettings{} : std::move(rows.value().front());
}

/// Replaces the only row.
Result<void> ScreenStore::save_room(const RoomSettings& room) {
    return replace("DELETE FROM venue_screen_room WHERE room_key = ?", room_key,
                   "INSERT INTO venue_screen_room (room_key, venue_name, video_source, backup_source) "
                   "VALUES (?, ?, ?, ?)",
                   {std::string(room_key), room.name, room.video, room.backup}, "room");
}

/// A DELETE and an INSERT work on all the back ends. Each back end has a different "insert or update".
Result<void> ScreenStore::replace(std::string_view remove, const std::string& key, std::string_view insert,
                                  std::initializer_list<db::Value> values, std::string_view entity) {
    auto batch = db::Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto removed = db_->run(remove, {key}); !removed) {
        return removed.error();
    }
    if (!insert.empty()) {
        if (auto added = db_->run(insert, values); !added) {
            return added.error();
        }
    }
    if (auto logged = changed(entity, 0, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

}  // namespace dc::venue_screens
