// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rules check of a DVD-Video project (Dub milestone 7, steps 1 and 2). It finds what makes a disc that does
/// not play (errors) and what a TV can cut off or a player can do badly (warnings). The limits come from the
/// mechanics sheet of the dub-re-dvda reference design and the DVD-Video limits: 36 buttons on a 4:3 page and 18 on
/// a widescreen page, chapters at least 1 s apart, 99 titles and 99 chapters in a title, text in the title safe area
/// and buttons in the action safe area.

#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>

#include <string>
#include <vector>

namespace dc::dvd {

/// How bad a problem is.
enum class Severity {
    warning,  ///< The disc plays, but something can look or work badly.
    error,    ///< The disc cannot be made, or it does not play as planned.
};

/// One problem of a project.
struct Issue {
    Severity severity{Severity::error};  ///< How bad it is.
    u64 part{0};                         ///< The id of the menu, title or playlist, or 0 for the project.
    u64 item{0};                         ///< The id of the menu item or chapter, or 0.
    std::string message;                 ///< The problem for people, for example "Chapter 3 is 0.5 s after chapter 2".
    /// Compares all fields.
    friend bool operator==(const Issue&, const Issue&) = default;
};

/// The most buttons on a 4:3 menu page.
inline constexpr usize kMaxButtonsStandard = 36;
/// The most buttons on a widescreen menu page.
inline constexpr usize kMaxButtonsWidescreen = 18;
/// The most titles (and playlists) on a disc.
inline constexpr usize kMaxTitles = 99;
/// The most chapters in a title.
inline constexpr usize kMaxChapters = 99;

/// Gives the most buttons on a page of a picture shape.
[[nodiscard]] usize max_buttons(Aspect aspect) noexcept;

/// Checks a project. The issues come in the order of the project: the project, the menus, the titles, then the
/// playlists. An empty list means that the project has no known problem.
[[nodiscard]] std::vector<Issue> check_project(const Project& project);

/// Tells if a list of issues has an error.
[[nodiscard]] bool has_errors(const std::vector<Issue>& issues) noexcept;

}  // namespace dc::dvd
