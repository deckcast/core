// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The CUE sheet of a rip with one file for each track, in each gap mode.

#include <deckcast/base/types.hpp>
#include <deckcast/disc_jobs/album.hpp>
#include <deckcast/disc_jobs/gap_plan.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dc::disc_jobs {

/// One track file of a CUE sheet.
struct CueTrackFile {
    TrackFile plan;              ///< The sectors of the file.
    std::string file_name;       ///< The file name, relative to the folder of the CUE sheet.
    std::string isrc;            ///< The ISRC, or empty.
    bool pre_emphasis{false};    ///< The PRE flag.
    bool copy_permitted{false};  ///< The DCP flag.
};

/// Makes a CUE sheet for the files of a rip, as text with CRLF line ends.
/// - append_to_previous: each file starts at index 1. When a track has a pregap, its TRACK line and
///   INDEX 00 are in the file before it, and its INDEX 01 is at 00:00:00 of its own file.
/// - leave_out: each file starts at index 1, and a pregap is a PREGAP line (silence).
/// - append_to_next: a file with a pregap starts with INDEX 00 at 00:00:00, and INDEX 01 follows it.
/// The catalogue number, the comments and the text of the album and of the tracks come from the
/// arguments. A double quote in a text becomes a single quote, because CUE sheets cannot escape it.
[[nodiscard]] std::string make_cue_sheet(const AlbumMetadata& album, const std::vector<CueTrackFile>& files,
                                         GapMode mode, const std::string& catalog, const std::string& comment);

/// Gives text in double quotes, with each double quote in the text changed to a single quote,
/// because CUE sheets cannot escape it.
[[nodiscard]] std::string cue_quoted(std::string text);

/// Adds one line of a CUE sheet, with a CRLF line end.
void append_cue_line(std::string& out, std::string_view text);

/// Gives "mm:ss:ff" for a count of sectors. A negative count gives "00:00:00".
[[nodiscard]] std::string cue_msf(s32 sectors);

}  // namespace dc::disc_jobs
