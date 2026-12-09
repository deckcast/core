// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Theme color files: the colors that a user, or the administrator of the computer, chose for all DeckCast apps or
/// for one app. See docs/modules/ui.md, "Custom theme colors", for the format.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/ui/theme.hpp>

namespace dc::ui {

/// A line of a theme color file that the reader could not use. The reader ignores the line and reads the rest.
struct ThemeFileProblem {
    std::filesystem::path file;  ///< The file, or empty for text that did not come from a file.
    int line{0};                 ///< The line number, from 1.
    std::string message;         ///< What is wrong, in one sentence.
};

/// Reads a color such as "#3A7", "#33AA77" or "#33AA77CC" (with alpha). Gives no value for other text.
[[nodiscard]] std::optional<Color> parse_color(std::string_view text) noexcept;

/// Writes a color as "#RRGGBB", or "#RRGGBBAA" when it is not opaque.
[[nodiscard]] std::string format_color(Color color);

/// Reads the text of a theme color file. Lines with problems are ignored and, when problems is not null, added to
/// it with the file name.
[[nodiscard]] ColorOverrides parse_theme_colors(std::string_view text,
                                                std::vector<ThemeFileProblem>* problems = nullptr,
                                                const std::filesystem::path& file = {});

/// Writes colors as the text of a theme color file: the colors for both modes, then a [dark] and a [light] section.
[[nodiscard]] std::string format_theme_colors(const ColorOverrides& colors);

/// Reads a theme color file. Gives ErrorCode::not_found when the file does not exist, and ErrorCode::io when it
/// cannot be read. Lines with problems are ignored and added to problems.
[[nodiscard]] Result<ColorOverrides> read_theme_colors(const std::filesystem::path& file,
                                                       std::vector<ThemeFileProblem>* problems = nullptr);

/// Writes a theme color file, and makes its folder. The file is written to a temporary name first and then
/// renamed, so that a reader never sees half a file.
Result<void> write_theme_colors(const ColorOverrides& colors, const std::filesystem::path& file);

/// The theme color files of an app, from the lowest layer to the highest.
struct ThemeFiles {
    std::filesystem::path system;    ///< For all users and all apps: <system settings>/theme.ini.
    std::filesystem::path user;      ///< For all apps of the user: <user settings>/theme.ini.
    std::filesystem::path user_app;  ///< For one app of the user: <user settings>/theme-<app>.ini.
};

/// Gives the theme color files of a product, for example theme-label.ini for Label. A path is empty when its
/// folder is not known. See dc::user_settings_folder and dc::system_settings_folder for the folders.
[[nodiscard]] ThemeFiles theme_files(Product product);

/// The colors of all layers, and the problems of the files.
struct ThemeColors {
    ColorOverrides colors;                   ///< The merged colors. Give them to Theme::make.
    std::vector<ThemeFileProblem> problems;  ///< The lines that the reader ignored. Show or log them.
};

/// Loads the theme colors of an app: the colors of the app code at the bottom, then the files of theme_files from
/// the system file to the file of the app. A higher layer wins. A missing file is not a problem.
[[nodiscard]] ThemeColors load_theme_colors(Product product, const ColorOverrides& app_colors = {});

/// Loads the theme colors from files that the caller gives, from the lowest layer to the highest.
[[nodiscard]] ThemeColors load_theme_colors(const std::vector<std::filesystem::path>& files,
                                            const ColorOverrides& app_colors = {});

}  // namespace dc::ui
