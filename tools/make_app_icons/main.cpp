// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_make_app_icons: writes the .ico, .icns and hicolor PNG files of the app icons.
//
// Usage: dc_make_app_icons <folder> [product...]
// Without products, the tool writes the icons of the DeckCast symbol and of all the products. A product is a name
// such as "air" or "deckcast-label". The files go into <folder>/<name>, for example <folder>/deckcast-air.

#include <array>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vector>

#include <deckcast/ui/app_icon.hpp>
#include <deckcast/ui/brand.hpp>

namespace {

using dc::ui::Mark;

/// The marks that have an app icon. Core is a library, not a program, thus it has none.
constexpr std::array<Mark, 8> kProgramMarks{Mark::deckcast, Mark::air, Mark::floor, Mark::dub,
                                            Mark::label,    Mark::vox, Mark::roll,  Mark::keep};

/// Finds the mark of a product argument. "deckcast" alone gives the DeckCast symbol.
std::optional<Mark> parse_mark(std::string_view arg) {
    if (arg == "deckcast") {
        return Mark::deckcast;
    }
    return dc::ui::mark_for_name(arg);
}

}  // namespace

/// Writes the icon files of the marks on the command line, or of all the program marks.
int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: %s <folder> [product...]\n", argv[0]);
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    std::vector<Mark> marks;
    for (int i = 2; i < argc; ++i) {
        const auto mark = parse_mark(argv[i]);
        if (!mark.has_value() || *mark == Mark::core) {
            std::fprintf(stderr, "%s is not a DeckCast program name\n", argv[i]);
            return 2;
        }
        marks.push_back(*mark);
    }
    if (marks.empty()) {
        marks.assign(kProgramMarks.begin(), kProgramMarks.end());
    }
    for (const Mark mark : marks) {
        if (auto r = dc::ui::write_app_icons(mark, folder); !r.ok()) {
            std::fprintf(stderr, "%s\n", r.error().message.c_str());
            return 1;
        }
        std::printf("%s\n", (folder / dc::ui::app_icon_name(mark)).string().c_str());
    }
    return 0;
}
