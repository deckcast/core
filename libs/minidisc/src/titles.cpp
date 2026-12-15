// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/titles.hpp>

#include <algorithm>
#include <charconv>
#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

/// The separator between the parts of the group text.
constexpr std::string_view group_separator = "//";

/// Reads a track number of the group text. It fails when the text is not a number from 1 to 255.
Result<s32> parse_track_number(std::string_view text) {
    s32 value = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (text.empty() || ec != std::errc{} || ptr != end || value < 1 || value > 255) {
        return fail(ErrorCode::parse,
                    "The group text has a track number that is not valid: \"" + std::string(text) + "\".");
    }
    return value;
}

/// Reads one "range;name" part of the group text into a group.
Result<Group> parse_group(std::string_view part) {
    const auto semicolon = part.find(';');
    if (semicolon == std::string_view::npos) {
        return fail(ErrorCode::parse, "A group has no \";\": \"" + std::string(part) + "\".");
    }
    const std::string_view range = part.substr(0, semicolon);
    Group group;
    group.name = std::string(part.substr(semicolon + 1));
    const auto dash = range.find('-');
    auto first = parse_track_number(range.substr(0, dash));
    if (!first) {
        return first.error();
    }
    group.first = first.value();
    group.last = group.first;
    if (dash != std::string_view::npos) {
        auto last = parse_track_number(range.substr(dash + 1));
        if (!last) {
            return last.error();
        }
        group.last = last.value();
    }
    if (group.last < group.first) {
        return fail(ErrorCode::parse, "A group ends before it starts: \"" + std::string(range) + "\".");
    }
    return group;
}

/// Gives the ASCII form of one Unicode code point for a half-width title, or 0 to remove it.
char ascii_for(char32_t cp) {
    if (cp >= 0x20 && cp <= 0x7E) {
        return static_cast<char>(cp);
    }
    if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0)) {
        return 0;  // Control characters.
    }
    struct Fold {
        char32_t from;
        char32_t to;
        char ascii;
    };
    // Ranges of Latin-1 Supplement and Latin Extended-A letters, with the base letter.
    static constexpr Fold folds[] = {
        {0xC0, 0xC5, 'A'},     {0xC7, 0xC7, 'C'},     {0xC8, 0xCB, 'E'},     {0xCC, 0xCF, 'I'},
        {0xD0, 0xD0, 'D'},     {0xD1, 0xD1, 'N'},     {0xD2, 0xD6, 'O'},     {0xD8, 0xD8, 'O'},
        {0xD9, 0xDC, 'U'},     {0xDD, 0xDD, 'Y'},     {0xE0, 0xE5, 'a'},     {0xE7, 0xE7, 'c'},
        {0xE8, 0xEB, 'e'},     {0xEC, 0xEF, 'i'},     {0xF0, 0xF0, 'd'},     {0xF1, 0xF1, 'n'},
        {0xF2, 0xF6, 'o'},     {0xF8, 0xF8, 'o'},     {0xF9, 0xFC, 'u'},     {0xFD, 0xFD, 'y'},
        {0xFF, 0xFF, 'y'},     {0xD7, 0xD7, 'x'},     {0xA0, 0xA0, ' '},     {0x2018, 0x201B, '\''},
        {0x201C, 0x201F, '"'}, {0x2010, 0x2015, '-'}, {0x2212, 0x2212, '-'}, {0x2026, 0x2026, '.'},
        {0x0141, 0x0141, 'L'}, {0x0142, 0x0142, 'l'}, {0x0152, 0x0152, 'O'}, {0x0153, 0x0153, 'o'},
    };
    for (const Fold& fold : folds) {
        if (cp >= fold.from && cp <= fold.to) {
            return fold.ascii;
        }
    }
    if (cp >= 0x0100 && cp <= 0x017F) {
        // Latin Extended-A: pairs of capital and small letters. Use the base letter of each block.
        static constexpr char base[] =
            "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUu"
            "UuUuUuUuUuWwYyYZzZzZzs";
        const auto index = static_cast<usize>(cp - 0x0100);
        if (index < sizeof(base) - 1) {
            return base[index];
        }
    }
    if (cp == 0xDF) {
        return 's';
    }
    return '?';
}

/// Reads one UTF-8 code point at pos and moves pos after it. A byte that is not valid UTF-8 gives U+FFFD.
char32_t next_code_point(std::string_view text, usize& pos) {
    const auto lead = static_cast<u8>(text[pos]);
    s32 extra = 0;
    char32_t cp = 0;
    if (lead < 0x80) {
        ++pos;
        return lead;
    }
    if ((lead & 0xE0) == 0xC0) {
        extra = 1;
        cp = lead & 0x1F;
    } else if ((lead & 0xF0) == 0xE0) {
        extra = 2;
        cp = lead & 0x0F;
    } else if ((lead & 0xF8) == 0xF0) {
        extra = 3;
        cp = lead & 0x07;
    } else {
        ++pos;
        return 0xFFFD;
    }
    if (pos + static_cast<usize>(extra) >= text.size()) {
        pos = text.size();
        return 0xFFFD;
    }
    for (s32 i = 1; i <= extra; ++i) {
        const auto byte = static_cast<u8>(text[pos + static_cast<usize>(i)]);
        if ((byte & 0xC0) != 0x80) {
            ++pos;
            return 0xFFFD;
        }
        cp = (cp << 6) | (byte & 0x3F);
    }
    pos += static_cast<usize>(extra) + 1;
    return cp;
}

}  // namespace

/// Reads the text of a disc title.
Result<DiscTitle> parse_disc_title(std::string_view text) {
    DiscTitle result;
    if (text.find(group_separator) == std::string_view::npos) {
        result.title = std::string(text);
        return result;
    }
    usize pos = 0;
    bool first_part = true;
    while (pos < text.size()) {
        auto end = text.find(group_separator, pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const std::string_view part = text.substr(pos, end - pos);
        pos = std::min(text.size(), end + group_separator.size());
        if (part.empty()) {
            continue;
        }
        if (first_part && part.starts_with("0;")) {
            result.title = std::string(part.substr(2));
        } else if (first_part && part.find(';') == std::string_view::npos) {
            result.title = std::string(part);  // A title without the "0;" prefix.
        } else {
            auto group = parse_group(part);
            if (!group) {
                return group.error();
            }
            result.groups.push_back(std::move(group).value());
        }
        first_part = false;
    }
    return result;
}

/// Makes the text of a disc title.
std::string format_disc_title(const DiscTitle& title) {
    if (title.groups.empty()) {
        return title.title;
    }
    std::string text = "0;" + title.title + std::string(group_separator);
    for (const Group& group : title.groups) {
        text += std::to_string(group.first);
        if (group.last != group.first) {
            text += '-';
            text += std::to_string(group.last);
        }
        text += ';';
        text += group.name;
        text += group_separator;
    }
    return text;
}

/// Checks the groups of a disc with track_count tracks.
Result<void> validate_groups(std::span<const Group> groups, s32 track_count) {
    std::vector<bool> used(static_cast<usize>(std::max(track_count, 0)) + 1, false);
    for (const Group& group : groups) {
        if (group.first < 1 || group.last < group.first || group.last > track_count) {
            return fail(ErrorCode::invalid_argument, "The group \"" + group.name + "\" is not in the tracks 1 to " +
                                                         std::to_string(track_count) + ".");
        }
        if (group.name.find(group_separator) != std::string::npos) {
            return fail(ErrorCode::invalid_argument,
                        "The name of a group must not contain \"//\": \"" + group.name + "\".");
        }
        for (s32 track = group.first; track <= group.last; ++track) {
            if (used[static_cast<usize>(track)]) {
                return fail(ErrorCode::invalid_argument,
                            "Track " + std::to_string(track) + " is in more than one group.");
            }
            used[static_cast<usize>(track)] = true;
        }
    }
    return {};
}

/// Makes a half-width title from UTF-8 text.
std::string half_width(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    usize pos = 0;
    while (pos < utf8.size()) {
        const char32_t cp = next_code_point(utf8, pos);
        if (const char c = ascii_for(cp); c != 0) {
            out += c;
        }
    }
    return out;
}

/// Tells if a title has printable ASCII only, so that the device keeps it as it is.
bool is_half_width(std::string_view text) noexcept {
    return std::all_of(text.begin(), text.end(), [](char c) { return c >= 0x20 && c <= 0x7E; });
}

/// Calculates the title cells for a disc title text (with the group text) and the track titles.
TitleBudget title_budget(std::string_view disc_title_text, std::span<const std::string> track_titles) {
    TitleBudget budget;
    budget.cells_used = title_cells(disc_title_text.size());
    for (const std::string& title : track_titles) {
        budget.cells_used += title_cells(title.size());
    }
    budget.cells_free = title_cell_count - budget.cells_used;
    budget.fits = budget.cells_free >= 0;
    return budget;
}

}  // namespace dc::minidisc
