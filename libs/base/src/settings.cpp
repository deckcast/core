// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/settings.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>
#include <system_error>
#include <vector>

namespace dc {

using Json = nlohmann::json;

struct Settings::Impl {
    Json root = Json::object();
};

namespace {

/// Splits a dotted key into its parts. Returns an empty list for an empty key or an empty part.
std::vector<std::string> split_key(std::string_view key) {
    std::vector<std::string> parts;
    usize start = 0;
    while (start <= key.size()) {
        const usize dot = key.find('.', start);
        const usize end = dot == std::string_view::npos ? key.size() : dot;
        if (end == start) {
            return {};
        }
        parts.emplace_back(key.substr(start, end - start));
        if (dot == std::string_view::npos) {
            break;
        }
        start = dot + 1;
    }
    return parts;
}

/// Finds the value at a dotted key. Returns nullptr when it does not exist.
const Json* find(const Json& root, std::string_view key) {
    const std::vector<std::string> parts = split_key(key);
    if (parts.empty()) {
        return nullptr;
    }
    const Json* node = &root;
    for (const std::string& part : parts) {
        if (!node->is_object()) {
            return nullptr;
        }
        const auto it = node->find(part);
        if (it == node->end()) {
            return nullptr;
        }
        node = &*it;
    }
    return node;
}

/// Gives the value at a dotted key, and makes missing parent objects.
/// Returns nullptr when the key is not valid.
Json* make(Json& root, std::string_view key) {
    const std::vector<std::string> parts = split_key(key);
    if (parts.empty()) {
        return nullptr;
    }
    Json* node = &root;
    for (const std::string& part : parts) {
        if (!node->is_object()) {
            *node = Json::object();
        }
        node = &(*node)[part];
    }
    return node;
}

/// Adds the dotted keys of the values below a node. prefix is the key of the node.
void collect_keys(const Json& node, const std::string& prefix, std::vector<std::string>& out) {
    for (const auto& [name, value] : node.items()) {
        std::string key = prefix.empty() ? name : prefix + '.' + name;
        if (value.is_object() && !value.empty()) {
            collect_keys(value, key, out);
        } else {
            out.push_back(std::move(key));
        }
    }
}

}  // namespace

/// Makes empty settings.
Settings::Settings() : impl_(std::make_unique<Impl>()) {}

/// Releases the settings.
Settings::~Settings() = default;

/// Makes a copy of other.
Settings::Settings(const Settings& other) : impl_(std::make_unique<Impl>(*other.impl_)) {}

/// Replaces these settings with a copy of other.
Settings& Settings::operator=(const Settings& other) {
    if (this != &other) {
        impl_ = std::make_unique<Impl>(*other.impl_);
    }
    return *this;
}

/// Moves other into new settings.
Settings::Settings(Settings&& other) noexcept = default;

/// Moves other into these settings.
Settings& Settings::operator=(Settings&& other) noexcept = default;

/// Reads settings from JSON text.
Result<Settings> Settings::parse(std::string_view json) {
    Json root = Json::parse(json.begin(), json.end(), nullptr, false);
    if (root.is_discarded()) {
        return fail(ErrorCode::parse, "The settings text is not valid JSON.");
    }
    if (!root.is_object()) {
        return fail(ErrorCode::parse, "The settings text must be a JSON object.");
    }
    Settings settings;
    settings.impl_->root = std::move(root);
    return settings;
}

/// Reads settings from a JSON file.
Result<Settings> Settings::load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open settings file " + path_to_utf8(file) + ".");
    }
    std::ostringstream text;
    text << in.rdbuf();
    return parse(text.str());
}

/// Writes the settings to a JSON file. It writes a temporary file first, then renames it.
Result<void> Settings::save(const std::filesystem::path& file) const {
    if (!write_file_atomic(file, to_json() + '\n')) {
        return fail(ErrorCode::io, "Cannot write settings file " + path_to_utf8(file) + ".");
    }
    return {};
}

/// Gives the settings as JSON text with an indent of 2 spaces.
std::string Settings::to_json() const {
    return impl_->root.dump(2);
}

/// Tells if a value exists at the key.
bool Settings::contains(std::string_view key) const {
    return find(impl_->root, key) != nullptr;
}

/// Walks the tree.
std::vector<std::string> Settings::keys() const {
    std::vector<std::string> out;
    collect_keys(impl_->root, {}, out);
    return out;
}

/// Gives the Boolean value at the key, or the fallback.
bool Settings::get_bool(std::string_view key, bool fallback) const {
    const Json* value = find(impl_->root, key);
    return value != nullptr && value->is_boolean() ? value->get<bool>() : fallback;
}

/// Gives the integer value at the key, or the fallback.
s64 Settings::get_int(std::string_view key, s64 fallback) const {
    const Json* value = find(impl_->root, key);
    return value != nullptr && value->is_number_integer() ? value->get<s64>() : fallback;
}

/// Gives the number at the key, or the fallback. Integers are converted to double.
f64 Settings::get_double(std::string_view key, f64 fallback) const {
    const Json* value = find(impl_->root, key);
    return value != nullptr && value->is_number() ? value->get<f64>() : fallback;
}

/// Gives the text at the key, or the fallback.
std::string Settings::get_string(std::string_view key, std::string_view fallback) const {
    const Json* value = find(impl_->root, key);
    return value != nullptr && value->is_string() ? value->get<std::string>() : std::string(fallback);
}

/// Sets a Boolean value. Missing parent objects are made.
void Settings::set(std::string_view key, bool value) {
    if (Json* node = make(impl_->root, key)) {
        *node = value;
    }
}

/// Sets an integer value. Missing parent objects are made.
void Settings::set(std::string_view key, s64 value) {
    if (Json* node = make(impl_->root, key)) {
        *node = value;
    }
}

/// Sets a number. Missing parent objects are made.
void Settings::set(std::string_view key, f64 value) {
    if (Json* node = make(impl_->root, key)) {
        *node = value;
    }
}

/// Sets a text value. Missing parent objects are made.
void Settings::set(std::string_view key, std::string_view value) {
    if (Json* node = make(impl_->root, key)) {
        *node = std::string(value);
    }
}

/// Removes the value at the key. Returns false when there was no value.
bool Settings::remove(std::string_view key) {
    const std::vector<std::string> parts = split_key(key);
    if (parts.empty()) {
        return false;
    }
    Json* parent = &impl_->root;
    for (usize i = 0; i + 1 < parts.size(); ++i) {
        if (!parent->is_object() || !parent->contains(parts[i])) {
            return false;
        }
        parent = &(*parent)[parts[i]];
    }
    return parent->is_object() && parent->erase(parts.back()) > 0;
}

}  // namespace dc
