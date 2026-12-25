// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/registry.hpp>

#include <deckcast/base/path.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <filesystem>
#endif

namespace dc {

#if defined(_WIN32)

namespace {

/// Gives the UTF-16 form of a UTF-8 text.
std::wstring wide(std::string_view text) {
    return path_from_utf8(text).wstring();
}

/// Makes the error for a key.
Error key_error(std::string_view action, std::string_view key) {
    return Error{ErrorCode::io, "Cannot " + std::string(action) + " HKEY_CURRENT_USER\\" + std::string(key)};
}

/// Changes the status of a removal to a result: true for a removal, false when there was nothing to remove.
Result<bool> removal_result(LSTATUS status, std::string_view key) {
    if (status == ERROR_SUCCESS) {
        return true;
    }
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) {
        return false;
    }
    return key_error("remove", key);
}

}  // namespace

/// RegSetKeyValueW makes the key when it is not there.
Result<void> write_user_registry(std::span<const RegistryValue> values) {
    for (const auto& v : values) {
        const auto data = wide(v.data);
        const auto name = wide(v.name);
        const auto status =
            RegSetKeyValueW(HKEY_CURRENT_USER, wide(v.key).c_str(), name.empty() ? nullptr : name.c_str(), REG_SZ,
                            data.c_str(), static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
        if (status != ERROR_SUCCESS) {
            return key_error("write", v.key);
        }
    }
    return {};
}

/// Refuses an empty key, because RegDeleteTreeW then removes all settings of the user.
Result<bool> remove_user_registry_key(std::string_view key) {
    if (key.empty()) {
        return Error{ErrorCode::invalid_argument, "The registry key is empty"};
    }
    return removal_result(RegDeleteTreeW(HKEY_CURRENT_USER, wide(key).c_str()), key);
}

/// Uses RegDeleteKeyValueW, which keeps the key.
Result<bool> remove_user_registry_value(std::string_view key, std::string_view name) {
    const auto wide_name = wide(name);
    return removal_result(
        RegDeleteKeyValueW(HKEY_CURRENT_USER, wide(key).c_str(), wide_name.empty() ? nullptr : wide_name.c_str()), key);
}

/// Opens the key to read it.
bool user_registry_key_exists(std::string_view key) {
    HKEY handle = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, wide(key).c_str(), 0, KEY_READ, &handle) != ERROR_SUCCESS) {
        return false;
    }
    RegCloseKey(handle);
    return true;
}

/// Asks for the size first, because a command can be as long as a path.
std::string registry_class_default(std::string_view key) {
    const auto name = wide(key);
    DWORD size = 0;
    if (RegGetValueW(HKEY_CLASSES_ROOT, name.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, nullptr, &size) !=
        ERROR_SUCCESS) {
        return {};
    }
    std::wstring data(size / sizeof(wchar_t) + 1, L'\0');
    size = static_cast<DWORD>(data.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CLASSES_ROOT, name.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, data.data(), &size) !=
        ERROR_SUCCESS) {
        return {};
    }
    return path_to_utf8(std::filesystem::path(data.c_str()));
}

#else

namespace {

/// The error of the systems that have no registry.
Error no_registry() {
    return Error{ErrorCode::unsupported, "This system has no registry"};
}

}  // namespace

/// Fails, because there is no registry.
Result<void> write_user_registry(std::span<const RegistryValue> /*values*/) {
    return no_registry();
}

/// Fails, because there is no registry.
Result<bool> remove_user_registry_key(std::string_view /*key*/) {
    return no_registry();
}

/// Fails, because there is no registry.
Result<bool> remove_user_registry_value(std::string_view /*key*/, std::string_view /*name*/) {
    return no_registry();
}

/// There is no key.
bool user_registry_key_exists(std::string_view /*key*/) {
    return false;
}

/// There is no class.
std::string registry_class_default(std::string_view /*key*/) {
    return {};
}

#endif

}  // namespace dc
