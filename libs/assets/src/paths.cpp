// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/paths.hpp>
#include <deckcast/base/path.hpp>

#include <array>
#include <cctype>
#include <cstdint>
#include <optional>

namespace dc::assets {

namespace {

/// Gives the number of code points of UTF-8 text, or no value when the text is not valid UTF-8.
/// Overlong forms, surrogates and values above U+10FFFF are not valid.
std::optional<std::size_t> utf8_length(std::string_view text) noexcept {
    std::size_t count = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t extra = 0;
        std::uint32_t value = 0;
        if (lead < 0x80U) {
            value = lead;
        } else if ((lead & 0xE0U) == 0xC0U) {
            extra = 1;
            value = lead & 0x1FU;
        } else if ((lead & 0xF0U) == 0xE0U) {
            extra = 2;
            value = lead & 0x0FU;
        } else if ((lead & 0xF8U) == 0xF0U) {
            extra = 3;
            value = lead & 0x07U;
        } else {
            return std::nullopt;
        }
        if (i + extra >= text.size() && extra > 0) {
            return std::nullopt;
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0U) != 0x80U) {
                return std::nullopt;
            }
            value = (value << 6U) | (next & 0x3FU);
        }
        constexpr std::array<std::uint32_t, 4> minimum = {0, 0x80, 0x800, 0x10000};
        if (value < minimum[extra] || value > 0x10FFFFU || (value >= 0xD800U && value <= 0xDFFFU)) {
            return std::nullopt;
        }
        i += extra + 1;
        ++count;
    }
    return count;
}

/// Tells if the text has a control character (0x00 to 0x1F, or 0x7F).
bool has_control(std::string_view text) noexcept {
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20U || u == 0x7FU) {
            return true;
        }
    }
    return false;
}

/// Gives an invalid_argument error with the path in the message.
Error bad_path(std::string_view path, std::string_view why) {
    return Error{ErrorCode::invalid_argument,
                 "The relative path \"" + std::string(path) + "\" is not correct: " + std::string(why) + "."};
}

/// Gives text in upper case, for ASCII letters only.
std::string ascii_upper(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Tells if a name, without its extension, is a device name of Windows.
bool is_device_name(std::string_view name) {
    const std::size_t dot = name.find('.');
    std::string base = ascii_upper(name.substr(0, dot));
    while (!base.empty() && base.back() == ' ') {
        base.pop_back();
    }
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL") {
        return true;
    }
    if (base.size() == 4 && (base.starts_with("COM") || base.starts_with("LPT")) && base[3] >= '1' && base[3] <= '9') {
        return true;
    }
    return false;
}

/// Gives a path with "/" separators, as UTF-8.
std::string generic_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

}  // namespace

/// Changes "\" to "/", removes "." names and empty names, then checks the rules of section 4.
Result<std::string> normalize_rel_path(std::string_view path) {
    if (path.empty()) {
        return bad_path(path, "it is empty");
    }
    if (!utf8_length(path)) {
        return bad_path(path, "it is not UTF-8");
    }
    if (has_control(path)) {
        return bad_path(path, "it has a control character");
    }
    std::string text(path);
    for (char& c : text) {
        if (c == '\\') {
            c = '/';
        }
    }
    if (text.front() == '/') {
        return bad_path(path, "it starts with a separator");
    }
    if (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) != 0 && text[1] == ':') {
        return bad_path(path, "it has a drive letter");
    }
    if (text.find("://") != std::string::npos) {
        return bad_path(path, "it is a URL");
    }
    std::string out;
    out.reserve(text.size());
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('/', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string_view name(text.data() + start, end - start);
        start = end + 1;
        if (name.empty() || name == ".") {
            continue;
        }
        if (name == "..") {
            return bad_path(path, "it has a \"..\" name");
        }
        if (name.size() > max_name_bytes) {
            return bad_path(path, "a name has more than 255 bytes");
        }
        if (!out.empty()) {
            out += '/';
        }
        out += name;
    }
    if (out.empty()) {
        return bad_path(path, "it has no name");
    }
    if (utf8_length(out).value_or(0) > max_rel_path_chars) {
        return bad_path(path, "it has more than 400 characters");
    }
    return out;
}

/// A path is valid when its normal form is the same text.
bool is_valid_rel_path(std::string_view path) {
    auto normal = normalize_rel_path(path);
    return normal.ok() && normal.value() == path;
}

/// Checks each name for the characters, the end characters and the device names of Windows.
std::vector<std::string> portable_problems(std::string_view rel_path) {
    std::vector<std::string> problems;
    std::size_t start = 0;
    while (start <= rel_path.size()) {
        std::size_t end = rel_path.find('/', start);
        if (end == std::string_view::npos) {
            end = rel_path.size();
        }
        const std::string_view name = rel_path.substr(start, end - start);
        start = end + 1;
        if (name.empty()) {
            continue;
        }
        const std::string quoted = "\"" + std::string(name) + "\"";
        if (name.find_first_of("<>:\"|?*") != std::string_view::npos) {
            problems.push_back("The name " + quoted + " has a character that Windows does not permit.");
        }
        if (name.back() == ' ' || name.back() == '.') {
            problems.push_back("The name " + quoted + " ends with a space or a full stop.");
        }
        if (is_device_name(name)) {
            problems.push_back("The name " + quoted + " is a device name of Windows.");
        }
    }
    return problems;
}

/// Appends the relative path to the root and uses the separator of the system.
std::filesystem::path join_root(std::string_view root, std::string_view rel_path) {
    std::filesystem::path out = path_from_utf8(root);
    out /= path_from_utf8(rel_path);
    out.make_preferred();
    return out;
}

/// Compares the generic forms of the normal paths, then makes the rest normal.
Result<std::string> relative_to_root(const std::filesystem::path& root, const std::filesystem::path& file) {
    std::string root_text = generic_utf8(root.lexically_normal());
    const std::string file_text = generic_utf8(file.lexically_normal());
    if (root_text.empty()) {
        return Error{ErrorCode::invalid_argument, "The root is empty."};
    }
    if (root_text.back() != '/') {
        root_text += '/';
    }
    if (file_text.size() <= root_text.size() || !file_text.starts_with(root_text)) {
        return Error{ErrorCode::not_found, "The file \"" + file_text + "\" is not below \"" + root_text + "\"."};
    }
    return normalize_rel_path(std::string_view(file_text).substr(root_text.size()));
}

}  // namespace dc::assets
