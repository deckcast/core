// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "request_schema.hpp"

#include <deckcast/db/portable_schema.hpp>

#include <string_view>

namespace dc::library::detail {

namespace {

// A request has no foreign key to its track, because the request stays when a person removes the track. The number of
// votes is also in the request, so that the list of the open requests does not count the votes each time.

/// Version 1 (see db::PortableStep for the marks): the lists, their requests and the votes.
constexpr std::string_view v1 = R"sql(
{TABLE} song_request_list (
    id {ID},
    list_name {TEXT}(100) NOT NULL,
    takes_requests INTEGER DEFAULT 1 NOT NULL,
    UNIQUE (list_name)
){END};

{TABLE} song_request (
    id {ID},
    list_id BIGINT NOT NULL,
    track_id BIGINT NOT NULL,
    title {TEXT}(500) NOT NULL,
    artist {TEXT}(500) DEFAULT '' NOT NULL,
    guest_key {TEXT}(100) NOT NULL,
    guest_name {TEXT}(100) DEFAULT '' NOT NULL,
    guest_note {TEXT}(500) DEFAULT '' NOT NULL,
    at_ms BIGINT NOT NULL,
    state INTEGER DEFAULT 0 NOT NULL,
    changed_ms BIGINT NOT NULL,
    vote_count BIGINT NOT NULL,
    FOREIGN KEY (list_id) REFERENCES song_request_list (id) ON DELETE CASCADE
){END};

{TABLE} song_request_vote (
    request_id BIGINT NOT NULL,
    guest_key {TEXT}(100) NOT NULL,
    PRIMARY KEY (request_id, guest_key),
    FOREIGN KEY (request_id) REFERENCES song_request (id) ON DELETE CASCADE
){END};

CREATE INDEX song_request_open ON song_request (list_id, state);
CREATE INDEX song_request_track ON song_request (list_id, track_id, at_ms);
CREATE INDEX song_request_guest ON song_request (list_id, guest_key, at_ms);
CREATE INDEX song_request_time ON song_request (list_id, at_ms);
CREATE INDEX song_request_voter ON song_request_vote (guest_key);
)sql";

}  // namespace

/// Makes the step one time, at the first use.
std::span<const db::Migration> request_schema_of(db::Backend backend) {
    static const db::PortableSchema schema{{1, "song requests and votes", v1, {}}};
    return schema.steps(backend);
}

}  // namespace dc::library::detail
