// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/folders.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <cstdlib>

#if defined(_WIN32)
#include <cwchar>
#include <string>
#include <string_view>
#endif

namespace dc {

namespace {

#if defined(_WIN32)
/// Gives the UTF-16 value of an environment variable with an ASCII name, or no value.
std::optional<std::wstring> wide_environment(const char* name) {
    const std::string_view narrow(name);
    const std::wstring wide(narrow.begin(), narrow.end());
#if defined(_MSC_VER)
    wchar_t* buffer = nullptr;
    usize size = 0;
    if (_wdupenv_s(&buffer, &size, wide.c_str()) != 0 || buffer == nullptr) {
        return std::nullopt;
    }
    std::wstring value(buffer);
    std::free(buffer);
    return value;
#else
    const wchar_t* value = _wgetenv(wide.c_str());  // NOLINT(concurrency-mt-unsafe): read only.
    return value != nullptr ? std::optional<std::wstring>(value) : std::nullopt;
#endif
}
#endif

}  // namespace

/// Reads the wide value on Windows, so that a value with characters outside the code page is correct.
std::filesystem::path environment_path(const char* name) {
#if defined(_WIN32)
    // Read the wide value, so that a user name with characters outside the code page is correct.
    const auto value = wide_environment(name);
    return value ? std::filesystem::path(*value) : std::filesystem::path{};
#else
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read only.
    return value != nullptr ? std::filesystem::path(value) : std::filesystem::path{};
#endif
}

/// Uses USERPROFILE on Windows and HOME on other systems.
std::filesystem::path home_folder() {
#if defined(_WIN32)
    return environment_path("USERPROFILE");
#else
    return environment_path("HOME");
#endif
}

/// Reads the variable with the wide API on Windows, and converts it to UTF-8.
std::optional<std::string> environment_variable(const char* name) {
#if defined(_WIN32)
    const auto value = wide_environment(name);
    if (!value) {
        return std::nullopt;
    }
    return path_to_utf8(std::filesystem::path(*value));
#else
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read only.
    return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
#endif
}

/// Uses the platform location of user settings.
std::filesystem::path user_settings_folder() {
#if defined(_WIN32)
    const auto base = environment_path("APPDATA");
    return base.empty() ? base : base / "DeckCast";
#elif defined(__APPLE__)
    const auto home = home_folder();
    return home.empty() ? home : home / "Library" / "Application Support" / "DeckCast";
#else
    if (auto xdg = environment_path("XDG_CONFIG_HOME"); !xdg.empty() && xdg.is_absolute()) {
        return xdg / "deckcast";
    }
    const auto home = home_folder();
    return home.empty() ? home : home / ".config" / "deckcast";
#endif
}

/// Uses the platform location of user data.
std::filesystem::path user_data_folder() {
#if defined(_WIN32)
    auto base = environment_path("LOCALAPPDATA");
    if (base.empty()) {
        base = environment_path("APPDATA");  // Windows 9x and NT 4 have no LOCALAPPDATA.
    }
    return base.empty() ? base : base / "DeckCast";
#elif defined(__APPLE__)
    return user_settings_folder();
#else
    if (auto xdg = environment_path("XDG_DATA_HOME"); !xdg.empty() && xdg.is_absolute()) {
        return xdg / "deckcast";
    }
    const auto home = home_folder();
    return home.empty() ? home : home / ".local" / "share" / "deckcast";
#endif
}

/// Uses the platform location of settings for all users.
std::filesystem::path system_settings_folder() {
#if defined(_WIN32)
    const auto base = environment_path("ProgramData");
    return base.empty() ? base : base / "DeckCast";
#elif defined(__APPLE__)
    return std::filesystem::path("/Library/Application Support/DeckCast");
#else
    return std::filesystem::path("/etc/deckcast");
#endif
}

}  // namespace dc
