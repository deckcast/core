// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read and write M3U and M3U8 playlists, with the #EXTM3U and #EXTINF extensions.
///
/// The parser reads UTF-8 text (with or without a byte order mark) and LF or CRLF line ends.
/// The writer always writes UTF-8 (the .m3u8 form). Entries are kept as text: a file path or a URL.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::formats {

/// One entry of a playlist.
struct PlaylistEntry {
    std::string location;           ///< A file path (absolute or relative to the playlist) or a URL.
    std::optional<f64> duration_s;  ///< The #EXTINF duration in seconds. No value when it is unknown (-1).
    std::string title;              ///< The #EXTINF title, often "Artist - Title".
};

/// A playlist: entries in play order.
struct Playlist {
    std::vector<PlaylistEntry> entries;  ///< The entries.
};

/// Parses the text of an M3U or M3U8 playlist. Comment lines other than #EXTINF are ignored.
[[nodiscard]] Playlist parse_m3u(std::string_view text);

/// Formats a playlist as extended M3U8 text with LF line ends.
/// Durations are written as whole seconds, as most players expect.
[[nodiscard]] std::string format_m3u8(const Playlist& playlist);

/// Tells if a location is a URL (it has a scheme such as "http://").
[[nodiscard]] bool is_url(std::string_view location) noexcept;

/// Gives the file that a location names. A relative location is relative to the playlist folder.
/// Backslashes are read as folder separators on all platforms. A URL gives no value.
[[nodiscard]] std::optional<std::filesystem::path> resolve_location(const std::filesystem::path& playlist_dir,
                                                                    std::string_view location);

/// Gives the location to write for a file: relative to the playlist folder with forward slashes
/// when the file is in that folder or below it, else the absolute path.
[[nodiscard]] std::string make_location(const std::filesystem::path& playlist_dir, const std::filesystem::path& file);

/// Reads and parses a playlist file.
[[nodiscard]] Result<Playlist> read_m3u(const std::filesystem::path& file);

/// Formats and writes a playlist file as M3U8. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_m3u8(const std::filesystem::path& file, const Playlist& playlist);

}  // namespace dc::formats
