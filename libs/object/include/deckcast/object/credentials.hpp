// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Finds the keys of a credential profile on this computer (docs/specs/asset-storage.md, 16.2). The
/// database never holds a key: the root of a mount of an object storage is the name of a profile.

#include <deckcast/base/result.hpp>
#include <deckcast/object/sigv4.hpp>

#include <filesystem>
#include <string>
#include <string_view>

namespace dc::object {

/// The name of the credential file in a settings folder.
inline constexpr std::string_view credentials_file_name = "object-credentials.json";

/// Gives the start of the names of the environment variables of a profile: "DECKCAST_S3_" and the
/// profile name in upper case, with "_" for each character that is not a letter or a digit.
/// For the profile "media" it is "DECKCAST_S3_MEDIA_".
[[nodiscard]] std::string profile_variable_prefix(std::string_view profile);

/// Reads the keys of a profile from the variables <prefix>ACCESS_KEY_ID, <prefix>SECRET_ACCESS_KEY
/// and, for temporary keys, <prefix>SESSION_TOKEN. It fails with not_found when the two key
/// variables are not both set.
[[nodiscard]] Result<Credentials> credentials_from_environment(std::string_view profile);

/// Reads the keys of a profile from a credential file: one JSON object for each profile, for example
/// {"media": {"access_key_id": "...", "secret_access_key": "...", "session_token": "..."}}.
/// It fails with not_found when the file or the profile does not exist, with parse for a bad file,
/// and on POSIX with invalid_argument when other accounts can read or change the file.
[[nodiscard]] Result<Credentials> credentials_from_file(const std::filesystem::path& file, std::string_view profile);

/// Finds the keys of a profile, in this order: the environment variables, the credential file in the
/// system settings folder, then the one in the user settings folder. It fails with not_found when no
/// source has the profile. The profile "instance" (the role of a cloud computer) gives unsupported:
/// a later phase adds it.
[[nodiscard]] Result<Credentials> load_credentials(std::string_view profile);

}  // namespace dc::object
