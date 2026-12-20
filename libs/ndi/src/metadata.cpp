// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <charconv>
#include <cstdint>
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ndi/metadata.hpp>
#include <string>

namespace dc::ndi {

namespace {

/// The name of the element.
constexpr std::string_view element = "deckcast_now_playing";

/// Appends one attribute with an escaped value.
void add_attribute(std::string& out, std::string_view name, std::string_view value) {
    out += ' ';
    out += name;
    out += "=\"";
    out += escape_xml(value);
    out += '"';
}

using text::xml_unescape;

/// Reads a whole number. Gives 0 when the text is not a number.
s64 to_int(std::string_view text) {
    s64 value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc() ? value : 0;
}

/// Tells if a character is XML white space.
bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

}  // namespace

/// Escapes the XML special characters, with xml_escape() of dc_base.
std::string escape_xml(std::string_view text) {
    return text::xml_escape(text);
}

/// Writes the now-playing element.
std::string now_playing_xml(const NowPlaying& track) {
    std::string out = "<";
    out += element;
    add_attribute(out, "title", track.title);
    add_attribute(out, "artist", track.artist);
    if (!track.album.empty()) {
        add_attribute(out, "album", track.album);
    }
    add_attribute(out, "duration_ms", std::to_string(track.duration_ms));
    add_attribute(out, "position_ms", std::to_string(track.position_ms));
    if (!track.artwork_url.empty()) {
        add_attribute(out, "artwork_url", track.artwork_url);
    }
    out += "/>";
    return out;
}

/// Reads the attributes of the now-playing element.
std::optional<NowPlaying> parse_now_playing(std::string_view xml) {
    usize start = std::string_view::npos;
    for (usize at = xml.find('<'); at != std::string_view::npos; at = xml.find('<', at + 1)) {
        const std::string_view rest = xml.substr(at + 1);
        if (rest.substr(0, element.size()) == element &&
            (rest.size() == element.size() || is_space(rest[element.size()]) || rest[element.size()] == '/' ||
             rest[element.size()] == '>')) {
            start = at + 1 + element.size();
            break;
        }
    }
    if (start == std::string_view::npos) {
        return std::nullopt;
    }
    NowPlaying track;
    usize i = start;
    while (i < xml.size()) {
        while (i < xml.size() && is_space(xml[i])) {
            ++i;
        }
        if (i >= xml.size() || xml[i] == '/' || xml[i] == '>') {
            break;
        }
        const usize eq = xml.find('=', i);
        if (eq == std::string_view::npos || eq + 1 >= xml.size()) {
            break;
        }
        std::string_view name = xml.substr(i, eq - i);
        while (!name.empty() && is_space(name.back())) {
            name.remove_suffix(1);
        }
        usize q = eq + 1;
        while (q < xml.size() && is_space(xml[q])) {
            ++q;
        }
        if (q >= xml.size() || (xml[q] != '"' && xml[q] != '\'')) {
            break;
        }
        const char quote = xml[q];
        const usize close = xml.find(quote, q + 1);
        if (close == std::string_view::npos) {
            break;
        }
        const std::string value = xml_unescape(xml.substr(q + 1, close - q - 1));
        if (name == "title") {
            track.title = value;
        } else if (name == "artist") {
            track.artist = value;
        } else if (name == "album") {
            track.album = value;
        } else if (name == "duration_ms") {
            track.duration_ms = to_int(value);
        } else if (name == "position_ms") {
            track.position_ms = to_int(value);
        } else if (name == "artwork_url") {
            track.artwork_url = value;
        }
        i = close + 1;
    }
    return track;
}

}  // namespace dc::ndi
