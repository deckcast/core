// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Conversion between UTF-8 text and file system paths.
/// Core keeps all text in UTF-8. Use these functions at the file system boundary.

#include <filesystem>
#include <string>
#include <string_view>

namespace dc {

/// Makes a file system path from UTF-8 text.
[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8);

/// Gives a file system path as UTF-8 text.
[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path);

/// Gives the extension of a file as UTF-8 text in lower case, with its dot, for example ".wav".
/// A file with no extension gives an empty text.
[[nodiscard]] std::string lower_extension(const std::filesystem::path& file);

}  // namespace dc
