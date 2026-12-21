// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The import of an existing VIDEO_TS folder as a DVD-Video project (Dub milestone 7, step 10). import_video_ts()
/// reads VIDEO_TS.IFO and the title set IFO files (ifo.hpp) and the highlights of the menu cells (vob.hpp), and makes:
///
/// - a title for each title of the disc, with its chapters (from the programs of its PGC);
/// - a menu with one page for each menu PGC that has cells, with a button for each button of its highlight (the
///   rectangle, the neighbours and the link of its command);
/// - the first play, the end actions of the titles and menus, and the colour sets of the highlights.
///
/// The video stays in the VOB files: for each title and each menu, the import gives the parts of the VOB files that
/// hold its video (ImportedStream). The caller copies them into one program stream for each title and menu, and
/// makes a picture of a still menu. The clip of a title and the background of a menu name these files.
///
/// A command that is not a plain link (a register command, a condition or a compound command) has no place in the
/// project. The import gives a note for it, and the button or the end action gets no link. A menu PGC without
/// cells (commands only, such as the menu router of a Dub disc) is not a menu: a link to it goes to the first PGC
/// that its commands link to without a condition.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace dc::dvd {

/// A part of a VOB file in sectors of 2048 bytes.
struct VobSpan {
    std::filesystem::path file;  ///< The VOB file.
    u64 first_sector{0};         ///< The first sector in the file.
    u64 sectors{0};              ///< The number of sectors.
    /// Compares all fields.
    friend bool operator==(const VobSpan&, const VobSpan&) = default;
};

/// The video of a title or a menu in the VOB files.
struct ImportedStream {
    std::string name;            ///< The file name for the copy, as the clip or the background names it.
    std::vector<VobSpan> spans;  ///< The parts of the VOB files, in play order.
    s64 length{0};               ///< The play time in ticks (90 kHz).
    bool still{false};           ///< A menu that holds a still picture (the background is one frame).
};

/// The result of an import.
struct DvdImport {
    Project project;                       ///< The project. The menus and titles name the stream files.
    std::map<u64, ImportedStream> titles;  ///< The video of each title, by title id.
    std::map<u64, ImportedStream> menus;   ///< The video of each menu, by menu id.
    std::vector<std::string> notes;        ///< What the import could not keep, one line each.
};

/// Imports a VIDEO_TS folder, or a folder that holds one. The IFO files are read from their BUP copies when they
/// cannot be read. It fails when VIDEO_TS.IFO or a title set IFO cannot be read.
[[nodiscard]] Result<DvdImport> import_video_ts(const std::filesystem::path& folder);

}  // namespace dc::dvd
