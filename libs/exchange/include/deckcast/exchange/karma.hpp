// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The data of Karma, a karaoke show program for Windows. Karma keeps its data in the folder
/// Documents\Karaosoft Data:
///
/// - KDB.mdb: a Microsoft Access database with the tables Media, MediaFolders, MediaCategories,
///   Singers, SingerHistory and FillerHistory.
/// - Playlists\*.kpl: playlists, as .NET DataSet XML (dtPlayList records).
/// - Singer Lists\*.ksl: singer lists, as .NET DataSet XML (dtSingers records).
///
/// Only the Microsoft Access driver of Windows can read KDB.mdb. karma_export_script() is a
/// Windows PowerShell script that reads the tables with that driver and writes them as a table
/// dump: for each table, a line "#TABLE", the name and the column names, then one line for each
/// row. All fields are separated by tabs. read_karma_database() runs the script on Windows.
/// parse_karma_tables() reads the dump on all systems.
///
/// The singers and the singer lists belong to Vox, and come with its own tables later. The import
/// keeps the songs, the categories and the play history.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/exchange/exchange.hpp>
#include <deckcast/library/library.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace dc::exchange {

/// The source of the plays that the import adds to the play history.
inline constexpr std::string_view karma_history_source = "karma";

/// The program whose play history and statistics get the plays of Karma: the karaoke program, Vox.
inline constexpr std::string_view karma_stats_app = library::apps::vox;

/// One row of a Karma table: the value of each column as text. A NULL value is an empty text.
/// Dates have the format "YYYY-MM-DDTHH:MM:SS" in local time.
using KarmaRow = std::map<std::string, std::string, std::less<>>;

/// The rows of each Karma table, by table name.
using KarmaTables = std::map<std::string, std::vector<KarmaRow>, std::less<>>;

/// Gives the Windows PowerShell script that writes the table dump. Its parameters are the path of
/// KDB.mdb and the path of the dump file, which it writes in UTF-8. Run it with the 32-bit
/// PowerShell (SysWOW64), because the Access driver is often installed for 32-bit programs only.
[[nodiscard]] std::string_view karma_export_script() noexcept;

/// Reads a table dump. A tab, CR or LF in a value is a space in the dump. A row that has fewer
/// fields than the columns gets empty values. Text before the first "#TABLE" line is an error.
[[nodiscard]] Result<KarmaTables> parse_karma_tables(std::string_view dump);

/// Reads KDB.mdb: runs karma_export_script() with the 32-bit Windows PowerShell and reads the dump.
/// Gives ErrorCode::unsupported on other systems.
[[nodiscard]] Result<KarmaTables> read_karma_database(const std::filesystem::path& mdb);

/// Gives the data folder of Karma: Documents\Karaosoft Data. Gives no value when the system has
/// no Documents folder.
[[nodiscard]] std::optional<std::filesystem::path> karma_data_folder();

/// Imports the Karma tables into the library:
///
/// - Each row of Media becomes a track: Path, Title, Artist, and DiscID as the catalogue number.
/// - Each media category becomes a crate, with the songs of the category.
/// - Each row of SingerHistory and FillerHistory becomes a play of Vox (record_play()) with the
///   source "karma". A second import adds only the plays after the newest play of Vox with that
///   source.
///
/// Windows paths get "/" separators, so that a path map can match them.
[[nodiscard]] Result<Report> import_karma(library::Library& library, const KarmaTables& tables,
                                          const ImportOptions& options = {});

/// One entry of a Karma playlist (.kpl).
struct KarmaPlaylistItem {
    std::string singer;     ///< The singer, or empty.
    std::string path;       ///< The media file, as Karma wrote it.
    std::string title;      ///< The title.
    std::string artist;     ///< The artist.
    std::string disc_id;    ///< The disc ID, for example "SC8123-05".
    f64 time_s{0.0};        ///< The length in seconds.
    bool auto_play{false};  ///< True when Karma plays the next entry after this one (AP).
    f64 pitch{0.0};         ///< The key change in semitones.
    f64 tempo{0.0};         ///< The tempo change in percent.
    f64 start_s{0.0};       ///< The start point in seconds.
    f64 end_s{0.0};         ///< The end point in seconds, or 0 for the end of the file.

    /// Compares all the fields.
    friend bool operator==(const KarmaPlaylistItem&, const KarmaPlaylistItem&) = default;
};

/// Reads the entries of a Karma playlist from its XML, in the order of their Place values.
/// Entries without a path are left out.
[[nodiscard]] Result<std::vector<KarmaPlaylistItem>> parse_karma_playlist(std::string_view xml);

/// Writes entries as a Karma playlist (.kpl), with Place values 1, 2, 3 and so on.
[[nodiscard]] std::string format_karma_playlist(const std::vector<KarmaPlaylistItem>& items);

/// Reads a .kpl file and makes a playlist with its tracks, named as the file without its
/// extension. Tracks that are not in the library are added.
[[nodiscard]] Result<library::PlaylistId> import_karma_playlist(library::Library& library,
                                                                const std::filesystem::path& file,
                                                                const ImportOptions& options, Report& report);

/// Writes a playlist of the library as a .kpl file that Karma can open.
[[nodiscard]] Result<Report> export_karma_playlist(library::Library& library, library::PlaylistId playlist,
                                                   const std::filesystem::path& file,
                                                   const ExportOptions& options = {});

}  // namespace dc::exchange
