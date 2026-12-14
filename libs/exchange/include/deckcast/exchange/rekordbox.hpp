// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rekordbox XML collection (DJ_PLAYLISTS), which rekordbox writes with "Export Collection in
/// xml format" and reads in its "rekordbox xml" view. Many DJ programs read and write it too.
///
/// - TRACK gives the tags, rating (0 to 255 in steps of 51), colour and location of a track.
/// - TEMPO gives the beat grid: Inizio (seconds), Bpm and Battito (the beat in the bar).
/// - POSITION_MARK gives cue points: Type 0 cue, 1 fade-in, 2 fade-out, 3 load, 4 loop. Num -1 is a
///   memory cue, 0 to 7 is hot cue A to H.
/// - PLAYLISTS has NODE folders (Type 0) and playlists (Type 1). KeyType 0 names tracks by TrackID,
///   KeyType 1 by Location.
///
/// The binary rekordbox database (master.db) and the device database (export.pdb) are not in this
/// file.

#include <deckcast/base/result.hpp>
#include <deckcast/exchange/exchange.hpp>
#include <deckcast/library/library.hpp>

#include <filesystem>
#include <string>
#include <string_view>

namespace dc::exchange {

/// The program whose play statistics hold the PlayCount of rekordbox: the DJ program, Floor. An
/// import raises the play count of Floor to PlayCount when it is lower. An export writes the play
/// count of Floor.
inline constexpr std::string_view rekordbox_stats_app = library::apps::floor;

/// Imports rekordbox XML text into the library. Playlists and folders are added below the folder
/// parent, or at the top level. Text that is not a DJ_PLAYLISTS document gives ErrorCode::parse.
[[nodiscard]] Result<Report> import_rekordbox_xml_text(library::Library& library, std::string_view xml,
                                                       const ImportOptions& options = {},
                                                       std::optional<library::PlaylistId> parent = {});

/// Imports a rekordbox XML file into the library.
[[nodiscard]] Result<Report> import_rekordbox_xml(library::Library& library, const std::filesystem::path& file,
                                                  const ImportOptions& options = {},
                                                  std::optional<library::PlaylistId> parent = {});

/// Gives the library as rekordbox XML text: all tracks with their beat grids and cue points, and all
/// playlists and folders. Crates are not in the format.
[[nodiscard]] Result<std::string> export_rekordbox_xml_text(library::Library& library, const ExportOptions& options,
                                                            Report& report);

/// Writes the library to a rekordbox XML file.
[[nodiscard]] Result<Report> export_rekordbox_xml(library::Library& library, const std::filesystem::path& file,
                                                  const ExportOptions& options = {});

}  // namespace dc::exchange
