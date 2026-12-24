// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the files and folders of the computer that the image and disk writers copy: the
/// dates of the files, the paths in the image, and the entries of a folder in name order.

#include <deckcast/base/result.hpp>
#include <deckcast/fs/volume.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs_jobs {

/// Gives the date of a file or a folder on the disk in the local time zone, with the offset from
/// UTC. A date that does not read gives a date that is not set.
[[nodiscard]] fs::DateTime file_date(const std::filesystem::path& path);

/// Sets the date of a file on the disk from a local calendar date. A date that is not set
/// changes nothing. An error is ignored.
void set_file_date(const std::filesystem::path& path, const fs::DateTime& date);

/// Joins a folder of an image and a name with one '/'. The '/' characters at the end of the
/// folder are removed first.
[[nodiscard]] std::string join_image_path(std::string_view folder, std::string_view name);

/// Gives the entries of a folder on the disk, sorted by path. Fails with io when the folder does
/// not read.
[[nodiscard]] Result<std::vector<std::filesystem::path>> sorted_entries(const std::filesystem::path& folder);

}  // namespace dc::fs_jobs
