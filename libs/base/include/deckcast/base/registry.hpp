// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Text values in the part of the Windows registry that belongs to the user (HKEY_CURRENT_USER). A program can write
/// there with no administrator rights. On other systems, the functions that write fail with ErrorCode::unsupported.

#include <deckcast/base/result.hpp>

#include <span>
#include <string>
#include <string_view>

namespace dc {

/// One text value (REG_SZ) of the user.
struct RegistryValue {
    std::string key;   ///< The key below HKEY_CURRENT_USER, for example "Software\Classes\.dubcd".
    std::string name;  ///< The name of the value. Empty is the default value of the key.
    std::string data;  ///< The text.
};

/// Writes the values and makes their keys. Fails with ErrorCode::io at the first value that it cannot write.
[[nodiscard]] Result<void> write_user_registry(std::span<const RegistryValue> values);

/// Removes a key with all its values and sub-keys. Gives false when the key is not there.
[[nodiscard]] Result<bool> remove_user_registry_key(std::string_view key);

/// Removes one value. Gives false when the value is not there.
[[nodiscard]] Result<bool> remove_user_registry_value(std::string_view key, std::string_view name);

/// Tells if a key of the user is there. Gives false on other systems.
[[nodiscard]] bool user_registry_key_exists(std::string_view key);

/// Gives the default text of a key in HKEY_CLASSES_ROOT, which has the classes of the user and of the computer. For a
/// file extension such as ".cue", it is the class of the program that opens the files. Gives an empty text when there
/// is none, and on other systems.
[[nodiscard]] std::string registry_class_default(std::string_view key);

}  // namespace dc
