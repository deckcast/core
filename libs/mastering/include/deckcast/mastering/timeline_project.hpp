// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The project file of a CD mastering timeline (JSON), and the import of a CUE sheet into a timeline.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/mastering/timeline.hpp>

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace dc::mastering {

/// The value of the "format" field of a project file.
inline constexpr std::string_view timeline_project_format = "deckcast-cd-project";

/// The version of the project file that this code writes. It reads this version and lower versions.
inline constexpr int timeline_project_version = 1;

/// Gives the JSON text of a timeline: the format, the version, the media (paths as they are in the
/// state), the events, the markers and the disc data. Identifiers stay the same.
[[nodiscard]] std::string timeline_to_json(const TimelineState& state);

/// Reads the JSON text of a project. It fails with parse for text that is not a project file, with
/// unsupported for a newer version, and with the error of validate_timeline() for a bad state. Fields
/// that are missing get their default values.
[[nodiscard]] Result<TimelineState> timeline_from_json(std::string_view text);

/// Writes a project file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_timeline_project(const std::filesystem::path& file, const TimelineState& state);

/// Reads a project file.
[[nodiscard]] Result<TimelineState> read_timeline_project(const std::filesystem::path& file);

/// Makes a timeline from a CUE sheet of audio tracks. files gives one media entry for each FILE block
/// of the sheet, in the same order, with the length that the caller measured. The files go one after
/// the other on layer 0. Each track gets a track marker at its INDEX 01, with the pause from its INDEX 00
/// (also when INDEX 00 is in the file before, as EAC writes it) and from its PREGAP. A PREGAP is silence
/// that is not in the file: the event is cut there and the rest moves later. INDEX 02 and up become
/// index markers. TITLE, PERFORMER, SONGWRITER, ISRC, CATALOG, FLAGS PRE and DCP and "REM COMPOSER" are
/// kept. It fails with unsupported for a data track, and with invalid_argument when files does not
/// agree with the sheet.
[[nodiscard]] Result<TimelineState> timeline_from_cue(const formats::CueSheet& sheet, std::span<const Media> files);

}  // namespace dc::mastering
