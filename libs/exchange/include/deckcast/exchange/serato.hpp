// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The library files of Serato DJ in its "_Serato_" folder: "database V2" (the tracks) and
/// "Subcrates/*.crate" (the crates).
///
/// Both files are a list of records: a 4-byte ASCII tag, a 32-bit big-endian length and the data.
/// The first letter of a tag gives the type of the data: "t", "p" and "v" (the version) UTF-16BE text, "u" a 32-bit
/// big-endian integer, "s" a 16-bit integer, "b" one byte, "o" and "r" more records.
///
/// The paths in the files are relative to the root of the drive of the "_Serato_" folder, with "/"
/// separators: "Users/dj/Music/a.mp3". A sub-crate has the names of its parents in its file name,
/// separated by "%%": "House%%Deep.crate".
///
/// Serato keeps cue points, loops and beat grids in the tags of each audio file, not in these files.
/// They are not in this version.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/exchange/exchange.hpp>
#include <deckcast/library/library.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::exchange {

/// One record of a Serato file.
struct SeratoRecord {
    std::string tag;                     ///< The 4-letter tag, for example "otrk".
    std::string text;                    ///< The UTF-8 text of a "t", "p" or "v" record.
    u32 number{0};                       ///< The value of a "u", "s" or "b" record.
    std::vector<SeratoRecord> children;  ///< The records in an "o" or "r" record.
};

/// Reads the records of a Serato file. A record that goes past the end gives ErrorCode::parse.
[[nodiscard]] Result<std::vector<SeratoRecord>> parse_serato_records(std::string_view bytes);

/// Gives the bytes of records.
[[nodiscard]] std::string format_serato_records(const std::vector<SeratoRecord>& records);

/// Gives the root of the drive of a folder, which the paths of Serato are relative to: "/" on
/// macOS and Linux, "C:/" on Windows.
[[nodiscard]] std::filesystem::path serato_volume_root(const std::filesystem::path& serato_folder);

/// Imports the tracks of "database V2" and the crates of "Subcrates" into the library. A crate
/// that the library already has (the same name in the same parent) gets the tracks; it is not made
/// again. With no volume_root, serato_volume_root() is used.
[[nodiscard]] Result<Report> import_serato(library::Library& library, const std::filesystem::path& serato_folder,
                                           const ImportOptions& options = {},
                                           std::optional<std::filesystem::path> volume_root = {});

/// Writes each crate of the library, and each playlist when playlists is true, as a Serato crate
/// file in "Subcrates" of the folder. A crate file of the same name is replaced; other crate files
/// stay. Tracks that are not on the drive of the folder are left out, with a warning.
/// "database V2" is not changed: Serato adds the tracks of a crate when it opens it.
[[nodiscard]] Result<Report> export_serato_crates(library::Library& library, const std::filesystem::path& serato_folder,
                                                  const ExportOptions& options = {}, bool playlists = true,
                                                  std::optional<std::filesystem::path> volume_root = {});

}  // namespace dc::exchange
