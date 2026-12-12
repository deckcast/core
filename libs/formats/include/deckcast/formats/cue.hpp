// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read and write CUE sheets: the track layout of a CD image or of a long recording.
///
/// The parser reads UTF-8 text (with or without a byte order mark) and LF or CRLF line ends.
/// Text in another code page passes through as bytes; the caller converts it.
/// Times are in CD frames: 75 frames per second.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::formats {

/// CD frames (sectors) per second.
inline constexpr u32 cd_frames_per_second = 75;

/// A REM line: a key and the rest of the line, for example "GENRE" and "Electronic".
struct CueRem {
    std::string key;    ///< The first word after REM.
    std::string value;  ///< The rest of the line, without quotes.
};

/// An INDEX line of a track.
struct CueIndex {
    int number{1};  ///< 0 is the pregap, 1 is the start of the track, 2 to 99 are subindexes.
    u32 frames{0};  ///< The position in the file, in CD frames.
    /// The FILE block (an index into CueSheet::files) of the index, when a FILE line comes in the
    /// track before the index. Empty means the FILE block of the track. EAC writes such sheets: the
    /// INDEX 00 of a track is in the file of the track before it, and INDEX 01 is in the next file.
    std::optional<usize> file;
};

/// A TRACK block.
struct CueTrack {
    int number{1};                   ///< The track number, from 1 to 99.
    std::string type{"AUDIO"};       ///< The track mode, for example AUDIO or MODE1/2352.
    std::string title;               ///< TITLE.
    std::string performer;           ///< PERFORMER.
    std::string songwriter;          ///< SONGWRITER.
    std::string isrc;                ///< ISRC: 12 characters.
    std::vector<std::string> flags;  ///< FLAGS: DCP, 4CH, PRE or SCMS.
    std::optional<u32> pregap;       ///< PREGAP: silence that is not in the file, in CD frames.
    std::optional<u32> postgap;      ///< POSTGAP: silence that is not in the file, in CD frames.
    std::vector<CueIndex> indexes;   ///< The INDEX lines, in file order.
    std::vector<CueRem> rems;        ///< REM lines in the track block.

    /// Gives the frames of INDEX 01, or of the first index when there is no INDEX 01.
    [[nodiscard]] std::optional<u32> start() const noexcept;
};

/// A FILE block: one audio or data file and its tracks.
struct CueFile {
    std::string path;              ///< The file name, as written in the sheet (often relative).
    std::string type{"WAVE"};      ///< WAVE, MP3, AIFF, BINARY or MOTOROLA.
    std::vector<CueTrack> tracks;  ///< The tracks in the file.
};

/// A whole CUE sheet.
struct CueSheet {
    std::string catalog;         ///< CATALOG: the 13-digit UPC/EAN.
    std::string cdtextfile;      ///< CDTEXTFILE.
    std::string title;           ///< TITLE of the disc.
    std::string performer;       ///< PERFORMER of the disc.
    std::string songwriter;      ///< SONGWRITER of the disc.
    std::vector<CueRem> rems;    ///< REM lines before the first track.
    std::vector<CueFile> files;  ///< The FILE blocks.
};

/// Parses "mm:ss:ff" to CD frames. Minutes can have more than 2 digits.
[[nodiscard]] std::optional<u32> parse_msf(std::string_view text) noexcept;

/// Formats CD frames as "mm:ss:ff".
[[nodiscard]] std::string format_msf(u32 frames);

/// Parses the text of a CUE sheet. Unknown commands are ignored.
[[nodiscard]] Result<CueSheet> parse_cue(std::string_view text);

/// Formats a CUE sheet as text with CRLF line ends, which most CD software expects.
/// A double quote in a value becomes a single quote, because CUE sheets cannot escape it.
[[nodiscard]] std::string format_cue(const CueSheet& sheet);

/// Reads and parses a CUE sheet file.
[[nodiscard]] Result<CueSheet> read_cue(const std::filesystem::path& file);

/// Formats and writes a CUE sheet file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_cue(const std::filesystem::path& file, const CueSheet& sheet);

}  // namespace dc::formats
