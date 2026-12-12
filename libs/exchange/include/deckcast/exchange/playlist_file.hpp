// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Playlist files that almost all music programs read and write: M3U, M3U8 and PLS.
///
/// - M3U8 is UTF-8. M3U is UTF-8 when its bytes are valid UTF-8, otherwise Latin-1.
/// - "#EXTINF:<seconds>,<title>" gives the length and the title of the next entry.
/// - PLS has File<n>, Title<n> and Length<n> keys in a [playlist] section.
/// - A relative path is relative to the folder of the playlist file. A "file://" URL becomes a path.
///   A different URL (for example a stream) stays as it is, as a path.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/exchange/exchange.hpp>
#include <deckcast/library/library.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::exchange {

/// The formats of playlist files.
enum class PlaylistFormat {
    m3u,   ///< Extended M3U. Written as UTF-8.
    m3u8,  ///< Extended M3U in UTF-8.
    pls,   ///< PLS version 2.
};

/// One entry of a playlist file.
struct PlaylistItem {
    std::filesystem::path path;   ///< The file, or the URL of a stream.
    std::string title;            ///< The title, or empty.
    std::optional<f64> length_s;  ///< The length in seconds, or no value.

    /// Compares all the fields.
    friend bool operator==(const PlaylistItem&, const PlaylistItem&) = default;
};

/// The contents of a playlist file.
struct PlaylistFile {
    std::string name;                 ///< The name: "#PLAYLIST:" of M3U, or the file name.
    std::vector<PlaylistItem> items;  ///< The entries, in order.
};

/// Gives the format from the extension: .m3u, .m3u8 or .pls (any case). Other extensions give
/// ErrorCode::unsupported.
[[nodiscard]] Result<PlaylistFormat> playlist_format_of(const std::filesystem::path& file);

/// Reads playlist text. Relative paths are relative to base_folder.
[[nodiscard]] Result<PlaylistFile> parse_playlist(std::string_view text, PlaylistFormat format,
                                                  const std::filesystem::path& base_folder);

/// Reads a playlist file. The name is "#PLAYLIST:" when the file has it, else the file name
/// without its extension.
[[nodiscard]] Result<PlaylistFile> read_playlist(const std::filesystem::path& file);

/// Gives the text of a playlist. With relative_to set, paths in that folder or below it are
/// written relative to it.
[[nodiscard]] std::string format_playlist(const PlaylistFile& playlist, PlaylistFormat format,
                                          const std::optional<std::filesystem::path>& relative_to = {});

/// Writes a playlist file. With relative true, paths below the folder of the file are relative.
[[nodiscard]] Result<void> write_playlist(const std::filesystem::path& file, const PlaylistFile& playlist,
                                          PlaylistFormat format, bool relative = false);

/// Imports a playlist file into the library as a new playlist, in the folder parent. Files that
/// are not in the library are added with the title and length of the playlist file. Gives the new
/// playlist in report.playlists (1).
[[nodiscard]] Result<library::PlaylistId> import_playlist(library::Library& library, const std::filesystem::path& file,
                                                          const ImportOptions& options, Report& report,
                                                          std::optional<library::PlaylistId> parent = {});

/// Exports a playlist of the library to a playlist file, in the format of its extension.
[[nodiscard]] Result<Report> export_playlist(library::Library& library, library::PlaylistId playlist,
                                             const std::filesystem::path& file, const ExportOptions& options = {},
                                             bool relative = false);

}  // namespace dc::exchange
