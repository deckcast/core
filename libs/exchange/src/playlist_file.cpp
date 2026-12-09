// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/playlist_file.hpp>

#include <charconv>
#include <cmath>
#include <map>

#include "common.hpp"

namespace dc::exchange {

namespace {

/// Gives the lower-case ASCII form of the text.
std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

/// Reads a decimal number with a point. Gives no value for other text.
std::optional<double> parse_number(std::string_view text) {
    return detail::parse_double(text);
}

/// Tells if the text is a URL with a scheme, for example "http://".
bool is_url(std::string_view text) {
    const std::size_t colon = text.find("://");
    if (colon == std::string_view::npos || colon < 2) {
        return false;
    }
    for (std::size_t i = 0; i < colon; ++i) {
        const char c = text[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '+' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

/// Converts the text of an entry to a path: a file URL is decoded, another URL stays, a relative
/// path is joined to the folder.
std::filesystem::path entry_path(std::string_view text, const std::filesystem::path& base) {
    if (auto file = detail::path_from_file_url(text)) {
        return file->lexically_normal();
    }
    if (is_url(text)) {
        return path_from_utf8(text);
    }
    std::string fixed(text);
    // A playlist from Windows uses "\" as the separator. On other systems, "\" is a normal
    // character of a name, but almost no music file has it, so it is a separator here too.
    for (char& c : fixed) {
        if (c == '\\') {
            c = '/';
        }
    }
    std::filesystem::path p = path_from_utf8(fixed);
    const bool absolute =
        p.is_absolute() || fixed.starts_with('/') || (fixed.size() > 2 && fixed[1] == ':' && (fixed[2] == '/'));
    if (!absolute && !base.empty()) {
        p = base / p;
    }
    return p.lexically_normal();
}

/// Reads M3U and M3U8 lines.
PlaylistFile parse_m3u(std::string_view text, const std::filesystem::path& base) {
    PlaylistFile out;
    std::optional<PlaylistItem> pending;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = detail::trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty()) {
            continue;
        }
        if (line.starts_with("#EXTINF:")) {
            PlaylistItem item;
            const std::string_view info = line.substr(8);
            const std::size_t comma = info.find(',');
            const std::string_view seconds = info.substr(0, comma);
            // Attributes such as tvg-id="x" can come after the seconds, separated by a space.
            if (auto s = parse_number(seconds.substr(0, seconds.find(' '))); s && *s >= 0.0) {
                item.length_s = *s;
            }
            if (comma != std::string_view::npos) {
                item.title = std::string(detail::trim(info.substr(comma + 1)));
            }
            pending = std::move(item);
            continue;
        }
        if (line.starts_with("#PLAYLIST:")) {
            out.name = std::string(detail::trim(line.substr(10)));
            continue;
        }
        if (line.starts_with('#')) {
            continue;
        }
        PlaylistItem item = pending.value_or(PlaylistItem{});
        pending.reset();
        item.path = entry_path(line, base);
        out.items.push_back(std::move(item));
    }
    return out;
}

/// Reads the keys of the [playlist] section of a PLS file.
Result<PlaylistFile> parse_pls(std::string_view text, const std::filesystem::path& base) {
    std::map<int, PlaylistItem> items;
    bool in_playlist = false;
    bool seen_section = false;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = detail::trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty() || line.starts_with(';')) {
            continue;
        }
        if (line.starts_with('[')) {
            in_playlist = lower(line) == "[playlist]";
            seen_section = seen_section || in_playlist;
            continue;
        }
        if (!in_playlist) {
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string key = lower(detail::trim(line.substr(0, eq)));
        const std::string_view value = detail::trim(line.substr(eq + 1));
        const auto split = key.find_first_of("0123456789");
        if (split == std::string::npos) {
            continue;
        }
        int index = 0;
        const auto [p, ec] = std::from_chars(key.data() + split, key.data() + key.size(), index);
        if (ec != std::errc{} || p != key.data() + key.size()) {
            continue;
        }
        const std::string name = key.substr(0, split);
        PlaylistItem& item = items[index];
        if (name == "file") {
            item.path = entry_path(value, base);
        } else if (name == "title") {
            item.title = std::string(value);
        } else if (name == "length") {
            if (auto s = parse_number(value); s && *s >= 0.0) {
                item.length_s = *s;  // -1 means a stream with no length.
            }
        }
    }
    if (!seen_section) {
        return Error{ErrorCode::parse, "The PLS file has no [playlist] section."};
    }
    PlaylistFile out;
    for (auto& [index, item] : items) {
        if (!item.path.empty()) {
            out.items.push_back(std::move(item));
        }
    }
    return out;
}

/// Gives the text of a path in a playlist: relative to the folder when it is below it.
std::string entry_text(const std::filesystem::path& path, const std::optional<std::filesystem::path>& relative_to) {
    if (relative_to && !relative_to->empty()) {
        const std::filesystem::path rel = path.lexically_relative(*relative_to);
        if (!rel.empty() && !path_to_utf8(rel).starts_with("..")) {
            const std::u8string g = rel.generic_u8string();
            return std::string(g.begin(), g.end());
        }
    }
    return path_to_utf8(path);
}

/// Writes a length in whole seconds, as most players do. No value gives -1.
std::string length_text(const std::optional<double>& length) {
    return length ? std::to_string(static_cast<long long>(std::llround(*length))) : std::string("-1");
}

}  // namespace

/// Compares the lower-case extension.
Result<PlaylistFormat> playlist_format_of(const std::filesystem::path& file) {
    const std::string ext = lower(path_to_utf8(file.extension()));
    if (ext == ".m3u") {
        return PlaylistFormat::m3u;
    }
    if (ext == ".m3u8") {
        return PlaylistFormat::m3u8;
    }
    if (ext == ".pls") {
        return PlaylistFormat::pls;
    }
    return Error{ErrorCode::unsupported, "The playlist format of " + path_to_utf8(file) + " is not known."};
}

/// Removes a UTF-8 byte order mark, converts the text to UTF-8, then reads it.
Result<PlaylistFile> parse_playlist(std::string_view text, PlaylistFormat format,
                                    const std::filesystem::path& base_folder) {
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    const std::string utf8 = format == PlaylistFormat::m3u8 ? std::string(text) : detail::to_utf8(text);
    if (format == PlaylistFormat::pls) {
        return parse_pls(utf8, base_folder);
    }
    return parse_m3u(utf8, base_folder);
}

/// Reads the file and names the playlist.
Result<PlaylistFile> read_playlist(const std::filesystem::path& file) {
    auto format = playlist_format_of(file);
    if (!format) {
        return format.error();
    }
    auto text = detail::read_file(file);
    if (!text) {
        return text.error();
    }
    auto playlist = parse_playlist(text.value(), format.value(), file.parent_path());
    if (!playlist) {
        return playlist;
    }
    if (playlist.value().name.empty()) {
        playlist.value().name = path_to_utf8(file.stem());
    }
    return playlist;
}

/// Writes M3U with #EXTM3U and #EXTINF lines, or PLS version 2.
std::string format_playlist(const PlaylistFile& playlist, PlaylistFormat format,
                            const std::optional<std::filesystem::path>& relative_to) {
    std::string out;
    if (format == PlaylistFormat::pls) {
        out += "[playlist]\n";
        int n = 0;
        for (const PlaylistItem& item : playlist.items) {
            const std::string i = std::to_string(++n);
            out += "File" + i + "=" + entry_text(item.path, relative_to) + "\n";
            if (!item.title.empty()) {
                out += "Title" + i + "=" + item.title + "\n";
            }
            out += "Length" + i + "=" + length_text(item.length_s) + "\n";
        }
        out += "NumberOfEntries=" + std::to_string(n) + "\nVersion=2\n";
        return out;
    }
    out += "#EXTM3U\n";
    if (!playlist.name.empty()) {
        out += "#PLAYLIST:" + playlist.name + "\n";
    }
    for (const PlaylistItem& item : playlist.items) {
        if (item.length_s || !item.title.empty()) {
            out += "#EXTINF:" + length_text(item.length_s) + "," + item.title + "\n";
        }
        out += entry_text(item.path, relative_to) + "\n";
    }
    return out;
}

/// Formats the playlist and writes the file.
Result<void> write_playlist(const std::filesystem::path& file, const PlaylistFile& playlist, PlaylistFormat format,
                            bool relative) {
    const auto folder = relative ? std::optional<std::filesystem::path>(file.parent_path()) : std::nullopt;
    return detail::write_file(file, format_playlist(playlist, format, folder));
}

/// Reads the file, finds or adds each track, then makes the playlist with the tracks in order.
Result<library::PlaylistId> import_playlist(library::Library& library, const std::filesystem::path& file,
                                            const ImportOptions& options, Report& report,
                                            std::optional<library::PlaylistId> parent) {
    auto playlist = read_playlist(file);
    if (!playlist) {
        return playlist.error();
    }
    auto batch = detail::Batch::begin(library.connection());
    if (!batch) {
        return batch.error();
    }
    std::vector<library::TrackId> ids;
    ids.reserve(playlist.value().items.size());
    for (const PlaylistItem& item : playlist.value().items) {
        library::Track t;
        t.path = map_path(item.path, options.path_prefixes);
        t.title = item.title;
        if (item.length_s) {
            t.length_ms = std::llround(*item.length_s * 1000.0);
        }
        auto id = detail::find_or_add(library, t, options, report);
        if (!id) {
            return id.error();
        }
        ids.push_back(id.value());
    }
    auto created = library.create_playlist(playlist.value().name, parent);
    if (!created) {
        return created.error();
    }
    if (auto inserted = library.insert_into_playlist(created.value(), ids); !inserted) {
        return inserted.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    ++report.playlists;
    return created.value();
}

/// Reads the tracks of the playlist and writes them with their titles and lengths.
Result<Report> export_playlist(library::Library& library, library::PlaylistId playlist,
                               const std::filesystem::path& file, const ExportOptions& options, bool relative) {
    auto format = playlist_format_of(file);
    if (!format) {
        return format.error();
    }
    auto ids = library.playlist_tracks(playlist);
    if (!ids) {
        return ids.error();
    }
    auto lists = library.playlists();
    if (!lists) {
        return lists.error();
    }
    PlaylistFile out;
    for (const library::Playlist& p : lists.value()) {
        if (p.id == playlist) {
            out.name = p.name;
        }
    }
    Report report;
    for (const library::TrackId id : ids.value()) {
        auto track = library.find_track(id);
        if (!track) {
            return track.error();
        }
        if (!track.value()) {
            continue;
        }
        const library::Track& t = *track.value();
        PlaylistItem item;
        item.path = map_path(t.path, options.path_prefixes);
        item.title = t.artist.empty() ? t.title : t.artist + " - " + t.title;
        if (t.length_ms > 0) {
            item.length_s = static_cast<double>(t.length_ms) / 1000.0;
        }
        out.items.push_back(std::move(item));
        ++report.tracks_written;
    }
    if (auto written = write_playlist(file, out, format.value(), relative); !written) {
        return written.error();
    }
    report.playlists = 1;
    return report;
}

}  // namespace dc::exchange
