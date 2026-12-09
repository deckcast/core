// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/mp3tag.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <locale>
#include <optional>
#include <sstream>
#include <tuple>

#include "common.hpp"

namespace dc::exchange {

namespace {

/// The export configuration of mp3tag_export_template().
constexpr std::string_view export_template =
    "$filename(csv,utf-8)Title;Artist;Album;Album Artist;Track;Disc;Year;Genre;Composer;Comment;Publisher;ISRC;"
    "Catalog Number;Barcode;Initial Key;BPM;Length;Path\n"
    "$loop(%_path%)$csv(%title%);$csv(%artist%);$csv(%album%);$csv(%albumartist%);$csv(%track%);"
    "$csv(%discnumber%);$csv(%year%);$csv(%genre%);$csv(%composer%);$csv(%comment%);$csv(%publisher%);"
    "$csv(%isrc%);$csv(%catalognumber%);$csv(%barcode%);$csv(%initialkey%);$csv(%bpm%);%_length%;$csv(%_path%)\n"
    "$loopend()";

/// The columns of the import.
enum class Column {
    other,
    title,
    artist,
    album,
    album_artist,
    track,
    disc,
    year,
    genre,
    composer,
    comment,
    label,
    isrc,
    catalog,
    barcode,
    key,
    bpm,
    length,
    path,
    folder,
    filename
};

/// Gives the column of a header name. Case, spaces, "_" and "%" do not count.
Column column_of(std::string_view header) {
    std::string name;
    for (const char c : detail::trim(header)) {
        if (c != ' ' && c != '_' && c != '%') {
            name.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
        }
    }
    struct Name {
        std::string_view text;
        Column column;
    };
    static constexpr std::array<Name, 29> names{{
        {"title", Column::title},
        {"artist", Column::artist},
        {"album", Column::album},
        {"albumartist", Column::album_artist},
        {"band", Column::album_artist},
        {"track", Column::track},
        {"tracknumber", Column::track},
        {"disc", Column::disc},
        {"discnumber", Column::disc},
        {"year", Column::year},
        {"date", Column::year},
        {"genre", Column::genre},
        {"composer", Column::composer},
        {"comment", Column::comment},
        {"publisher", Column::label},
        {"label", Column::label},
        {"organization", Column::label},
        {"isrc", Column::isrc},
        {"catalognumber", Column::catalog},
        {"barcode", Column::barcode},
        {"upc", Column::barcode},
        {"initialkey", Column::key},
        {"key", Column::key},
        {"bpm", Column::bpm},
        {"length", Column::length},
        {"path", Column::path},
        {"folderpath", Column::folder},
        {"filename", Column::filename},
        {"filenameext", Column::filename},
    }};
    for (const Name& n : names) {
        if (n.text == name) {
            return n.column;
        }
    }
    return Column::other;
}

/// Reads the records of a CSV text. Each record is a list of fields.
std::vector<std::vector<std::string>> parse_records(std::string_view text, char separator) {
    std::vector<std::vector<std::string>> records;
    std::vector<std::string> record;
    std::string field;
    bool quoted = false;
    bool any = false;  // The record has a character or a separator.
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '"' && i + 1 < text.size() && text[i + 1] == '"') {
                field.push_back('"');
                ++i;
            } else if (c == '"') {
                quoted = false;
            } else {
                field.push_back(c);
            }
            continue;
        }
        if (c == '"' && detail::trim(field).empty()) {
            field.clear();
            quoted = true;
            any = true;
        } else if (c == separator) {
            record.push_back(std::move(field));
            field.clear();
            any = true;
        } else if (c == '\n' || c == '\r') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
                ++i;
            }
            if (any || !field.empty()) {
                record.push_back(std::move(field));
                records.push_back(std::move(record));
            }
            record.clear();
            field.clear();
            any = false;
        } else {
            field.push_back(c);
            any = true;
        }
    }
    if (any || !field.empty()) {
        record.push_back(std::move(field));
        records.push_back(std::move(record));
    }
    return records;
}

/// Reads "n" or "n/total". Gives the number and the total, each when it is a positive number.
std::pair<std::optional<int>, std::optional<int>> number_and_total(std::string_view text) {
    const auto positive = [](std::string_view part) -> std::optional<int> {
        const auto v = detail::parse_double(detail::trim(part));
        if (!v || *v < 1.0 || *v > 100000.0 || std::floor(*v) != *v) {
            return std::nullopt;
        }
        return static_cast<int>(*v);
    };
    const std::size_t slash = text.find('/');
    if (slash == std::string_view::npos) {
        return {positive(text), std::nullopt};
    }
    return {positive(text.substr(0, slash)), positive(text.substr(slash + 1))};
}

/// Reads a length as "m:ss", "h:mm:ss" or seconds, and gives milliseconds. Gives 0 for other text.
std::int64_t length_ms(std::string_view text) {
    text = detail::trim(text);
    double seconds = 0.0;
    std::size_t start = 0;
    while (true) {
        const std::size_t colon = text.find(':', start);
        const auto part =
            detail::parse_double(text.substr(start, colon == std::string_view::npos ? colon : colon - start));
        if (!part || *part < 0.0) {
            return 0;
        }
        seconds = seconds * 60.0 + *part;
        if (colon == std::string_view::npos) {
            break;
        }
        start = colon + 1;
    }
    return std::llround(seconds * 1000.0);
}

/// Gives a length as "m:ss", or "h:mm:ss" from one hour, as Mp3tag writes %_length%.
std::string length_text(std::int64_t ms) {
    const std::int64_t total = std::max<std::int64_t>(0, ms) / 1000;
    const std::int64_t h = total / 3600;
    const std::int64_t m = total / 60 % 60;
    const std::int64_t s = total % 60;
    const auto two = [](std::int64_t v) { return (v < 10 ? "0" : "") + std::to_string(v); };
    return h > 0 ? std::to_string(h) + ":" + two(m) + ":" + two(s) : std::to_string(total / 60) + ":" + two(s);
}

/// Gives "n" or "n/total", or an empty text when there is no number.
std::string number_text(const std::optional<int>& number, const std::optional<int>& total) {
    if (!number) {
        return {};
    }
    return total ? std::to_string(*number) + "/" + std::to_string(*total) : std::to_string(*number);
}

/// Joins the folder and the file name with the separator that the folder uses.
std::string join_path(std::string folder, std::string_view name) {
    if (folder.empty()) {
        return std::string(name);
    }
    if (!folder.ends_with('/') && !folder.ends_with('\\')) {
        folder.push_back(folder.find('\\') != std::string::npos ? '\\' : '/');
    }
    return folder + std::string(name);
}

/// Puts a field in double quotes when it holds a separator, a quote, a line end, or spaces at its
/// ends.
std::string csv_field(std::string_view text) {
    const bool quote = text.find_first_of(";\"\r\n") != std::string_view::npos ||
                       (!text.empty() && (text.front() == ' ' || text.back() == ' '));
    if (!quote) {
        return std::string(text);
    }
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"') {
            out.push_back('"');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

/// Gives a number of the BPM column: whole numbers without a decimal part.
std::string bpm_text(const std::optional<double>& bpm) {
    if (!bpm) {
        return {};
    }
    if (std::floor(*bpm) == *bpm) {
        return std::to_string(std::llround(*bpm));
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(10);
    out << *bpm;
    return out.str();
}

}  // namespace

/// Gives the template constant.
std::string_view mp3tag_export_template() noexcept {
    return export_template;
}

/// Decodes the text, finds the separator, maps the header to columns, then reads each row.
Result<std::vector<library::Track>> parse_mp3tag_csv(std::string_view bytes) {
    const std::string text = detail::decode_text(bytes);
    const std::string_view first_line = std::string_view(text).substr(0, text.find_first_of("\r\n"));
    char separator = ';';
    std::size_t most = 0;
    for (const char candidate : {';', ',', '\t'}) {
        const auto n = static_cast<std::size_t>(std::count(first_line.begin(), first_line.end(), candidate));
        if (n > most) {
            most = n;
            separator = candidate;
        }
    }
    const auto records = parse_records(text, separator);
    if (records.empty()) {
        return Error{ErrorCode::parse, "The Mp3tag CSV file is empty."};
    }
    std::vector<Column> columns;
    for (const std::string& header : records.front()) {
        columns.push_back(column_of(header));
    }
    const auto has = [&](Column c) { return std::find(columns.begin(), columns.end(), c) != columns.end(); };
    if (!has(Column::path) && !has(Column::filename)) {
        return Error{ErrorCode::parse, "The Mp3tag CSV file has no Path or Filename column."};
    }
    std::vector<library::Track> tracks;
    for (std::size_t r = 1; r < records.size(); ++r) {
        library::Track t;
        std::string path;
        std::string folder;
        std::string filename;
        for (std::size_t i = 0; i < records[r].size() && i < columns.size(); ++i) {
            const std::string value(detail::trim(records[r][i]));
            switch (columns[i]) {
                case Column::title: t.title = value; break;
                case Column::artist: t.artist = value; break;
                case Column::album: t.album = value; break;
                case Column::album_artist: t.album_artist = value; break;
                case Column::track: std::tie(t.track_number, t.track_total) = number_and_total(value); break;
                case Column::disc: std::tie(t.disc_number, t.disc_total) = number_and_total(value); break;
                case Column::year: t.date = value; break;
                case Column::genre: t.genre = value; break;
                case Column::composer: t.composer = value; break;
                case Column::comment: t.comment = value; break;
                case Column::label: t.label = value; break;
                case Column::isrc: t.isrc = value; break;
                case Column::catalog: t.catalog_number = value; break;
                case Column::barcode: t.barcode = value; break;
                case Column::key: t.key = value; break;
                case Column::bpm:
                    if (const auto bpm = detail::parse_double(value); bpm && *bpm > 0.0) {
                        t.bpm = *bpm;
                    }
                    break;
                case Column::length: t.length_ms = length_ms(value); break;
                case Column::path: path = value; break;
                case Column::folder: folder = value; break;
                case Column::filename: filename = value; break;
                case Column::other: break;
            }
        }
        if (!filename.empty()) {
            // The default export: Path is the folder of the file.
            path = join_path(folder.empty() ? path : folder, filename);
        }
        if (path.empty()) {
            continue;
        }
        t.path = path_from_utf8(detail::windows_separators(path));
        tracks.push_back(std::move(t));
    }
    return tracks;
}

/// Writes the header and one line for each track, after a UTF-8 byte order mark.
std::string format_mp3tag_csv(std::span<const library::Track> tracks) {
    std::string out = "\xEF\xBB\xBF";
    out +=
        "Title;Artist;Album;Album Artist;Track;Disc;Year;Genre;Composer;Comment;Publisher;ISRC;Catalog Number;"
        "Barcode;Initial Key;BPM;Length;Path\r\n";
    for (const library::Track& t : tracks) {
        const std::array<std::string, 18> fields{
            t.title,
            t.artist,
            t.album,
            t.album_artist,
            number_text(t.track_number, t.track_total),
            number_text(t.disc_number, t.disc_total),
            t.date,
            t.genre,
            t.composer,
            t.comment,
            t.label,
            t.isrc,
            t.catalog_number,
            t.barcode,
            t.key,
            bpm_text(t.bpm),
            t.length_ms > 0 ? length_text(t.length_ms) : std::string{},
            detail::windows_backslashes(path_to_utf8(t.path)),
        };
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (i > 0) {
                out.push_back(';');
            }
            out += csv_field(fields[i]);
        }
        out += "\r\n";
    }
    return out;
}

/// Reads the file and finds or adds each track, in one transaction of the library.
Result<Report> import_mp3tag_csv(library::Library& library, const std::filesystem::path& file,
                                 const ImportOptions& options) {
    auto bytes = detail::read_file(file);
    if (!bytes) {
        return bytes.error();
    }
    auto tracks = parse_mp3tag_csv(bytes.value());
    if (!tracks) {
        return tracks.error();
    }
    auto batch = detail::Batch::begin(library.connection());
    if (!batch) {
        return batch.error();
    }
    Report report;
    for (library::Track& t : tracks.value()) {
        t.path = map_path(t.path, options.path_prefixes);
        if (auto id = detail::find_or_add(library, t, options, report); !id) {
            return id.error();
        }
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return report;
}

/// Reads the tracks from the library and writes the file.
Result<Report> export_mp3tag_csv(library::Library& library, std::span<const library::TrackId> tracks,
                                 const std::filesystem::path& file, const ExportOptions& options) {
    std::vector<library::Track> rows;
    rows.reserve(tracks.size());
    for (const library::TrackId id : tracks) {
        auto track = library.find_track(id);
        if (!track) {
            return track.error();
        }
        if (track.value()) {
            library::Track t = *track.value();
            t.path = map_path(t.path, options.path_prefixes);
            rows.push_back(std::move(t));
        }
    }
    if (auto written = detail::write_file(file, format_mp3tag_csv(rows)); !written) {
        return written.error();
    }
    Report report;
    report.tracks_written = static_cast<int>(rows.size());
    return report;
}

}  // namespace dc::exchange
