// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <charconv>
#include <cstdint>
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

/// Appends a code point as UTF-8.
void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x110000) {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

/// Replaces the XML entities in an attribute value. An unknown entity stays as it is.
std::string unescape_xml(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '&') {
            out += text[i++];
            continue;
        }
        const std::size_t end = text.find(';', i);
        if (end == std::string_view::npos) {
            out += text.substr(i);
            break;
        }
        const std::string_view name = text.substr(i + 1, end - i - 1);
        if (name == "amp") {
            out += '&';
        } else if (name == "lt") {
            out += '<';
        } else if (name == "gt") {
            out += '>';
        } else if (name == "quot") {
            out += '"';
        } else if (name == "apos") {
            out += '\'';
        } else if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            const std::string_view digits = name.substr(hex ? 2 : 1);
            std::uint32_t cp = 0;
            const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), cp, hex ? 16 : 10);
            if (result.ec == std::errc() && result.ptr == digits.data() + digits.size()) {
                append_utf8(out, cp);
            } else {
                out += text.substr(i, end - i + 1);
            }
        } else {
            out += text.substr(i, end - i + 1);
        }
        i = end + 1;
    }
    return out;
}

/// Reads a whole number. Gives 0 when the text is not a number.
std::int64_t to_int(std::string_view text) {
    std::int64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc() ? value : 0;
}

/// Tells if a character is XML white space.
bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

}  // namespace

/// Escapes the XML special characters.
std::string escape_xml(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out += c; break;
        }
    }
    return out;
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
    std::size_t start = std::string_view::npos;
    for (std::size_t at = xml.find('<'); at != std::string_view::npos; at = xml.find('<', at + 1)) {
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
    std::size_t i = start;
    while (i < xml.size()) {
        while (i < xml.size() && is_space(xml[i])) {
            ++i;
        }
        if (i >= xml.size() || xml[i] == '/' || xml[i] == '>') {
            break;
        }
        const std::size_t eq = xml.find('=', i);
        if (eq == std::string_view::npos || eq + 1 >= xml.size()) {
            break;
        }
        std::string_view name = xml.substr(i, eq - i);
        while (!name.empty() && is_space(name.back())) {
            name.remove_suffix(1);
        }
        std::size_t q = eq + 1;
        while (q < xml.size() && is_space(xml[q])) {
            ++q;
        }
        if (q >= xml.size() || (xml[q] != '"' && xml[q] != '\'')) {
            break;
        }
        const char quote = xml[q];
        const std::size_t close = xml.find(quote, q + 1);
        if (close == std::string_view::npos) {
            break;
        }
        const std::string value = unescape_xml(xml.substr(q + 1, close - q - 1));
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
