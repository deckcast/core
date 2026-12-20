// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The folders where the DeckCast programs keep their settings and data. All DeckCast programs use
/// the same folders, so that they can share files, for example the database profile.

#include <filesystem>
#include <optional>
#include <string>

namespace dc {

/// Gives the value of an environment variable as UTF-8 text, or no value when it is not set.
[[nodiscard]] std::optional<std::string> environment_variable(const char* name);

/// Gives the value of an environment variable as a path, or an empty path when it is not set or empty.
[[nodiscard]] std::filesystem::path environment_path(const char* name);

/// Gives the home folder of the user (USERPROFILE on Windows, HOME on other systems), or an empty path.
[[nodiscard]] std::filesystem::path home_folder();

/// Gives the settings folder of the user:
///   Windows: %APPDATA%\DeckCast
///   macOS:   ~/Library/Application Support/DeckCast
///   Others:  $XDG_CONFIG_HOME/deckcast, or ~/.config/deckcast
/// The function does not make the folder. Gives an empty path when the home folder is not known.
[[nodiscard]] std::filesystem::path user_settings_folder();

/// Gives the data folder of the user, for example for a database file:
///   Windows: %LOCALAPPDATA%\DeckCast, or %APPDATA%\DeckCast
///   macOS:   ~/Library/Application Support/DeckCast
///   Others:  $XDG_DATA_HOME/deckcast, or ~/.local/share/deckcast
/// The function does not make the folder. Gives an empty path when the home folder is not known.
[[nodiscard]] std::filesystem::path user_data_folder();

/// Gives the settings folder for all users of the computer, which an administrator sets:
///   Windows: %ProgramData%\DeckCast
///   macOS:   /Library/Application Support/DeckCast
///   Others:  /etc/deckcast
/// Gives an empty path when the folder is not known.
[[nodiscard]] std::filesystem::path system_settings_folder();

}  // namespace dc
