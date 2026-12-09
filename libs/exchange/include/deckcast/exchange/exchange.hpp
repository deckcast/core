// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The settings and the report that all importers and exporters of dc_exchange share.
///
/// An importer reads the library of a different program and writes it into a dc_library Library:
/// tracks, playlists, crates, cue points and beat grids. An exporter writes a Library in the format
/// of a different program. A track is the same track when its path is the same. A path map changes
/// the paths, for example when the other program ran on a different computer.

#include <filesystem>
#include <string>
#include <vector>

namespace dc::exchange {

/// Changes the start of a path. Both texts use "/" as the separator, for example
/// {"C:/Users/dj/Music/", "/home/dj/Music/"}.
struct PathPrefix {
    std::string from;  ///< The start of the path in the source.
    std::string to;    ///< The start of the path in the result.
};

/// The settings of an import.
struct ImportOptions {
    /// Changes the paths of the source to paths of this computer. The first prefix that matches is
    /// used. The comparison is exact: case counts.
    std::vector<PathPrefix> path_prefixes;
    /// Writes the imported tags, rating and colour into tracks that are already in the library. When
    /// false, a track that is already in the library stays as it is, but it goes into the imported
    /// playlists and crates.
    bool update_existing{true};
    /// Imports the cue points, loops and beat grids, where the format has them. They replace those
    /// of the track in the library.
    bool import_cues{true};
};

/// The settings of an export.
struct ExportOptions {
    /// Changes the paths of the library to paths of the target computer.
    std::vector<PathPrefix> path_prefixes;
};

/// What an import or an export did.
struct Report {
    int tracks_added{0};    ///< Tracks that were not in the library before (import).
    int tracks_updated{0};  ///< Tracks in the library that got imported data (import).
    int tracks_written{0};  ///< Tracks written to the target (export).
    int playlists{0};       ///< Playlists and folders imported or exported.
    int crates{0};          ///< Crates imported or exported.
    int cue_tracks{0};      ///< Tracks with cue points or a beat grid, imported or exported.
    /// Problems that did not stop the work, for example an entry with an unknown track. One line
    /// each, for people.
    std::vector<std::string> warnings;
};

/// Applies the first matching prefix to a path. A path with no matching prefix stays the same.
[[nodiscard]] std::filesystem::path map_path(const std::filesystem::path& path,
                                             const std::vector<PathPrefix>& prefixes);

}  // namespace dc::exchange
