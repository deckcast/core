// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// MiniDisc titles: the group text in the disc title, the half-width character set and the size of
/// the titles in the title cells of the UTOC. See dub/clean-room/minidisc-format.md, sections 8.3 and 9.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::minidisc {

/// The number of characters in one title cell of UTOC sector 1.
inline constexpr s32 title_cell_chars = 7;

/// The number of title cells that a disc can use (slots 1 to 255).
inline constexpr s32 title_cell_count = 255;

/// A group of consecutive tracks with a name.
struct Group {
    s32 first{1};      ///< The first track of the group. Track numbers start at 1.
    s32 last{1};       ///< The last track of the group. It is not less than first.
    std::string name;  ///< The name of the group.
};

/// The disc title and the groups, as the device keeps them in one text.
struct DiscTitle {
    std::string title;          ///< The title of the disc, without the group text.
    std::vector<Group> groups;  ///< The groups in the order of the text.
};

/// Reads the text of a disc title. A text without "//" has no groups, and all of it is the
/// title. A text in the form "0;Title//1-5;Name//6;Name//" gives the title and the groups.
/// It fails with parse when the text starts as group text but a part is not valid.
[[nodiscard]] Result<DiscTitle> parse_disc_title(std::string_view text);

/// Makes the text of a disc title. Without groups, the text is the title only. With groups, the
/// text is "0;Title//" and one "first-last;Name//" part for each group ("n;Name//" for one track).
[[nodiscard]] std::string format_disc_title(const DiscTitle& title);

/// Checks the groups of a disc with track_count tracks. Each group must be in the tracks of the disc,
/// and two groups must not have a track in common. Names must not contain "//".
[[nodiscard]] Result<void> validate_groups(std::span<const Group> groups, s32 track_count);

/// Makes a half-width title from UTF-8 text. Letters with accents become the letter without the
/// accent, typographic quotes and dashes become ASCII, and other characters become "?". Control
/// characters are removed. The result has printable ASCII only.
[[nodiscard]] std::string half_width(std::string_view utf8);

/// Tells if a title has printable ASCII only, so that the device keeps it as it is.
[[nodiscard]] bool is_half_width(std::string_view text) noexcept;

/// Gives the number of title cells that a title of this length uses. An empty title uses no cell.
[[nodiscard]] constexpr s32 title_cells(usize length) noexcept {
    return static_cast<s32>((length + title_cell_chars - 1) / title_cell_chars);
}

/// The use of the title cells of a disc.
struct TitleBudget {
    s32 cells_used{0};    ///< The cells that the disc title and the track titles use.
    s32 cells_free{0};    ///< The cells that stay free. It is less than 0 when the titles do not fit.
    bool fits{true};      ///< The titles fit in the cells of the disc.
};

/// Calculates the title cells for a disc title text (with the group text) and the track titles.
[[nodiscard]] TitleBudget title_budget(std::string_view disc_title_text, std::span<const std::string> track_titles);

}  // namespace dc::minidisc
