// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "schema.hpp"

#include <deckcast/db/portable_schema.hpp>

#include <string_view>

namespace dc::venue::detail {

namespace {

// The blocks of a handover have no foreign key, because SQL Server refuses two cascade paths to one table. The store
// removes the handovers of a block first. No column name is a reserved word of a back end.

/// Version 1 (see db::PortableStep for the marks): the nights, their blocks, their moments and their handovers.
constexpr std::string_view v1 = R"sql(
{TABLE} venue_night (
    id {ID},
    title {TEXT}(200) DEFAULT '' NOT NULL,
    venue_name {TEXT}(200) DEFAULT '' NOT NULL,
    starts_ms BIGINT NOT NULL,
    ends_ms BIGINT NOT NULL
){END};

{TABLE} venue_block (
    id {ID},
    night_id BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    app_name {TEXT}(100) DEFAULT '' NOT NULL,
    title {TEXT}(200) DEFAULT '' NOT NULL,
    person {TEXT}(200) DEFAULT '' NOT NULL,
    starts_ms BIGINT NOT NULL,
    ends_ms BIGINT NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

{TABLE} venue_moment (
    id {ID},
    night_id BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    app_name {TEXT}(100) DEFAULT '' NOT NULL,
    title {TEXT}(200) DEFAULT '' NOT NULL,
    at_ms BIGINT NOT NULL,
    state INTEGER DEFAULT 0 NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

{TABLE} venue_handover (
    id {ID},
    night_id BIGINT NOT NULL,
    from_block_id BIGINT NOT NULL,
    to_block_id BIGINT NOT NULL,
    start_mode INTEGER NOT NULL,
    fade_ms BIGINT NOT NULL,
    first_item {TEXT}(200) DEFAULT '' NOT NULL,
    state INTEGER DEFAULT 0 NOT NULL,
    changed_ms BIGINT NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};
)sql";

/// The indexes of version 1. MySQL and Firebird make an index for each foreign key.
constexpr std::string_view v1_indexes = R"sql(
CREATE INDEX venue_block_night ON venue_block (night_id);
CREATE INDEX venue_moment_night ON venue_moment (night_id);
CREATE INDEX venue_handover_night ON venue_handover (night_id);
)sql";

// Version 2 has no foreign key from a song to its singer, for the same reason. The store removes the songs first.

/// Version 2: the singers, their songs and the settings of their turns.
constexpr std::string_view v2 = R"sql(
{TABLE} venue_singer (
    id {ID},
    night_id BIGINT NOT NULL,
    singer_name {TEXT}(200) NOT NULL,
    host_note {TEXT}(200) DEFAULT '' NOT NULL,
    list_place BIGINT NOT NULL,
    is_held INTEGER DEFAULT 0 NOT NULL,
    turns_sung BIGINT DEFAULT 0 NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

{TABLE} venue_song (
    id {ID},
    night_id BIGINT NOT NULL,
    singer_id BIGINT NOT NULL,
    track_id BIGINT DEFAULT 0 NOT NULL,
    title {TEXT}(200) NOT NULL,
    artist {TEXT}(200) DEFAULT '' NOT NULL,
    key_shift INTEGER DEFAULT 0 NOT NULL,
    length_ms BIGINT DEFAULT 0 NOT NULL,
    list_place BIGINT NOT NULL,
    state INTEGER DEFAULT 0 NOT NULL,
    app_name {TEXT}(100) DEFAULT '' NOT NULL,
    queued_ms BIGINT DEFAULT 0 NOT NULL,
    started_ms BIGINT DEFAULT 0 NOT NULL,
    ended_ms BIGINT DEFAULT 0 NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

{TABLE} venue_turns (
    night_id BIGINT NOT NULL PRIMARY KEY,
    rule_kind INTEGER NOT NULL,
    next_singer_id BIGINT NOT NULL,
    tracks_between BIGINT NOT NULL,
    track_ms BIGINT NOT NULL,
    change_ms BIGINT NOT NULL,
    stop_ms BIGINT NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};
)sql";

/// The indexes of version 2.
constexpr std::string_view v2_indexes = R"sql(
CREATE INDEX venue_singer_night ON venue_singer (night_id);
CREATE INDEX venue_song_night ON venue_song (night_id);
)sql";

// Version 3 has no foreign key from a night of a series to its night, because the row stays when a person removes the
// night. Without the row, the series would plan the night again.

/// Version 3: the series and their nights that are made (night_id) or skipped (night_id is 0).
constexpr std::string_view v3 = R"sql(
{TABLE} venue_series (
    id {ID},
    night_id BIGINT NOT NULL,
    zone_name {TEXT}(100) NOT NULL,
    rule_text {TEXT}(500) NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

{TABLE} venue_series_night (
    series_id BIGINT NOT NULL,
    night_day BIGINT NOT NULL,
    night_id BIGINT NOT NULL,
    PRIMARY KEY (series_id, night_day),
    FOREIGN KEY (series_id) REFERENCES venue_series (id) ON DELETE CASCADE
){END};
)sql";

/// The indexes of version 3.
constexpr std::string_view v3_indexes = R"sql(
CREATE INDEX venue_series_model ON venue_series (night_id);
CREATE INDEX venue_series_made ON venue_series_night (night_id);
)sql";

// Version 4 has no foreign key from a message to its phone, because SQL Server refuses two cascade paths to one table.
// The store removes the messages first.

/// Version 4: the phones of the guests and their messages to the screens.
constexpr std::string_view v4 = R"sql(
{TABLE} venue_phone (
    id {ID},
    night_id BIGINT NOT NULL,
    phone_key {TEXT}(100) NOT NULL,
    guest_name {TEXT}(200) DEFAULT '' NOT NULL,
    singer_id BIGINT DEFAULT 0 NOT NULL,
    is_blocked INTEGER DEFAULT 0 NOT NULL,
    UNIQUE (night_id, phone_key),
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

{TABLE} venue_message (
    id {ID},
    night_id BIGINT NOT NULL,
    phone_id BIGINT NOT NULL,
    guest_name {TEXT}(200) DEFAULT '' NOT NULL,
    message_text {TEXT}(200) NOT NULL,
    at_ms BIGINT NOT NULL,
    state INTEGER NOT NULL,
    problem INTEGER NOT NULL,
    changed_ms BIGINT NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

CREATE INDEX venue_message_state ON venue_message (night_id, state);
CREATE INDEX venue_message_phone ON venue_message (phone_id, at_ms);
)sql";

// Version 5 has a foreign key only to the night, as version 2. The store removes the questions and the answers of a
// round first.

/// Version 5: the rounds, the questions and the answers of the quiz.
constexpr std::string_view v5 = R"sql(
{TABLE} venue_quiz_round (
    id {ID},
    night_id BIGINT NOT NULL,
    place_number BIGINT NOT NULL,
    title {TEXT}(200) DEFAULT '' NOT NULL,
    faster_more INTEGER NOT NULL,
    from_zero INTEGER NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

{TABLE} venue_quiz_question (
    id {ID},
    night_id BIGINT NOT NULL,
    round_id BIGINT NOT NULL,
    place_number BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    question_text {TEXT}(200) NOT NULL,
    choice_1 {TEXT}(200) DEFAULT '' NOT NULL,
    choice_2 {TEXT}(200) DEFAULT '' NOT NULL,
    choice_3 {TEXT}(200) DEFAULT '' NOT NULL,
    choice_4 {TEXT}(200) DEFAULT '' NOT NULL,
    right_choice INTEGER NOT NULL,
    track_id BIGINT NOT NULL,
    song_title {TEXT}(200) DEFAULT '' NOT NULL,
    song_artist {TEXT}(200) DEFAULT '' NOT NULL,
    from_ms BIGINT NOT NULL,
    to_ms BIGINT NOT NULL,
    answer_ms BIGINT NOT NULL,
    state INTEGER NOT NULL,
    opens_ms BIGINT NOT NULL,
    closes_ms BIGINT NOT NULL,
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

{TABLE} venue_quiz_answer (
    id {ID},
    night_id BIGINT NOT NULL,
    question_id BIGINT NOT NULL,
    phone_id BIGINT NOT NULL,
    choice INTEGER NOT NULL,
    at_ms BIGINT NOT NULL,
    UNIQUE (question_id, phone_id),
    FOREIGN KEY (night_id) REFERENCES venue_night (id) ON DELETE CASCADE
){END};

CREATE INDEX venue_quiz_question_round ON venue_quiz_question (round_id);
)sql";

/// The indexes of version 5. MySQL and Firebird make an index for each foreign key.
constexpr std::string_view v5_indexes = R"sql(
CREATE INDEX venue_quiz_round_night ON venue_quiz_round (night_id);
CREATE INDEX venue_quiz_question_night ON venue_quiz_question (night_id);
CREATE INDEX venue_quiz_answer_night ON venue_quiz_answer (night_id);
)sql";

}  // namespace

/// Makes the steps one time, at the first use.
std::span<const db::Migration> schema_of(db::Backend backend) {
    static const db::PortableSchema schema{{1, "nights, blocks, moments and handovers", v1, v1_indexes},
                                           {2, "singers, songs and turns", v2, v2_indexes},
                                           {3, "series of nights", v3, v3_indexes},
                                           {4, "phones and messages of guests", v4, {}},
                                           {5, "rounds, questions and answers of the quiz", v5, v5_indexes}};
    return schema.steps(backend);
}

}  // namespace dc::venue::detail
