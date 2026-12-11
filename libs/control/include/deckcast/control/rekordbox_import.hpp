// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Imports the MIDI mapping files of rekordbox (`*.midi.csv`) as presets. The application reads
/// the files from the installation of the user. Core contains no mapping files of rekordbox.

#include <deckcast/base/result.hpp>
#include <deckcast/control/preset.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace dc::control {

/// The settings of the importer.
struct RekordboxImportOptions {
    /// The action of the application for each function name of rekordbox, for example
    /// {"PlayPause", "deck.play"}.
    std::map<std::string, std::string, std::less<>> actions;
    /// Keeps a function that is not in actions, with the action "rekordbox." and the function
    /// name. When false, the importer skips it.
    bool keep_unmapped{true};
    /// The encoding of a "Rotary" control, for example a browse knob.
    Encoding rotary{Encoding::relative_twos};
    /// The encoding of a "JogRotate" or "JogScratch" control. The jog wheels of these files send 64
    /// and more for clockwise turns.
    Encoding jog{Encoding::relative_offset};
};

/// The result of an import: the preset, and a note for each row that the importer skipped.
struct RekordboxImport {
    Preset preset;                   ///< The preset. It passes validate_preset().
    std::vector<std::string> notes;  ///< One sentence for each row or column that was skipped.
};

/// Reads the text of a rekordbox MIDI mapping file. The `@file` line gives the name and the device
/// of the preset. Gives parse for text with no `@file` line and no mapping rows.
[[nodiscard]] Result<RekordboxImport> import_rekordbox_csv(std::string_view text,
                                                           const RekordboxImportOptions& options = {});

/// Reads a rekordbox MIDI mapping file. A file with no device name in its `@file` line gets the file
/// name without `.midi.csv`. Gives not_found or io when the file cannot be read.
[[nodiscard]] Result<RekordboxImport> import_rekordbox_file(const std::filesystem::path& path,
                                                            const RekordboxImportOptions& options = {});

/// The import of one file of a folder.
struct RekordboxFileImport {
    std::filesystem::path path;      ///< The file.
    Result<RekordboxImport> result;  ///< The preset, or the error of the file.
};

/// Imports each `*.midi.csv` file of a folder, in the order of the file names. Gives not_found
/// when the folder does not exist.
[[nodiscard]] Result<std::vector<RekordboxFileImport>> import_rekordbox_folder(
    const std::filesystem::path& folder, const RekordboxImportOptions& options = {});

}  // namespace dc::control
