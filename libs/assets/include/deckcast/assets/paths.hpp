// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Relative paths of replicas: the normal form, the rules, portability to Windows, and the join
/// with the root of a mount. See section 4 of docs/specs/asset-storage.md.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace dc::assets {

/// The maximum length of a relative path, in characters (Unicode code points). The index keys of
/// the database servers set this limit.
inline constexpr usize max_rel_path_chars = 400;

/// The maximum length of one name of a relative path, in bytes.
inline constexpr usize max_name_bytes = 255;

/// Gives the normal form of a relative path: "\" becomes "/", and "." names and double separators
/// go. Gives ErrorCode::invalid_argument for a path that breaks a rule: empty, not UTF-8, absolute,
/// with a drive letter or URL scheme, with a ".." name or a control character, or too long.
[[nodiscard]] Result<std::string> normalize_rel_path(std::string_view path);

/// Tells if a path is already in the normal form and obeys all the rules.
[[nodiscard]] bool is_valid_rel_path(std::string_view path);

/// Gives the problems that stop Windows from opening the path, one sentence for each problem.
/// Empty when the path is portable. The path must be in the normal form.
[[nodiscard]] std::vector<std::string> portable_problems(std::string_view rel_path);

/// Joins the root of a mount and a relative path, and gives the path in the form of the system.
[[nodiscard]] std::filesystem::path join_root(std::string_view root, std::string_view rel_path);

/// Gives the relative path of a file below a root, in the normal form, or ErrorCode::not_found
/// when the file is not below the root. Both paths are made normal first. The compare counts case.
[[nodiscard]] Result<std::string> relative_to_root(const std::filesystem::path& root,
                                                   const std::filesystem::path& file);

}  // namespace dc::assets
