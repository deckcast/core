// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The CSV files of Mp3tag, a tag editor. Mp3tag keeps no library: the tags are in the files. Its
/// "Export" command writes a list of files with their tags, and its "Text file - Tag" converter
/// reads one. Label (the DeckCast tag editor) reads and writes the same files.
///
/// The import reads a CSV file of an export: the first line gives the column names, as Mp3tag
/// names its fields (Title, Artist, Album, Track, Year, Length, Path, Filename and others).
/// mp3tag_export_template() is an Mp3tag export configuration that writes all the columns that
/// the import knows. The default "csv" configuration of Mp3tag also works: its Path column is the
/// folder, and its Filename column the name of the file.
///
/// The export writes the tracks of the library in the columns of mp3tag_export_template(), with
/// ";" between the fields and a UTF-8 byte order mark.

#include <deckcast/base/result.hpp>
#include <deckcast/exchange/exchange.hpp>
#include <deckcast/library/library.hpp>

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::exchange {

/// Gives an Mp3tag export configuration (.mte) that writes the columns of format_mp3tag_csv().
/// Save it as "DeckCast.mte" in the export folder of Mp3tag (%APPDATA%\Mp3tag\export).
[[nodiscard]] std::string_view mp3tag_export_template() noexcept;

/// Reads the rows of an Mp3tag CSV file as tracks. The file can be UTF-8, UTF-16 with a byte
/// order mark, or Latin-1. The separator is the one of ";", "," and tab that the first line has
/// most often. Fields in double quotes can hold separators, line ends and doubled quotes. Rows
/// without a path are left out. A file without a Path or Filename column is an error.
[[nodiscard]] Result<std::vector<library::Track>> parse_mp3tag_csv(std::string_view bytes);

/// Writes tracks as an Mp3tag CSV file, in the columns of mp3tag_export_template().
[[nodiscard]] std::string format_mp3tag_csv(std::span<const library::Track> tracks);

/// Reads an Mp3tag CSV file and adds each track to the library, or copies its tags into the track
/// with the same path. Thus tags that were changed in Mp3tag come into the library.
[[nodiscard]] Result<Report> import_mp3tag_csv(library::Library& library, const std::filesystem::path& file,
                                               const ImportOptions& options = {});

/// Writes the tracks as an Mp3tag CSV file.
[[nodiscard]] Result<Report> export_mp3tag_csv(library::Library& library, std::span<const library::TrackId> tracks,
                                               const std::filesystem::path& file, const ExportOptions& options = {});

}  // namespace dc::exchange
