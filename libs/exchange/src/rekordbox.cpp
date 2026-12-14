// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/exchange/rekordbox.hpp>

#include <pugixml.hpp>

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <unordered_map>
#include <vector>

#include "common.hpp"

namespace dc::exchange {

namespace {

/// The rating steps of rekordbox: 0, 51, 102, 153, 204 and 255.
constexpr int rating_step = 51;

/// Reads an attribute as a double. Empty or bad text gives no value.
std::optional<f64> attr_double(const pugi::xml_node& node, const char* name) {
    const pugi::xml_attribute a = node.attribute(name);
    if (!a) {
        return std::nullopt;
    }
    return detail::parse_double(a.value());
}

/// Reads an attribute as an integer. Empty or bad text gives no value.
std::optional<s64> attr_int(const pugi::xml_node& node, const char* name) {
    const pugi::xml_attribute a = node.attribute(name);
    if (!a) {
        return std::nullopt;
    }
    const std::string_view text = detail::trim(a.value());
    s64 value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size() || text.empty()) {
        return std::nullopt;
    }
    return value;
}

/// Gives a positive integer as an int, or no value.
std::optional<int> positive(const std::optional<s64>& v) {
    if (v && *v > 0 && *v < 1000000) {
        return static_cast<int>(*v);
    }
    return std::nullopt;
}

/// Reads a colour "0xRRGGBB" or "#RRGGBB".
std::optional<u32> parse_colour(std::string_view text) {
    text = detail::trim(text);
    if (text.starts_with("0x") || text.starts_with("0X")) {
        text.remove_prefix(2);
    } else if (text.starts_with('#')) {
        text.remove_prefix(1);
    }
    u32 value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (text.empty() || ec != std::errc{} || end != text.data() + text.size() || value > 0xFFFFFFU) {
        return std::nullopt;
    }
    return value;
}

/// Gives the days since 1970-01-01 of a date in the proleptic Gregorian calendar.
s64 days_from_civil(s64 y, unsigned m, unsigned d) noexcept {
    y -= m <= 2 ? 1 : 0;
    const s64 era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<s64>(doe) - 719468;
}

/// Gives the date of a number of days since 1970-01-01 as "YYYY-MM-DD".
std::string civil_from_days(s64 z) {
    z += 719468;
    const s64 era = (z >= 0 ? z : z - 146096) / 146097;
    const auto doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 y = static_cast<s64>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%04lld-%02u-%02u", static_cast<long long>(y + (m <= 2 ? 1 : 0)), m, d);
    return buffer;
}

/// Reads "YYYY-MM-DD" as ms since 1970 (UTC midnight). Gives 0 for other text.
s64 date_to_ms(std::string_view text) {
    int y = 0;
    unsigned m = 0;
    unsigned d = 0;
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return 0;
    }
    const auto ok = [](auto r) { return r.ec == std::errc{}; };
    if (!ok(std::from_chars(text.data(), text.data() + 4, y)) ||
        !ok(std::from_chars(text.data() + 5, text.data() + 7, m)) ||
        !ok(std::from_chars(text.data() + 8, text.data() + 10, d)) || m < 1 || m > 12 || d < 1 || d > 31) {
        return 0;
    }
    return days_from_civil(y, m, d) * 86400000;
}

/// Writes a number with up to the given decimals, without trailing zeros after the point.
std::string number_text(f64 value, int decimals) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return buffer;
}

/// Reads the attributes of a TRACK of the collection.
library::Track read_track(const pugi::xml_node& node, const std::filesystem::path& path) {
    library::Track t;
    t.path = path;
    t.title = node.attribute("Name").value();
    t.artist = node.attribute("Artist").value();
    t.composer = node.attribute("Composer").value();
    t.album = node.attribute("Album").value();
    t.grouping = node.attribute("Grouping").value();
    t.genre = node.attribute("Genre").value();
    t.comment = node.attribute("Comments").value();
    t.label = node.attribute("Label").value();
    t.key = node.attribute("Tonality").value();
    if (auto size = attr_int(node, "Size"); size && *size > 0) {
        t.file_size = *size;
    }
    if (auto seconds = attr_double(node, "TotalTime"); seconds && *seconds > 0.0) {
        t.length_ms = std::llround(*seconds * 1000.0);
    }
    t.disc_number = positive(attr_int(node, "DiscNumber"));
    t.track_number = positive(attr_int(node, "TrackNumber"));
    if (auto year = attr_int(node, "Year"); year && *year > 0 && *year < 10000) {
        t.date = std::to_string(*year);
    }
    if (auto bpm = attr_double(node, "AverageBpm"); bpm && *bpm > 0.0) {
        t.bpm = *bpm;
    }
    if (auto kbps = positive(attr_int(node, "BitRate"))) {
        t.bitrate_kbps = *kbps;
    }
    if (auto rate = positive(attr_int(node, "SampleRate"))) {
        t.sample_rate = *rate;
    }
    if (auto rating = attr_int(node, "Rating"); rating && *rating > 0) {
        t.rating = static_cast<int>(std::clamp<s64>((*rating + rating_step / 2) / rating_step, 0, 5));
    }
    t.color = parse_colour(node.attribute("Colour").value());
    t.date_added_ms = date_to_ms(node.attribute("DateAdded").value());
    return t;
}

/// Reads the TEMPO and POSITION_MARK children of a TRACK.
void read_marks(const pugi::xml_node& node, std::vector<library::BeatMarker>& grid, std::vector<library::Cue>& cues) {
    for (const pugi::xml_node tempo : node.children("TEMPO")) {
        auto start = attr_double(tempo, "Inizio");
        auto bpm = attr_double(tempo, "Bpm");
        if (!start || !bpm || *bpm <= 0.0) {
            continue;
        }
        const int beat = static_cast<int>(attr_int(tempo, "Battito").value_or(1));
        grid.push_back({*start * 1000.0, *bpm, std::clamp(beat, 1, 16)});
    }
    for (const pugi::xml_node mark : node.children("POSITION_MARK")) {
        auto start = attr_double(mark, "Start");
        if (!start) {
            continue;
        }
        library::Cue c;
        c.start_ms = *start * 1000.0;
        c.name = mark.attribute("Name").value();
        const auto num = attr_int(mark, "Num").value_or(-1);
        c.slot = num >= 0 && num < 64 ? static_cast<int>(num) : -1;
        switch (attr_int(mark, "Type").value_or(0)) {
            case 1: c.kind = library::CueKind::fade_in; break;
            case 2: c.kind = library::CueKind::fade_out; break;
            case 3: c.kind = library::CueKind::load; break;
            case 4: c.kind = library::CueKind::loop; break;
            default: c.kind = c.slot >= 0 ? library::CueKind::hot : library::CueKind::memory; break;
        }
        if (auto end = attr_double(mark, "End")) {
            c.end_ms = *end * 1000.0;
        }
        const auto r = attr_int(mark, "Red");
        const auto g = attr_int(mark, "Green");
        const auto b = attr_int(mark, "Blue");
        if (r && g && b) {
            c.color = static_cast<u32>(((*r & 0xFF) << 16) | ((*g & 0xFF) << 8) | (*b & 0xFF));
        }
        cues.push_back(std::move(c));
    }
}

/// Reads the playlist tree below a NODE, in document order.
Result<void> read_nodes(library::Library& library, const pugi::xml_node& node,
                        std::optional<library::PlaylistId> parent,
                        const std::unordered_map<std::string, library::TrackId>& by_key,
                        const std::unordered_map<std::string, library::TrackId>& by_location, Report& report) {
    for (const pugi::xml_node child : node.children("NODE")) {
        const std::string name = child.attribute("Name").value();
        const bool folder = std::string_view(child.attribute("Type").value()) == "0";
        auto id = library.create_playlist(name, parent, folder);
        if (!id) {
            return id.error();
        }
        ++report.playlists;
        if (folder) {
            if (auto below = read_nodes(library, child, id.value(), by_key, by_location, report); !below) {
                return below;
            }
            continue;
        }
        const bool by_loc = std::string_view(child.attribute("KeyType").value()) == "1";
        std::vector<library::TrackId> tracks;
        for (const pugi::xml_node entry : child.children("TRACK")) {
            const std::string key = entry.attribute("Key").value();
            const auto& table = by_loc ? by_location : by_key;
            const auto found = table.find(key);
            if (found == table.end()) {
                report.warnings.push_back("The playlist \"" + name + "\" names an unknown track: " + key);
                continue;
            }
            tracks.push_back(found->second);
        }
        if (auto inserted = library.insert_into_playlist(id.value(), tracks); !inserted) {
            return inserted;
        }
    }
    return {};
}

/// Adds the playlists below the parent to the XML node, folders first in their order.
void write_nodes(pugi::xml_node& node, const std::vector<library::Playlist>& all,
                 std::optional<library::PlaylistId> parent,
                 const std::map<library::PlaylistId, std::vector<library::TrackId>>& entries, Report& report) {
    usize count = 0;
    for (const library::Playlist& p : all) {
        if (p.parent != parent) {
            continue;
        }
        ++count;
        ++report.playlists;
        pugi::xml_node child = node.append_child("NODE");
        child.append_attribute("Name") = p.name.c_str();
        if (p.is_folder) {
            child.append_attribute("Type") = "0";
            pugi::xml_attribute c = child.append_attribute("Count");
            write_nodes(child, all, p.id, entries, report);
            c = static_cast<unsigned long long>(
                std::distance(child.children("NODE").begin(), child.children("NODE").end()));
            continue;
        }
        child.append_attribute("Type") = "1";
        child.append_attribute("KeyType") = "0";
        const auto found = entries.find(p.id);
        const usize n = found == entries.end() ? 0 : found->second.size();
        child.append_attribute("Entries") = static_cast<unsigned long long>(n);
        if (found != entries.end()) {
            for (const library::TrackId id : found->second) {
                child.append_child("TRACK").append_attribute("Key") = static_cast<long long>(id);
            }
        }
    }
    (void)count;
}

/// Writes the attribute when the text is not empty.
void text_attr(pugi::xml_node& node, const char* name, const std::string& value) {
    if (!value.empty()) {
        node.append_attribute(name) = value.c_str();
    }
}

}  // namespace

/// Parses the document, imports each track of the collection, then the playlist tree, in one
/// transaction.
Result<Report> import_rekordbox_xml_text(library::Library& library, std::string_view xml, const ImportOptions& options,
                                         std::optional<library::PlaylistId> parent) {
    pugi::xml_document doc;
    const pugi::xml_parse_result parsed =
        doc.load_buffer(xml.data(), xml.size(), pugi::parse_default, pugi::encoding_auto);
    if (!parsed) {
        return Error{ErrorCode::parse, std::string("The rekordbox XML is not correct: ") + parsed.description() +
                                           " at byte " + std::to_string(parsed.offset) + "."};
    }
    const pugi::xml_node root = doc.child("DJ_PLAYLISTS");
    if (!root) {
        return Error{ErrorCode::parse, "The XML is not a rekordbox collection: it has no DJ_PLAYLISTS element."};
    }
    auto batch = detail::Batch::begin(library.connection());
    if (!batch) {
        return batch.error();
    }
    Report report;
    std::unordered_map<std::string, library::TrackId> by_key;
    std::unordered_map<std::string, library::TrackId> by_location;
    for (const pugi::xml_node node : root.child("COLLECTION").children("TRACK")) {
        const std::string location = node.attribute("Location").value();
        auto path = detail::path_from_file_url(location);
        if (!path) {
            report.warnings.push_back("A track has a location that is not a file: " + location);
            continue;
        }
        const library::Track incoming = read_track(node, map_path(*path, options.path_prefixes));
        auto id = detail::find_or_add(library, incoming, options, report);
        if (!id) {
            return id.error();
        }
        if (auto plays = attr_int(node, "PlayCount"); plays && *plays > 0) {
            if (auto raised = detail::raise_play_count(library, rekordbox_stats_app, id.value(), *plays); !raised) {
                return raised.error();
            }
        }
        by_key[node.attribute("TrackID").value()] = id.value();
        by_location[location] = id.value();
        if (!options.import_cues) {
            continue;
        }
        std::vector<library::BeatMarker> grid;
        std::vector<library::Cue> cues;
        read_marks(node, grid, cues);
        if (!grid.empty()) {
            if (auto set = library.set_beat_grid(id.value(), grid); !set) {
                return set.error();
            }
        }
        if (!cues.empty()) {
            if (auto set = library.set_cues(id.value(), cues); !set) {
                return set.error();
            }
        }
        if (!grid.empty() || !cues.empty()) {
            ++report.cue_tracks;
        }
    }
    const pugi::xml_node top = root.child("PLAYLISTS").child("NODE");
    if (top) {
        if (auto read = read_nodes(library, top, parent, by_key, by_location, report); !read) {
            return read.error();
        }
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return report;
}

/// Reads the file, then imports its text.
Result<Report> import_rekordbox_xml(library::Library& library, const std::filesystem::path& file,
                                    const ImportOptions& options, std::optional<library::PlaylistId> parent) {
    auto text = detail::read_file(file);
    if (!text) {
        return text.error();
    }
    return import_rekordbox_xml_text(library, text.value(), options, parent);
}

/// Builds the document: the collection with all tracks, then the playlist tree.
Result<std::string> export_rekordbox_xml_text(library::Library& library, const ExportOptions& options, Report& report) {
    auto ids = library.track_ids();
    if (!ids) {
        return ids.error();
    }
    pugi::xml_document doc;
    pugi::xml_node decl = doc.append_child(pugi::node_declaration);
    decl.append_attribute("version") = "1.0";
    decl.append_attribute("encoding") = "UTF-8";
    pugi::xml_node root = doc.append_child("DJ_PLAYLISTS");
    root.append_attribute("Version") = "1.0.0";
    pugi::xml_node product = root.append_child("PRODUCT");
    product.append_attribute("Name") = "DeckCast";
    product.append_attribute("Version") = "1.0";
    product.append_attribute("Company") = "DeckCast";
    pugi::xml_node collection = root.append_child("COLLECTION");
    collection.append_attribute("Entries") = static_cast<unsigned long long>(ids.value().size());
    for (const library::TrackId id : ids.value()) {
        auto found = library.find_track(id);
        if (!found) {
            return found.error();
        }
        if (!found.value()) {
            continue;
        }
        const library::Track& t = *found.value();
        auto stats = library.play_stats(rekordbox_stats_app, id);
        if (!stats) {
            return stats.error();
        }
        pugi::xml_node node = collection.append_child("TRACK");
        node.append_attribute("TrackID") = static_cast<long long>(t.id);
        node.append_attribute("Name") = t.title.c_str();
        node.append_attribute("Artist") = t.artist.c_str();
        text_attr(node, "Composer", t.composer);
        node.append_attribute("Album") = t.album.c_str();
        text_attr(node, "Grouping", t.grouping);
        node.append_attribute("Genre") = t.genre.c_str();
        if (t.file_size > 0) {
            node.append_attribute("Size") = static_cast<long long>(t.file_size);
        }
        node.append_attribute("TotalTime") = static_cast<long long>((t.length_ms + 500) / 1000);
        if (t.disc_number) {
            node.append_attribute("DiscNumber") = *t.disc_number;
        }
        if (t.track_number) {
            node.append_attribute("TrackNumber") = *t.track_number;
        }
        if (t.date.size() >= 4) {
            node.append_attribute("Year") = t.date.substr(0, 4).c_str();
        }
        node.append_attribute("AverageBpm") = number_text(t.bpm.value_or(0.0), 2).c_str();
        if (t.date_added_ms > 0) {
            node.append_attribute("DateAdded") = civil_from_days(t.date_added_ms / 86400000).c_str();
        }
        if (t.bitrate_kbps > 0) {
            node.append_attribute("BitRate") = t.bitrate_kbps;
        }
        if (t.sample_rate > 0) {
            node.append_attribute("SampleRate") = t.sample_rate;
        }
        text_attr(node, "Comments", t.comment);
        node.append_attribute("PlayCount") = static_cast<long long>(stats.value().play_count);
        node.append_attribute("Rating") = std::clamp(t.rating, 0, 5) * rating_step;
        node.append_attribute("Location") = detail::file_url(map_path(t.path, options.path_prefixes)).c_str();
        text_attr(node, "Tonality", t.key);
        text_attr(node, "Label", t.label);
        if (t.color) {
            char colour[16];
            std::snprintf(colour, sizeof(colour), "0x%06X", static_cast<unsigned>(*t.color));
            node.append_attribute("Colour") = colour;
        }
        auto grid = library.beat_grid(id);
        if (!grid) {
            return grid.error();
        }
        for (const library::BeatMarker& m : grid.value()) {
            pugi::xml_node tempo = node.append_child("TEMPO");
            tempo.append_attribute("Inizio") = number_text(m.position_ms / 1000.0, 3).c_str();
            tempo.append_attribute("Bpm") = number_text(m.bpm, 2).c_str();
            tempo.append_attribute("Metro") = "4/4";
            tempo.append_attribute("Battito") = m.beat_in_bar;
        }
        auto cues = library.cues(id);
        if (!cues) {
            return cues.error();
        }
        for (const library::Cue& c : cues.value()) {
            pugi::xml_node mark = node.append_child("POSITION_MARK");
            mark.append_attribute("Name") = c.name.c_str();
            int type = 0;
            switch (c.kind) {
                case library::CueKind::fade_in: type = 1; break;
                case library::CueKind::fade_out: type = 2; break;
                case library::CueKind::load: type = 3; break;
                case library::CueKind::loop: type = 4; break;
                case library::CueKind::memory:
                case library::CueKind::hot: break;
            }
            mark.append_attribute("Type") = type;
            mark.append_attribute("Start") = number_text(c.start_ms / 1000.0, 3).c_str();
            if (c.end_ms) {
                mark.append_attribute("End") = number_text(*c.end_ms / 1000.0, 3).c_str();
            }
            const bool pad = c.kind == library::CueKind::hot || (c.kind == library::CueKind::loop && c.slot >= 0);
            mark.append_attribute("Num") = pad ? c.slot : -1;
            if (c.color) {
                mark.append_attribute("Red") = static_cast<int>((*c.color >> 16U) & 0xFFU);
                mark.append_attribute("Green") = static_cast<int>((*c.color >> 8U) & 0xFFU);
                mark.append_attribute("Blue") = static_cast<int>(*c.color & 0xFFU);
            }
        }
        if (!grid.value().empty() || !cues.value().empty()) {
            ++report.cue_tracks;
        }
        ++report.tracks_written;
    }
    auto playlists = library.playlists();
    if (!playlists) {
        return playlists.error();
    }
    std::map<library::PlaylistId, std::vector<library::TrackId>> entries;
    for (const library::Playlist& p : playlists.value()) {
        if (!p.is_folder) {
            auto tracks = library.playlist_tracks(p.id);
            if (!tracks) {
                return tracks.error();
            }
            entries[p.id] = std::move(tracks).value();
        }
    }
    pugi::xml_node top = root.append_child("PLAYLISTS").append_child("NODE");
    top.append_attribute("Type") = "0";
    top.append_attribute("Name") = "ROOT";
    pugi::xml_attribute count = top.append_attribute("Count");
    write_nodes(top, playlists.value(), std::nullopt, entries, report);
    count = static_cast<unsigned long long>(std::distance(top.children("NODE").begin(), top.children("NODE").end()));
    std::ostringstream out;
    doc.save(out, "  ", pugi::format_default, pugi::encoding_utf8);
    return out.str();
}

/// Builds the text, then writes the file.
Result<Report> export_rekordbox_xml(library::Library& library, const std::filesystem::path& file,
                                    const ExportOptions& options) {
    Report report;
    auto text = export_rekordbox_xml_text(library, options, report);
    if (!text) {
        return text.error();
    }
    if (auto written = detail::write_file(file, text.value()); !written) {
        return written.error();
    }
    return report;
}

}  // namespace dc::exchange
