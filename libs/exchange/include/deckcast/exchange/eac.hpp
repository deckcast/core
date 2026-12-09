// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rip files of Exact Audio Copy (EAC), a CD ripper. EAC keeps no library. For each CD, it
/// writes the audio files, an extraction log (.log) and a CUE sheet (.cue) into one folder. Ripper
/// (the DeckCast CD ripper) writes the same two files.
///
/// - The log gives the album, the drive, and for each track the file, the peak level, the CRCs and
///   the AccurateRip result.
/// - The CUE sheet gives the album artist, the album, the track titles and performers, and the
///   ISRC and catalogue numbers.
///
/// import_eac_rip() reads the two files and adds the tracks of the rip to the library, with their
/// tags. The rip results (CRCs, AccurateRip) are not in the library; they come with the tables of
/// Ripper later. export_cue_sheet() writes a playlist as a CUE sheet with one file for each track,
/// which EAC can use to write a CD.

#include <deckcast/base/result.hpp>
#include <deckcast/exchange/exchange.hpp>
#include <deckcast/library/library.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::exchange {

/// One track of a CUE sheet.
struct CueTrack {
    int number{0};           ///< The track number (TRACK).
    std::string file;        ///< The file that holds INDEX 01 of the track, as the sheet writes it.
    std::string title;       ///< TITLE.
    std::string performer;   ///< PERFORMER.
    std::string songwriter;  ///< SONGWRITER.
    std::string isrc;        ///< ISRC.
    /// INDEX 01: the start of the track in its file, in CD frames (75 each second).
    std::int64_t start_frames{0};

    /// Compares all the fields.
    friend bool operator==(const CueTrack&, const CueTrack&) = default;
};

/// A CUE sheet.
struct CueSheet {
    std::string performer;  ///< The album artist (PERFORMER before the first track).
    std::string title;      ///< The album (TITLE before the first track).
    std::string catalog;    ///< The barcode of the disc (CATALOG).
    /// The REM lines before the first track by name, for example GENRE, DATE, DISCID and COMMENT.
    std::map<std::string, std::string, std::less<>> rem;
    std::vector<CueTrack> tracks;  ///< The tracks in the order of the sheet.

    /// Compares all the fields.
    friend bool operator==(const CueSheet&, const CueSheet&) = default;
};

/// Reads a CUE sheet. The text can be UTF-8, UTF-16 with a byte order mark, or Latin-1. Unknown
/// commands are ignored. A sheet without a track is an error.
[[nodiscard]] Result<CueSheet> parse_cue_sheet(std::string_view bytes);

/// Writes a CUE sheet with CRLF line ends, as EAC writes it. Each track gets the FILE line when its
/// file is not the file of the track before it.
[[nodiscard]] std::string format_cue_sheet(const CueSheet& sheet);

/// One track of an extraction log.
struct EacLogTrack {
    int number{0};                          ///< The track number.
    std::string filename;                   ///< The file that the ripper wrote, as the log writes it.
    std::optional<double> peak_percent;     ///< The peak level in percent.
    std::optional<std::uint32_t> test_crc;  ///< The CRC of the test read.
    std::optional<std::uint32_t> copy_crc;  ///< The CRC of the copy.
    /// The AccurateRip confidence when the track was accurately ripped, or no value.
    std::optional<int> accurate_confidence;
    bool copy_ok{false};  ///< True when the log says "Copy OK".
};

/// An extraction log of EAC or Ripper.
struct EacLog {
    std::string program;                    ///< The first words of the log, for example "Exact Audio Copy V1.6".
    std::string artist;                     ///< The album artist of the line "Artist / Album".
    std::string album;                      ///< The album of that line.
    std::string drive;                      ///< The drive (Used drive).
    std::optional<int> read_offset;         ///< The read offset correction in samples.
    std::vector<EacLogTrack> tracks;        ///< The tracks, in the order of the log.
    std::optional<std::string> range_file;  ///< The file of a range rip (one file for the CD), or no value.
};

/// Reads an extraction log. The text can be UTF-8, UTF-16 with a byte order mark, or Latin-1.
/// A text that is not an extraction log is an error.
[[nodiscard]] Result<EacLog> parse_eac_log(std::string_view bytes);

/// Reads the extraction log and the CUE sheet of a rip, and adds its tracks to the library:
///
/// - The CUE sheet is the .cue file with the name of the log. When it does not exist, it is the
///   only .cue file in the folder. A rip without a CUE sheet gets the album from the log, and the
///   titles from the file names.
/// - A track file is the file of the log in the folder of the log. When EAC compressed the WAV
///   file, the log still names the WAV file: then the file with the same name and an audio
///   extension (.flac, .mp3, .m4a and others) is used.
/// - Each track gets the album, the album artist, the title, the performer as the artist, the
///   composer (SONGWRITER), the track number and total, the ISRC, the catalogue number as the
///   barcode, and REM DATE and REM GENRE.
///
/// A range rip (one file for the CD) is an error, because the library has one file for each track.
[[nodiscard]] Result<Report> import_eac_rip(library::Library& library, const std::filesystem::path& log,
                                            const ImportOptions& options = {});

/// Writes a playlist as a CUE sheet with one FILE for each track, with the playlist name as the
/// album, and the title, artist, composer and ISRC of each track.
[[nodiscard]] Result<Report> export_cue_sheet(library::Library& library, library::PlaylistId playlist,
                                              const std::filesystem::path& file, const ExportOptions& options = {});

}  // namespace dc::exchange
