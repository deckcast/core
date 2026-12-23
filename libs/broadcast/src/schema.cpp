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

}  // namespace

/// Makes the steps one time, at the first use.
std::span<const db::Migration> schema_of(db::Backend backend) {
    static const db::PortableSchema schema{{1, "channels, shows, show times and changes", v1, v1_indexes}};
    return schema.steps(backend);
}

}  // namespace dc::broadcast::detail
