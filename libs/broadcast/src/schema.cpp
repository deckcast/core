// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "schema.hpp"

#include <deckcast/db/portable_schema.hpp>

#include <string_view>

namespace dc::broadcast::detail {

namespace {

/// Version 1 (see db::PortableStep for the marks): the channels, the shows, their times and the changes of the events.
/// Each table has one parent, so that the foreign keys remove the rows on all the back ends.
constexpr std::string_view v1 = R"sql(
{TABLE} broadcast_channel (
    id {ID},
    kind INTEGER NOT NULL,
    channel_name {TEXT}(200) NOT NULL,
    time_zone {TEXT}(200) NOT NULL
){END};

{TABLE} broadcast_show (
    id {ID},
    channel_id BIGINT NOT NULL,
    title {TEXT}(200) NOT NULL,
    host_name {TEXT}(200) DEFAULT '' NOT NULL,
    about_text {TEXT}(2000) DEFAULT '' NOT NULL,
    color BIGINT DEFAULT 0 NOT NULL,
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_show_time (
    id {ID},
    show_id BIGINT NOT NULL,
    starts_local_s BIGINT NOT NULL,
    length_s BIGINT NOT NULL,
    repeat_rule {TEXT}(500) DEFAULT '' NOT NULL,
    show_priority INTEGER DEFAULT 0 NOT NULL,
    FOREIGN KEY (show_id) REFERENCES broadcast_show (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_show_change (
    id {ID},
    show_time_id BIGINT NOT NULL,
    original_local_s BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    starts_local_s BIGINT NOT NULL,
    length_s BIGINT NOT NULL,
    title {TEXT}(200) DEFAULT '' NOT NULL,
    host_name {TEXT}(200) DEFAULT '' NOT NULL,
    UNIQUE (show_time_id, original_local_s),
    FOREIGN KEY (show_time_id) REFERENCES broadcast_show_time (id) ON DELETE CASCADE
){END};
)sql";

/// The indexes of version 1. The unique key of the changes starts with the show time, so it needs no index.
constexpr std::string_view v1_indexes = R"sql(
CREATE INDEX broadcast_show_channel ON broadcast_show (channel_id);
CREATE INDEX broadcast_show_time_show ON broadcast_show_time (show_id);
)sql";

/// Version 2: the clockwheels, the settings of the automation, the rundowns and the as-run log. The clockwheel of a
/// show is in a table of its own, because MySQL cannot add a column two times. The as-run log has no foreign key, so
/// that it stays when a person removes the channel. The unique keys with the start are the indexes for a time span.
constexpr std::string_view v2 = R"sql(
{TABLE} broadcast_clockwheel (
    id {ID},
    channel_id BIGINT NOT NULL,
    wheel_name {TEXT}(200) NOT NULL,
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_clock_slot (
    id {ID},
    clockwheel_id BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    start_mode INTEGER NOT NULL,
    offset_ms BIGINT NOT NULL,
    length_ms BIGINT NOT NULL,
    category {TEXT}(200) DEFAULT '' NOT NULL,
    media_id BIGINT DEFAULT 0 NOT NULL,
    item_kind INTEGER NOT NULL,
    source_name {TEXT}(200) DEFAULT '' NOT NULL,
    title {TEXT}(200) DEFAULT '' NOT NULL,
    FOREIGN KEY (clockwheel_id) REFERENCES broadcast_clockwheel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_show_wheel (
    id {ID},
    show_id BIGINT NOT NULL,
    clockwheel_id BIGINT NOT NULL,
    UNIQUE (show_id),
    FOREIGN KEY (show_id) REFERENCES broadcast_show (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_channel_rules (
    id {ID},
    channel_id BIGINT NOT NULL,
    rate_num BIGINT NOT NULL,
    rate_den BIGINT NOT NULL,
    clockwheel_id BIGINT NOT NULL,
    artist_ms BIGINT NOT NULL,
    title_ms BIGINT NOT NULL,
    album_ms BIGINT NOT NULL,
    track_ms BIGINT NOT NULL,
    UNIQUE (channel_id),
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_category_weight (
    id {ID},
    channel_id BIGINT NOT NULL,
    category {TEXT}(200) NOT NULL,
    weight BIGINT NOT NULL,
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_rundown_item (
    id {ID},
    channel_id BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    start_mode INTEGER NOT NULL,
    starts_ms BIGINT NOT NULL,
    ends_ms BIGINT NOT NULL,
    show_id BIGINT NOT NULL,
    show_time_id BIGINT NOT NULL,
    media_id BIGINT NOT NULL,
    title {TEXT}(200) DEFAULT '' NOT NULL,
    artist {TEXT}(200) DEFAULT '' NOT NULL,
    album {TEXT}(200) DEFAULT '' NOT NULL,
    source_name {TEXT}(200) DEFAULT '' NOT NULL,
    UNIQUE (channel_id, starts_ms, id),
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_as_run (
    id {ID},
    channel_id BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    state INTEGER NOT NULL,
    planned_ms BIGINT NOT NULL,
    starts_ms BIGINT NOT NULL,
    ends_ms BIGINT NOT NULL,
    show_id BIGINT NOT NULL,
    show_time_id BIGINT NOT NULL,
    media_id BIGINT NOT NULL,
    title {TEXT}(200) DEFAULT '' NOT NULL,
    artist {TEXT}(200) DEFAULT '' NOT NULL,
    album {TEXT}(200) DEFAULT '' NOT NULL,
    source_name {TEXT}(200) DEFAULT '' NOT NULL,
    person_name {TEXT}(200) DEFAULT '' NOT NULL,
    listeners BIGINT DEFAULT -1 NOT NULL,
    UNIQUE (channel_id, starts_ms, id)
){END};
)sql";

/// The indexes of the foreign keys of version 2.
constexpr std::string_view v2_indexes = R"sql(
CREATE INDEX broadcast_wheel_channel ON broadcast_clockwheel (channel_id);
CREATE INDEX broadcast_slot_wheel ON broadcast_clock_slot (clockwheel_id);
CREATE INDEX broadcast_weight_channel ON broadcast_category_weight (channel_id);
)sql";

/// Version 3: the alarms. The table has no foreign key, so that the log stays when a person removes the channel.
/// The unique key with the end is the index for the open alarms.
constexpr std::string_view v3 = R"sql(
{TABLE} broadcast_alarm (
    id {ID},
    channel_id BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    source_name {TEXT}(200) DEFAULT '' NOT NULL,
    starts_ms BIGINT NOT NULL,
    ends_ms BIGINT DEFAULT 0 NOT NULL,
    person_name {TEXT}(200) DEFAULT '' NOT NULL,
    answered_ms BIGINT DEFAULT 0 NOT NULL,
    note {TEXT}(200) DEFAULT '' NOT NULL,
    UNIQUE (channel_id, starts_ms, id),
    UNIQUE (channel_id, ends_ms, id)
){END};
)sql";

/// Version 4: the campaigns with their adverts, and the index of the recordings. The recordings have no foreign key, so
/// that they stay when a person removes the channel.
constexpr std::string_view v4 = R"sql(
{TABLE} broadcast_campaign (
    id {ID},
    channel_id BIGINT NOT NULL,
    campaign_name {TEXT}(200) NOT NULL,
    customer {TEXT}(200) DEFAULT '' NOT NULL,
    from_day BIGINT NOT NULL,
    to_day BIGINT NOT NULL,
    weekdays INTEGER NOT NULL,
    from_s BIGINT NOT NULL,
    to_s BIGINT NOT NULL,
    target_plays BIGINT NOT NULL,
    max_per_day BIGINT NOT NULL,
    min_gap_ms BIGINT NOT NULL,
    campaign_priority INTEGER NOT NULL,
    paused INTEGER NOT NULL,
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_campaign_advert (
    id {ID},
    campaign_id BIGINT NOT NULL,
    media_id BIGINT NOT NULL,
    FOREIGN KEY (campaign_id) REFERENCES broadcast_campaign (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_recording (
    id {ID},
    channel_id BIGINT NOT NULL,
    source_name {TEXT}(200) DEFAULT '' NOT NULL,
    file_path {TEXT}(500) NOT NULL,
    starts_ms BIGINT NOT NULL,
    ends_ms BIGINT NOT NULL,
    file_bytes BIGINT NOT NULL,
    keep_reason {TEXT}(200) DEFAULT '' NOT NULL,
    UNIQUE (channel_id, ends_ms, id)
){END};
)sql";

/// The indexes of the foreign keys of version 4.
constexpr std::string_view v4_indexes = R"sql(
CREATE INDEX broadcast_campaign_channel ON broadcast_campaign (channel_id);
CREATE INDEX broadcast_advert_campaign ON broadcast_campaign_advert (campaign_id);
)sql";

/// Version 5: the messages, the stories and the scripts. A story has its text in parts, because the largest text of a
/// column is different on each back end. The unique keys are also the indexes, so no other index is necessary.
constexpr std::string_view v5 = R"sql(
{TABLE} broadcast_message (
    id {ID},
    channel_id BIGINT NOT NULL,
    kind INTEGER NOT NULL,
    outside_key {TEXT}(200) DEFAULT '' NOT NULL,
    sender {TEXT}(200) DEFAULT '' NOT NULL,
    sender_name {TEXT}(200) DEFAULT '' NOT NULL,
    message_text {TEXT}(2000) DEFAULT '' NOT NULL,
    file_path {TEXT}(500) DEFAULT '' NOT NULL,
    request_id BIGINT DEFAULT 0 NOT NULL,
    received_ms BIGINT NOT NULL,
    message_state INTEGER NOT NULL,
    hold_reason INTEGER NOT NULL,
    person_name {TEXT}(200) DEFAULT '' NOT NULL,
    changed_ms BIGINT DEFAULT 0 NOT NULL,
    UNIQUE (channel_id, received_ms, id),
    UNIQUE (channel_id, outside_key, id),
    UNIQUE (channel_id, sender, received_ms, id),
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_story (
    id {ID},
    channel_id BIGINT NOT NULL,
    title {TEXT}(200) NOT NULL,
    writer_name {TEXT}(200) DEFAULT '' NOT NULL,
    story_state INTEGER NOT NULL,
    changed_ms BIGINT NOT NULL,
    revision BIGINT NOT NULL,
    UNIQUE (channel_id, changed_ms, id),
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_story_text (
    id {ID},
    story_id BIGINT NOT NULL,
    part_index BIGINT NOT NULL,
    part_text {TEXT}(2000) NOT NULL,
    UNIQUE (story_id, part_index),
    FOREIGN KEY (story_id) REFERENCES broadcast_story (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_script (
    id {ID},
    channel_id BIGINT NOT NULL,
    title {TEXT}(200) NOT NULL,
    airs_ms BIGINT NOT NULL,
    length_ms BIGINT NOT NULL,
    words_per_minute BIGINT NOT NULL,
    UNIQUE (channel_id, airs_ms, id),
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_script_item (
    id {ID},
    script_id BIGINT NOT NULL,
    item_index BIGINT NOT NULL,
    story_id BIGINT NOT NULL,
    UNIQUE (script_id, item_index),
    UNIQUE (story_id, id),
    FOREIGN KEY (script_id) REFERENCES broadcast_script (id) ON DELETE CASCADE
){END};
)sql";

/// Version 6: the triggers and the emergency alerts. The alerts have no foreign key, so that they stay when a person
/// removes the channel. The unique keys are also the indexes.
constexpr std::string_view v6 = R"sql(
{TABLE} broadcast_trigger (
    id {ID},
    channel_id BIGINT NOT NULL,
    source_kind INTEGER NOT NULL,
    input_name {TEXT}(200) NOT NULL,
    on_release INTEGER NOT NULL,
    guard_ms BIGINT NOT NULL,
    is_enabled INTEGER NOT NULL,
    command_kind INTEGER NOT NULL,
    media_id BIGINT NOT NULL,
    target_name {TEXT}(200) DEFAULT '' NOT NULL,
    length_ms BIGINT NOT NULL,
    UNIQUE (channel_id, id),
    FOREIGN KEY (channel_id) REFERENCES broadcast_channel (id) ON DELETE CASCADE
){END};

{TABLE} broadcast_alert (
    id {ID},
    channel_id BIGINT NOT NULL,
    outside_key {TEXT}(200) DEFAULT '' NOT NULL,
    alert_level INTEGER NOT NULL,
    event_name {TEXT}(200) DEFAULT '' NOT NULL,
    area_name {TEXT}(500) DEFAULT '' NOT NULL,
    alert_text {TEXT}(2000) DEFAULT '' NOT NULL,
    file_path {TEXT}(500) DEFAULT '' NOT NULL,
    received_ms BIGINT NOT NULL,
    expires_ms BIGINT NOT NULL,
    alert_state INTEGER NOT NULL,
    starts_ms BIGINT DEFAULT 0 NOT NULL,
    ends_ms BIGINT DEFAULT 0 NOT NULL,
    person_name {TEXT}(200) DEFAULT '' NOT NULL,
    changed_ms BIGINT DEFAULT 0 NOT NULL,
    UNIQUE (channel_id, received_ms, id),
    UNIQUE (channel_id, outside_key, id),
    UNIQUE (channel_id, alert_state, id)
){END};
)sql";

}  // namespace

/// Makes the steps one time, at the first use.
std::span<const db::Migration> schema_of(db::Backend backend) {
    static const db::PortableSchema schema{
        {1, "channels, shows, show times and changes", v1, v1_indexes},
        {2, "clockwheels, automation settings, rundowns and the as-run log", v2, v2_indexes},
        {3, "alarms", v3, {}},
        {4, "campaigns and recordings", v4, v4_indexes},
        {5, "messages, stories and scripts", v5, {}},
        {6, "triggers and emergency alerts", v6, {}}};
    return schema.steps(backend);
}

}  // namespace dc::broadcast::detail
