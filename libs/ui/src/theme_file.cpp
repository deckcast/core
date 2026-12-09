// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/theme_file.hpp>

#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

#include <deckcast/base/folders.hpp>

namespace dc::ui {

namespace {

/// Removes spaces and tabs at the start and the end of a text.
std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

/// Gives the value of one hex digit, or -1.
int hex_digit(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/// Gives the name of a product in lower case, for file names, for example "label".
std::string lower_name(Product product) {
    std::string name = to_string(product);
    for (char& c : name) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return name;
}

}  // namespace

/// Reads a color such as "#3A7", "#33AA77" or "#33AA77CC".
std::optional<Color> parse_color(std::string_view text) noexcept {
    text = trim(text);
    if (text.empty() || text.front() != '#') {
        return std::nullopt;
    }
    text.remove_prefix(1);
    std::array<int, 8> d{};
    if (text.size() != 3 && text.size() != 6 && text.size() != 8) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        d[i] = hex_digit(text[i]);
        if (d[i] < 0) {
            return std::nullopt;
        }
    }
    /// Makes a channel from two digits.
    const auto pair = [&d](std::size_t i) { return static_cast<std::uint8_t>(d[i] * 16 + d[i + 1]); };
    if (text.size() == 3) {
        return Color{static_cast<std::uint8_t>(d[0] * 17), static_cast<std::uint8_t>(d[1] * 17),
                     static_cast<std::uint8_t>(d[2] * 17), 255};
    }
    return Color{pair(0), pair(2), pair(4), text.size() == 8 ? pair(6) : std::uint8_t{255}};
}

/// Writes a color as "#RRGGBB" or "#RRGGBBAA".
std::string format_color(Color c) {
    std::array<char, 10> buffer{};
    if (c.a == 255) {
        std::snprintf(buffer.data(), buffer.size(), "#%02X%02X%02X", c.r, c.g, c.b);
    } else {
        std::snprintf(buffer.data(), buffer.size(), "#%02X%02X%02X%02X", c.r, c.g, c.b, c.a);
    }
    return buffer.data();
}

/// Reads the text of a theme color file, line by line.
ColorOverrides parse_theme_colors(std::string_view text, std::vector<ThemeFileProblem>* problems,
                                  const std::filesystem::path& file) {
    ColorOverrides out;
    std::optional<Mode> mode;
    int number = 0;
    /// Adds a problem of the current line.
    const auto problem = [&](std::string message) {
        if (problems != nullptr) {
            problems->push_back({file, number, std::move(message)});
        }
    };
    // Skip a UTF-8 byte order mark, which some Windows editors write.
    if (text.substr(0, 3) == "\xEF\xBB\xBF") {
        text.remove_prefix(3);
    }
    while (!text.empty()) {
        ++number;
        const std::size_t end = std::min(text.find('\n'), text.size());
        const std::string_view line = trim(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.empty() || line.front() == '#' || line.front() == ';') {
            continue;
        }
        if (line.front() == '[') {
            if (line == "[dark]") {
                mode = Mode::dark;
            } else if (line == "[light]") {
                mode = Mode::light;
            } else if (line == "[all]") {
                mode.reset();
            } else {
                mode.reset();
                problem("Unknown section " + std::string(line) + ". Use [dark], [light] or [all].");
            }
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            problem("The line has no \"=\". Write a line as \"token = #RRGGBB\".");
            continue;
        }
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view value = trim(line.substr(eq + 1));
        const auto token = color_token(key);
        if (!token) {
            problem("Unknown color token \"" + std::string(key) + "\".");
            continue;
        }
        const auto color = parse_color(value);
        if (!color) {
            problem("\"" + std::string(value) + "\" is not a color. Write #RGB, #RRGGBB or #RRGGBBAA.");
            continue;
        }
        out.set(*token, *color, mode);
    }
    return out;
}

/// Writes colors as the text of a theme color file.
std::string format_theme_colors(const ColorOverrides& colors) {
    std::string out =
        "# DeckCast theme colors. Write a line as \"token = #RRGGBB\".\n"
        "# Lines before a section are for both modes; [dark] and [light] are for one mode.\n";
    /// Writes the colors of one slot.
    const auto section = [&](std::optional<Mode> mode, const char* title) {
        std::string lines;
        for (std::size_t i = 0; i < color_token_count; ++i) {
            const auto token = static_cast<ColorToken>(i);
            if (const auto c = colors.stored(token, mode)) {
                lines += std::string(to_string(token)) + " = " + format_color(*c) + "\n";
            }
        }
        if (!lines.empty()) {
            out += title != nullptr ? std::string("\n") + title + "\n" + lines : lines;
        }
    };
    section(std::nullopt, nullptr);
    section(Mode::dark, "[dark]");
    section(Mode::light, "[light]");
    return out;
}

/// Reads a theme color file.
Result<ColorOverrides> read_theme_colors(const std::filesystem::path& file, std::vector<ThemeFileProblem>* problems) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::not_found, "There is no theme color file " + file.string());
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot read " + file.string());
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return parse_theme_colors(text, problems, file);
}

/// Writes a theme color file through a temporary file.
Result<void> write_theme_colors(const ColorOverrides& colors, const std::filesystem::path& file) {
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot make the folder " + file.parent_path().string() + ": " + ec.message());
        }
    }
    std::filesystem::path temp = file;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << format_theme_colors(colors);
        if (!out) {
            return fail(ErrorCode::io, "Cannot write " + temp.string());
        }
    }
    std::filesystem::rename(temp, file, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return fail(ErrorCode::io, "Cannot replace " + file.string());
    }
    return {};
}

/// Gives the theme color files of a product.
ThemeFiles theme_files(Product product) {
    ThemeFiles f;
    if (auto system = system_settings_folder(); !system.empty()) {
        f.system = system / "theme.ini";
    }
    if (auto user = user_settings_folder(); !user.empty()) {
        f.user = user / "theme.ini";
        f.user_app = user / ("theme-" + lower_name(product) + ".ini");
    }
    return f;
}

/// Loads the theme colors of an app from its files.
ThemeColors load_theme_colors(Product product, const ColorOverrides& app_colors) {
    const ThemeFiles f = theme_files(product);
    return load_theme_colors({f.system, f.user, f.user_app}, app_colors);
}

/// Loads the theme colors from files, from the lowest layer to the highest.
ThemeColors load_theme_colors(const std::vector<std::filesystem::path>& files, const ColorOverrides& app_colors) {
    ThemeColors out;
    out.colors = app_colors;
    for (const auto& file : files) {
        if (file.empty()) {
            continue;
        }
        auto layer = read_theme_colors(file, &out.problems);
        if (layer.ok()) {
            out.colors.merge(layer.value());
        } else if (layer.error().code != ErrorCode::not_found) {
            out.problems.push_back({file, 0, layer.error().message});
        }
    }
    return out;
}

}  // namespace dc::ui
