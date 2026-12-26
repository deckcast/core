// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A table that connects the values of a program to their keys in a settings file.

#include <deckcast/base/result.hpp>
#include <deckcast/base/settings.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <concepts>
#include <filesystem>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace dc {

/// A number that a setting can have. Characters of text are integers in C++, but bool is not a number here.
template <class T>
concept SettingNumber = (std::integral<T> && !std::same_as<T, bool>) || std::floating_point<T>;

/// A value that a setting can have with no range.
template <class T>
concept SettingValue = std::same_as<T, bool> || std::same_as<T, std::string> || std::same_as<T, std::filesystem::path>;

/// An enumeration.
template <class E>
concept SettingEnum = std::is_enum_v<E>;

/// The smallest and the largest value that a setting can have. Both are permitted.
template <class T>
struct SettingRange {
    T low{std::numeric_limits<T>::lowest()};  ///< The smallest value.
    T high{std::numeric_limits<T>::max()};    ///< The largest value.
};

/// The text of one value of an enumeration in the settings file.
template <class E>
struct SettingName {
    std::string_view name;  ///< The text in the file, for example "smooth".
    E value;                ///< The value.
};

/// Connects variables to settings keys. Bind each variable one time; load, save and reset then use the same table,
/// so that a key, a limit or a default is in one place only. The value of a variable at bind time is its default.
///
/// A missing value, a value of a different type and a value outside the range give the default. The variables must
/// live longer than the map.
class SettingsMap {
public:
    /// Binds a variable that the overloads below do not limit: bool, std::string or std::filesystem::path.
    template <SettingValue T>
    SettingsMap& bind(std::string key, T& value) {
        return add(std::move(key), value, std::same_as<T, bool> ? "true or false" : "a text",
                   [](const T&) { return true; });
    }

    /// Binds a number. A value outside the range gives the default.
    template <SettingNumber T>
    SettingsMap& bind(std::string key, T& value, SettingRange<T> range = {}) {
        return add(std::move(key), value, need_of(range),
                   [range](const T& v) { return v >= range.low && v <= range.high; });
    }

    /// Binds an enumeration that the file keeps as text. A text that is not in names gives the default. The array of
    /// names must live longer than the map, so make it constexpr.
    template <SettingEnum E, usize N>
    SettingsMap& bind(std::string key, E& value, const SettingName<E> (&names)[N]) {
        const std::span<const SettingName<E>> table(names);
        Entry entry;
        entry.load = [&value, table, fallback = value](const Settings& from, const std::string& k) {
            const std::string text = from.get_string(k, "");
            value = fallback;
            for (const auto& n : table) {
                if (n.name == text) {
                    value = n.value;
                }
            }
        };
        entry.save = [&value, table](Settings& to, const std::string& k) {
            for (const auto& n : table) {
                if (n.value == value) {
                    to.set(k, n.name);
                    return;
                }
            }
        };
        entry.reset = [&value, fallback = value] { value = fallback; };
        entry.accepts = [table](const Settings& from, const std::string& k) {
            const std::string text = from.get_string(k, "");
            return std::ranges::any_of(table, [&text](const SettingName<E>& n) { return n.name == text; });
        };
        entry.need = "one of:";
        for (const auto& n : table) {
            entry.need += " \"" + std::string(n.name) + "\"";
        }
        return add(std::move(key), std::move(entry));
    }

    /// Reads all variables from settings.
    void load(const Settings& from) const;

    /// Finds the first mistake in settings, for a file that a person writes, for example the settings of a server. A
    /// key that the map does not have, a value of a different type and a value outside the range give
    /// ErrorCode::invalid_argument, with the key and the permitted values in the message. A missing key is correct.
    [[nodiscard]] Result<void> check(const Settings& from) const;

    /// Writes all variables into settings. Keys that the map does not have stay as they are.
    void save(Settings& to) const;

    /// Gives all variables their defaults.
    void reset() const;

    /// Gives the keys, in the order of the bind calls.
    [[nodiscard]] std::vector<std::string> keys() const;

private:
    /// The functions of one variable.
    struct Entry {
        std::string key;
        std::function<void(const Settings&, const std::string&)> load;
        std::function<void(Settings&, const std::string&)> save;
        std::function<void()> reset;
        std::function<bool(const Settings&, const std::string&)> accepts;  ///< Tells if load reads the value.
        std::string need;                                                  ///< The permitted values, for a message.
    };

    /// Describes the numbers of a range, for a message.
    template <SettingNumber T>
    static std::string need_of(const SettingRange<T>& range) {
        const std::string what = std::integral<T> ? "a whole number" : "a number";
        if (range.low == std::numeric_limits<T>::lowest() && range.high == std::numeric_limits<T>::max()) {
            return what;
        }
        return what + " from " + std::to_string(range.low) + " to " + std::to_string(range.high);
    }

    /// Adds a variable that a test function accepts or refuses after the read. need gives the permitted values.
    template <class T, class Accept>
    SettingsMap& add(std::string key, T& value, std::string need, Accept accept) {
        Entry entry;
        entry.load = [&value, accept, fallback = value](const Settings& from, const std::string& k) {
            T read = fallback;
            value = get(from, k, read) && accept(read) ? read : fallback;
        };
        entry.save = [&value](Settings& to, const std::string& k) { put(to, k, value); };
        entry.reset = [&value, fallback = value] { value = fallback; };
        entry.accepts = [accept](const Settings& from, const std::string& k) {
            T read{};
            return get(from, k, read) && accept(read);
        };
        entry.need = std::move(need);
        return add(std::move(key), std::move(entry));
    }

    /// Adds an entry with its key.
    SettingsMap& add(std::string key, Entry entry);

    /// Reads a Boolean value. Gives false when there is none of this type.
    static bool get(const Settings& from, const std::string& key, bool& out);
    /// Reads a text. Gives false when there is none.
    static bool get(const Settings& from, const std::string& key, std::string& out);
    /// Reads a path. Gives false when there is none.
    static bool get(const Settings& from, const std::string& key, std::filesystem::path& out);

    /// Reads a number. Gives false when there is none, or when it does not fit in the type.
    template <SettingNumber T>
    static bool get(const Settings& from, const std::string& key, T& out) {
        if (!from.contains(key)) {
            return false;
        }
        if constexpr (std::integral<T>) {
            // Two reads with different fallbacks tell a value of the wrong type from a value that equals a fallback.
            const s64 v = from.get_int(key, 0);
            if ((v == 0 && from.get_int(key, 1) != 0) || !std::in_range<T>(v)) {
                return false;
            }
            out = static_cast<T>(v);
        } else {
            const f64 v = from.get_double(key, 0.0);
            if (v == 0.0 && from.get_double(key, 1.0) != 0.0) {
                return false;
            }
            out = static_cast<T>(v);
        }
        return true;
    }

    /// Writes a value of any type that bind accepts.
    template <class T>
    static void put(Settings& to, const std::string& key, const T& value) {
        if constexpr (std::same_as<T, std::filesystem::path>) {
            put_path(to, key, value);
        } else if constexpr (std::same_as<T, bool>) {
            to.set(key, value);
        } else if constexpr (std::integral<T>) {
            to.set(key, static_cast<s64>(value));
        } else if constexpr (std::floating_point<T>) {
            to.set(key, static_cast<f64>(value));
        } else {
            to.set(key, std::string_view(value));
        }
    }

    /// Writes a path as UTF-8 text.
    static void put_path(Settings& to, const std::string& key, const std::filesystem::path& value);

    std::vector<Entry> entries_;
};

}  // namespace dc
