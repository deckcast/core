// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Imports the MIDI presets that people save in Serato DJ (`_Serato_/MIDI/Xml/*.xml`) as presets.
/// The application reads the files from the computer of the user. Core contains no Serato files.

#include <deckcast/base/result.hpp>
#include <deckcast/control/preset.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace dc::control {

/// The settings of the Serato importer.
struct SeratoImportOptions {
    /// The action of the application for each Serato function, for example {"play", "deck.play"}.
    /// A function with a slot other than 0 has the slot after a dot, for example "cue_point.3".
    std::map<std::string, std::string, std::less<>> actions;
    /// Keeps a function that is not in actions, with the action "serato." and the function name.
    /// When false, the importer skips it.
    bool keep_unmapped{true};
};

/// The result of a Serato import: the preset, and a note for each part that was skipped.
struct SeratoImport {
    Preset preset;                   ///< The preset. It passes validate_preset().
    std::vector<std::string> notes;  ///< One sentence for each control or output that was skipped.
};

/// Reads the text of a Serato MIDI preset. name becomes the name and the device text of the preset.
/// Gives parse for text that is not XML or has no `midi` element.
[[nodiscard]] Result<SeratoImport> import_serato_xml(std::string_view text, std::string_view name,
                                                     const SeratoImportOptions& options = {});

/// Reads a Serato MIDI preset file. The file name without `.xml` is the name of the preset. Gives
/// not_found or io when the file cannot be read.
[[nodiscard]] Result<SeratoImport> import_serato_file(const std::filesystem::path& path,
                                                      const SeratoImportOptions& options = {});

/// The import of one file of a folder.
struct SeratoFileImport {
    std::filesystem::path path;   ///< The file.
    Result<SeratoImport> result;  ///< The preset, or the error of the file.
};

/// Imports each `*.xml` file of a folder, in the order of the file names. Gives not_found when the
/// folder does not exist.
[[nodiscard]] Result<std::vector<SeratoFileImport>> import_serato_folder(const std::filesystem::path& folder,
                                                                         const SeratoImportOptions& options = {});

}  // namespace dc::control
