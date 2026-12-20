// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>

#include <deckcast/base/text.hpp>

namespace dc {

/// Makes a file system path from UTF-8 text.
std::filesystem::path path_from_utf8(std::string_view utf8) {
    const std::u8string text(utf8.begin(), utf8.end());
    return std::filesystem::path(text);
}

/// Gives a file system path as UTF-8 text.
std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

/// Converts the extension to UTF-8, then changes the ASCII capitals in place.
std::string lower_extension(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    for (char& c : ext) {
        c = text::ascii_lower(c);
    }
    return ext;
}

}  // namespace dc
