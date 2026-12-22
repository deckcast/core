// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The project file of an SACD album project (JSON).

#include <deckcast/base/result.hpp>
#include <deckcast/sacd/project.hpp>

#include <filesystem>
#include <string>
#include <string_view>

namespace dc::sacd {

/// The value of the "format" field of a project file.
inline constexpr std::string_view kProjectFormat = "deckcast-sacd-project";

/// The version of the project file that this code writes. It reads this version and lower versions.
inline constexpr int kProjectVersion = 1;

/// Gives the JSON text of a project. Ids stay the same.
[[nodiscard]] std::string project_to_json(const Project& project);

/// Reads the JSON text of a project. It fails with parse for text that is not a project file and with unsupported
/// for a newer version. Fields that are missing get their default values. next_id becomes larger than all ids.
[[nodiscard]] Result<Project> project_from_json(std::string_view text);

/// Writes a project file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_project(const std::filesystem::path& file, const Project& project);

/// Reads a project file. It fails with io when the file cannot be read.
[[nodiscard]] Result<Project> read_project(const std::filesystem::path& file);

}  // namespace dc::sacd
