// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The data of the About box of a program: the name, the version, the repository, the licence of the program,
/// and the third-party components with their licences.
///
/// The CMake function dc_add_about makes this data at build time from the vcpkg packages of the program. See
/// docs/about.md. The ui toolkit shows the data in dc::ui::AboutDialog. A command line program writes it with
/// format_about and format_notices.

#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// One third-party part of a program: a library, a font or a model.
struct AboutComponent {
    std::string name;         ///< The name, for example "taglib".
    std::string version;      ///< The version, for example "2.0.2". Empty when not known.
    std::string license;      ///< The SPDX licence expression, for example "LGPL-2.1-only OR MPL-1.1".
    std::string homepage;     ///< The web page of the project. Can be empty.
    std::string kind;         ///< "library", "font", "data" or "model".
    std::string_view notice;  ///< The copyright notice and the full licence text. Can be empty.
};

/// All the data of the About box of a program.
struct AboutInfo {
    std::string product;                     ///< The name of the program, for example "DeckCast Ripper".
    std::string version;                     ///< The version of the program, for example "0.1.0".
    std::string build;                       ///< The source revision, for example "51e67db". Can be empty.
    std::string description;                 ///< One line about the program.
    std::string copyright;                   ///< The copyright line of the program.
    std::string repository;                  ///< The URL of the source code repository.
    std::string license;                     ///< The SPDX licence of the program, for example "GPL-3.0-or-later".
    std::string_view license_text;           ///< The full licence text of the program.
    std::vector<AboutComponent> components;  ///< The third-party components, sorted by name.
};

/// Gives the version line, for example "Version 0.1.0 (51e67db)".
[[nodiscard]] std::string about_version_line(const AboutInfo& info);

/// Gives a short text for a command line --version option: the name, the version, the repository, the licence and
/// one line for each component.
[[nodiscard]] std::string format_about(const AboutInfo& info);

/// Gives the full notices text: the licence text of the program, then the notice of each component. A command line
/// --licenses option writes it. The "Copy all" button of the About box puts it on the clipboard.
[[nodiscard]] std::string format_notices(const AboutInfo& info);

}  // namespace dc
