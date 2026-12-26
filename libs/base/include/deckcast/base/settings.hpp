// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Settings kept in a JSON file. Keys use dots for nesting, for example "audio.buffer_ms".

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// A tree of named values that the application can load from and save to a JSON file.
class Settings {
public:
    /// Makes empty settings.
    Settings();

    /// Releases the settings.
    ~Settings();

    /// Makes a copy of other.
    Settings(const Settings& other);

    /// Replaces these settings with a copy of other.
    Settings& operator=(const Settings& other);

    /// Moves other into new settings.
    Settings(Settings&& other) noexcept;

    /// Moves other into these settings.
    Settings& operator=(Settings&& other) noexcept;

    /// Reads settings from JSON text.
    [[nodiscard]] static Result<Settings> parse(std::string_view json);

    /// Reads settings from a JSON file.
    [[nodiscard]] static Result<Settings> load(const std::filesystem::path& file);

    /// Writes the settings to a JSON file. It writes a temporary file first, then renames it.
    [[nodiscard]] Result<void> save(const std::filesystem::path& file) const;

    /// Gives the settings as JSON text with an indent of 2 spaces.
    [[nodiscard]] std::string to_json() const;

    /// Tells if a value exists at the key.
    [[nodiscard]] bool contains(std::string_view key) const;

    /// Gives the dotted keys of all the values, in alphabetic order. An empty object counts as a value.
    [[nodiscard]] std::vector<std::string> keys() const;

    /// Gives the Boolean value at the key, or the fallback when it is missing or of a different type.
    [[nodiscard]] bool get_bool(std::string_view key, bool fallback) const;

    /// Gives the integer value at the key, or the fallback when it is missing or of a different type.
    [[nodiscard]] s64 get_int(std::string_view key, s64 fallback) const;

    /// Gives the number at the key, or the fallback when it is missing or of a different type.
    [[nodiscard]] f64 get_double(std::string_view key, f64 fallback) const;

    /// Gives the text at the key, or the fallback when it is missing or of a different type.
    [[nodiscard]] std::string get_string(std::string_view key, std::string_view fallback) const;

    /// Sets a Boolean value. Missing parent objects are made.
    void set(std::string_view key, bool value);

    /// Sets an integer value. Missing parent objects are made.
    void set(std::string_view key, s64 value);

    /// Sets an integer value. Missing parent objects are made.
    void set(std::string_view key, int value) { set(key, static_cast<s64>(value)); }

    /// Sets a number. Missing parent objects are made.
    void set(std::string_view key, f64 value);

    /// Sets a text value. Missing parent objects are made.
    void set(std::string_view key, std::string_view value);

    /// Sets a text value. Missing parent objects are made.
    void set(std::string_view key, const char* value) { set(key, std::string_view(value)); }

    /// Removes the value at the key. Returns false when there was no value.
    bool remove(std::string_view key);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dc
