// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/m3u.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <cmath>
#include <span>

#include "byte_io.hpp"
#include "text_util.hpp"

namespace dc::formats {
namespace {

/// Parses a non-negative decimal number such as "123" or "4.5". It does not use the locale.
std::optional<f64> parse_seconds(std::string_view text) noexcept {
    if (text.empty()) {
        return std::nullopt;
    }
    f64 value = 0.0;
    f64 scale = 0.0;  // 0 before the decimal point, then 0.1, 0.01 and so on.
    bool digits = false;
    for (const char c : text) {
        if (c == '.' && scale == 0.0) {
            scale = 0.1;
        } else if (c >= '0' && c <= '9') {
            digits = true;
            if (scale == 0.0) {
                value = value * 10.0 + (c - '0');
            } else {
                value += (c - '0') * scale;
                scale /= 10.0;
            }
        } else {
            return std::nullopt;
        }
    }
    return digits ? std::optional<f64>(value) : std::nullopt;
}

/// Parses the text after "#EXTINF:" into a duration and a title.
/// The form is "<seconds>[ key="value"...],<title>". A comma inside quotes is not the separator.
void parse_extinf(std::string_view text, PlaylistEntry& entry) {
    bool in_quotes = false;
    usize comma = std::string_view::npos;
    for (usize i = 0; i < text.size(); ++i) {
        if (text[i] == '"') {
            in_quotes = !in_quotes;
        } else if (text[i] == ',' && !in_quotes) {
            comma = i;
            break;
        }
    }
    const std::string_view head = detail::trim(text.substr(0, comma));
    const std::string_view number = head.substr(0, head.find_first_of(" \t"));
    entry.duration_s = parse_seconds(number);  // "-1" (unknown) gives no value.
    entry.title = comma == std::string_view::npos ? std::string() : std::string(detail::trim(text.substr(comma + 1)));
}

}  // namespace

/// Parses the text of an M3U or M3U8 playlist.
Playlist parse_m3u(std::string_view text) {
    Playlist playlist;
    PlaylistEntry pending;
    bool have_pending = false;
    for (const std::string_view raw : detail::split_lines(detail::strip_bom(text))) {
        const std::string_view line = detail::trim(raw);
        if (line.empty()) {
            continue;
        }
        if (line.front() == '#') {
            if (line.starts_with("#EXTINF:")) {
                pending = PlaylistEntry{};
                parse_extinf(line.substr(8), pending);
                have_pending = true;
            }
            continue;
        }
        PlaylistEntry entry = have_pending ? std::move(pending) : PlaylistEntry{};
        entry.location = std::string(line);
        playlist.entries.push_back(std::move(entry));
        have_pending = false;
    }
    return playlist;
}

/// Formats a playlist as extended M3U8 text.
std::string format_m3u8(const Playlist& playlist) {
    std::string out = "#EXTM3U\n";
    for (const auto& entry : playlist.entries) {
        if (entry.duration_s || !entry.title.empty()) {
            const long seconds = entry.duration_s ? std::lround(*entry.duration_s) : -1L;
            out.append("#EXTINF:").append(std::to_string(seconds)).append(",").append(entry.title).append("\n");
        }
        out.append(entry.location).append("\n");
    }
    return out;
}

/// Tells if a location is a URL.
bool is_url(std::string_view location) noexcept {
    const auto colon = location.find("://");
    if (colon == std::string_view::npos || colon < 2) {
        return false;  // One letter before ':' is a Windows drive, not a scheme.
    }
    for (usize i = 0; i < colon; ++i) {
        const char c = location[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (i > 0 && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'));
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// Gives the file that a location names.
std::optional<std::filesystem::path> resolve_location(const std::filesystem::path& playlist_dir,
                                                      std::string_view location) {
    if (location.empty() || is_url(location)) {
        return std::nullopt;
    }
    std::string text(location);
    for (char& c : text) {
        if (c == '\\') {
            c = '/';
        }
    }
    std::filesystem::path p = path_from_utf8(text);
    if (p.is_absolute() || p.has_root_name()) {
        return p.lexically_normal();
    }
    return (playlist_dir / p).lexically_normal();
}

/// Gives the location to write for a file.
std::string make_location(const std::filesystem::path& playlist_dir, const std::filesystem::path& file) {
    const std::filesystem::path relative = file.lexically_normal().lexically_relative(playlist_dir.lexically_normal());
    const bool inside = !relative.empty() && *relative.begin() != "..";
    const std::u8string text = inside ? relative.generic_u8string() : file.lexically_normal().u8string();
    return std::string(text.begin(), text.end());
}

/// Reads and parses a playlist file.
Result<Playlist> read_m3u(const std::filesystem::path& file) {
    auto bytes = detail::read_file(file);
    if (!bytes) {
        return bytes.error();
    }
    const auto& b = bytes.value();
    return parse_m3u(std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
}

/// Formats and writes a playlist file as M3U8.
Result<void> write_m3u8(const std::filesystem::path& file, const Playlist& playlist) {
    const std::string text = format_m3u8(playlist);
    return detail::write_file(file, std::as_bytes(std::span<const char>(text)));
}

}  // namespace dc::formats
