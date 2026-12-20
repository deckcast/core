// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The text view of DVD scripts (Dub milestone 7, step 8). Each line is one command:
///
///     r0 = 3                    set script register 0 (r0 to r13) to a number
///     r1 += r0                  add (also -=, *=, /=, %=, &=, |= and ^=)
///     r2 = random 6             a random number from 1 to 6
///     r3 = s8                   read system register 8 (s0 to s23)
///     go title 7                follow a link
///     if r0 == 2 go menu 1 page 2
///
/// The compare operations are ==, !=, >=, >, <=, < and & (a bit in common). The links are "menu ID [page N]" (N from
/// 1), "title ID", "chapter TITLE CHAPTER", "playlist ID", "script ID", "parent", "calling-menu", "previous-page",
/// "next-page", "loop" and "stop", with the ids of the project. An empty line and the text after "#" are left out.

#include <deckcast/base/result.hpp>
#include <deckcast/dvd/project.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace dc::dvd {

/// Writes a link as text, for example "menu 1 page 2".
[[nodiscard]] std::string link_to_text(const Link& link);

/// Reads a link from its text. Fails with ErrorCode::parse for text that is not a link.
[[nodiscard]] Result<Link> link_from_text(std::string_view text);

/// Writes a command as one line of text.
[[nodiscard]] std::string command_to_text(const ScriptCommand& command);

/// Writes the commands of a script, one line for each command.
[[nodiscard]] std::string script_to_text(const Script& script);

/// Reads the commands of a script from its text. Fails with ErrorCode::parse and the number of the bad line.
[[nodiscard]] Result<std::vector<ScriptCommand>> parse_script(std::string_view text);

}  // namespace dc::dvd
