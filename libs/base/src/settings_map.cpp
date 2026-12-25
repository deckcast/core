// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/settings_map.hpp>

namespace dc {

/// Adds an entry with its key.
SettingsMap& SettingsMap::add(std::string key, Entry entry) {
    entry.key = std::move(key);
    entries_.push_back(std::move(entry));
    return *this;
}

/// Reads all variables.
void SettingsMap::load(const Settings& from) const {
    for (const Entry& e : entries_) {
        e.load(from, e.key);
    }
}

/// Looks for keys that are not in the map first, then tests each value.
Result<void> SettingsMap::check(const Settings& from) const {
    for (const std::string& key : from.keys()) {
        // A name that has a dot in the file looks like a known key, but load() does not find it.
        const bool known = std::ranges::any_of(entries_, [&key](const Entry& e) { return e.key == key; });
        if (!known || !from.contains(key)) {
            return fail(ErrorCode::invalid_argument, "The setting \"" + key + "\" is not known.");
        }
    }
    for (const Entry& e : entries_) {
        if (from.contains(e.key) && !e.accepts(from, e.key)) {
            return fail(ErrorCode::invalid_argument, "The setting \"" + e.key + "\" must be " + e.need + ".");
        }
    }
    return {};
}

/// Writes all variables.
void SettingsMap::save(Settings& to) const {
    for (const Entry& e : entries_) {
        e.save(to, e.key);
    }
}

/// Gives all variables their defaults.
void SettingsMap::reset() const {
    for (const Entry& e : entries_) {
        e.reset();
    }
}

/// Copies the keys.
std::vector<std::string> SettingsMap::keys() const {
    std::vector<std::string> out;
    out.reserve(entries_.size());
    for (const Entry& e : entries_) {
        out.push_back(e.key);
    }
    return out;
}

/// Reads with both fallbacks: a value of the wrong type gives the fallback each time.
bool SettingsMap::get(const Settings& from, const std::string& key, bool& out) {
    const bool value = from.get_bool(key, false);
    if (value != from.get_bool(key, true)) {
        return false;
    }
    out = value;
    return true;
}

/// Reads with two fallbacks, as for a Boolean value.
bool SettingsMap::get(const Settings& from, const std::string& key, std::string& out) {
    std::string value = from.get_string(key, "");
    if (value.empty() && !from.get_string(key, "x").empty()) {
        return false;
    }
    out = std::move(value);
    return true;
}

/// Reads the text of the path.
bool SettingsMap::get(const Settings& from, const std::string& key, std::filesystem::path& out) {
    std::string text;
    if (!get(from, key, text)) {
        return false;
    }
    out = path_from_utf8(text);
    return true;
}

/// Writes a path as UTF-8 text.
void SettingsMap::put_path(Settings& to, const std::string& key, const std::filesystem::path& value) {
    to.set(key, path_to_utf8(value));
}

}  // namespace dc
