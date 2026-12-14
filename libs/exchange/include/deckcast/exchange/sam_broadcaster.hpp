// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The database of SAM Broadcaster, a radio automation program. SAM keeps its library on a database
/// server (MySQL, MariaDB, PostgreSQL, SQL Server or Firebird), in its own tables:
///
/// - songlist: one row for each song, jingle or advert, by file name.
/// - category and categorylist: the categories (a tree by parentID) and their songs.
/// - historylist: one row for each play, with the local time in date_played.
///
/// The import opens the SAM database with dc_db and reads it. It does not change it.
/// The queue (queuelist), the song types and the play limits belong to Air, and come with its own
/// tables later.

#include <deckcast/base/result.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/exchange/exchange.hpp>
#include <deckcast/library/library.hpp>

namespace dc::exchange {

/// The source of the plays that the import adds to the play history.
inline constexpr std::string_view sam_history_source = "sam";

/// The program whose play history and statistics get the plays of SAM: the broadcast program, Air.
inline constexpr std::string_view sam_stats_app = library::apps::air;

/// Imports a SAM Broadcaster database into the library:
///
/// - Each row of songlist becomes a track, with its tags and rating. Its play count goes to the play
///   statistics of Air (sam_stats_app), when it is higher than the count there.
/// - Each category becomes a crate, in the tree of parentID, with its songs.
/// - Each row of historylist becomes a play of Air (record_play()) with the source "sam". A second
///   import adds only the plays after the newest play of Air with that source.
///
/// The connection is the SAM database. It must not be the connection of the library.
[[nodiscard]] Result<Report> import_sam_broadcaster(library::Library& library, db::Connection& sam,
                                                    const ImportOptions& options = {});

}  // namespace dc::exchange
