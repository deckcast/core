// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/eac.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <system_error>

#include "common.hpp"

namespace dc::exchange {

namespace {

/// The extensions that the import tries when the file of the log does not exist, in this order.
constexpr std::array<std::string_view, 10> audio_extensions{".flac", ".wav", ".mp3", ".m4a", ".ogg",
                                                            ".opus", ".ape", ".wv",  ".tta", ".aiff"};

/// Splits the text into lines without CR and LF.
std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(start, end - start);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        out.push_back(line);
        start = end + 1;
    }
    return out;
}

/// Gives the words of a CUE line. Text in double quotes is one word, without the quotes.
std::vector<std::string> cue_words(std::string_view line) {
    std::vector<std::string> words;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        std::string word;
        if (line[i] == '"') {
            const std::size_t close = line.find('"', i + 1);
            const std::size_t end = close == std::string_view::npos ? line.size() : close;
            word = line.substr(i + 1, end - i - 1);
            i = end + 1;
        } else {
            const std::size_t end = line.find_first_of(" \t", i);
            word = line.substr(i, end == std::string_view::npos ? std::string_view::npos : end - i);
            i = end == std::string_view::npos ? line.size() : end;
        }
        words.push_back(std::move(word));
    }
    return words;
}

/// Gives the text after the first n words of a CUE line, without the quotes around it.
std::string rest_of(std::string_view line, int n) {
    line = detail::trim(line);
    for (int k = 0; k < n; ++k) {
        const std::size_t space = line.find_first_of(" \t");
        line = space == std::string_view::npos ? std::string_view{} : detail::trim(line.substr(space));
    }
    if (line.size() >= 2 && line.front() == '"' && line.back() == '"') {
        line = line.substr(1, line.size() - 2);
    }
    return std::string(line);
}

/// Gives the text in upper case (ASCII).
std::string upper(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Reads "mm:ss:ff" as CD frames. Gives no value for other text.
std::optional<std::int64_t> frames_of(std::string_view text) {
    std::array<std::int64_t, 3> parts{};
    std::size_t start = 0;
    for (std::size_t k = 0; k < 3; ++k) {
        const std::size_t colon = k < 2 ? text.find(':', start) : text.size();
        if (colon == std::string_view::npos) {
            return std::nullopt;
        }
        const auto [end, ec] = std::from_chars(text.data() + start, text.data() + colon, parts[k]);
        if (ec != std::errc{} || end != text.data() + colon || parts[k] < 0) {
            return std::nullopt;
        }
        start = colon + 1;
    }
    return (parts[0] * 60 + parts[1]) * 75 + parts[2];
}

/// Gives CD frames as "mm:ss:ff".
std::string frames_text(std::int64_t frames) {
    frames = std::max<std::int64_t>(0, frames);
    char text[32];
    std::snprintf(text, sizeof text, "%02lld:%02lld:%02lld", static_cast<long long>(frames / 75 / 60),
                  static_cast<long long>(frames / 75 % 60), static_cast<long long>(frames % 75));
    return text;
}

/// Gives the CUE file type of a file name: WAVE, MP3 or AIFF.
std::string_view file_type(std::string_view name) {
    const std::string lower = [&] {
        std::string s(name);
        for (char& c : s) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return s;
    }();
    if (lower.ends_with(".mp3")) {
        return "MP3";
    }
    if (lower.ends_with(".aif") || lower.ends_with(".aiff")) {
        return "AIFF";
    }
    return "WAVE";
}

/// Makes text safe in double quotes: CUE sheets have no escape for a quote.
std::string cue_quoted(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        out.push_back(c == '"' ? '\'' : c);
    }
    out.push_back('"');
    return out;
}

/// Gives the value after the first ":" of a "Name : value" line of a log.
std::string_view value_after_colon(std::string_view line) {
    const std::size_t colon = line.find(':');
    return colon == std::string_view::npos ? std::string_view{} : detail::trim(line.substr(colon + 1));
}

/// Reads eight hexadecimal digits at the start of the text.
std::optional<std::uint32_t> crc_of(std::string_view text) {
    text = detail::trim(text);
    std::uint32_t v = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + std::min<std::size_t>(text.size(), 8), v, 16);
    if (ec != std::errc{} || end == text.data()) {
        return std::nullopt;
    }
    return v;
}

/// Gives the track number of a "Track  N" line, or no value for other lines.
std::optional<int> track_line(std::string_view line) {
    if (!line.starts_with("Track ")) {
        return std::nullopt;
    }
    const std::string_view number = detail::trim(line.substr(6));
    int n = 0;
    const auto [end, ec] = std::from_chars(number.data(), number.data() + number.size(), n);
    if (ec != std::errc{} || end != number.data() + number.size() || number.empty()) {
        return std::nullopt;
    }
    return n;
}

/// Gives the last part of a Windows or POSIX path.
std::string_view file_name_of(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

/// Finds the file of a log track in the folder: the name, then the name with each audio extension.
std::optional<std::filesystem::path> find_track_file(const std::filesystem::path& folder, std::string_view name) {
    std::error_code ec;
    const std::filesystem::path exact = folder / path_from_utf8(name);
    if (std::filesystem::is_regular_file(exact, ec)) {
        return exact;
    }
    for (const std::string_view extension : audio_extensions) {
        std::filesystem::path other = exact;
        other.replace_extension(path_from_utf8(extension));
        if (std::filesystem::is_regular_file(other, ec)) {
            return other;
        }
    }
    return std::nullopt;
}

/// Finds the CUE sheet of a log: the .cue file with its name, or the only .cue file in its folder.
std::optional<std::filesystem::path> find_cue_sheet(const std::filesystem::path& log) {
    std::error_code ec;
    std::filesystem::path same = log;
    same.replace_extension(".cue");
    if (std::filesystem::is_regular_file(same, ec)) {
        return same;
    }
    std::optional<std::filesystem::path> found;
    for (const auto& entry : std::filesystem::directory_iterator(log.parent_path(), ec)) {
        if (upper(path_to_utf8(entry.path().extension())) == ".CUE" && entry.is_regular_file(ec)) {
            if (found) {
                return std::nullopt;  // More than one: none of them is sure.
            }
            found = entry.path();
        }
    }
    return found;
}

}  // namespace

/// Reads the sheet line by line. Lines before the first TRACK belong to the disc.
Result<CueSheet> parse_cue_sheet(std::string_view bytes) {
    const std::string text = detail::decode_text(bytes);
    CueSheet sheet;
    std::string file;
    CueTrack* track = nullptr;
    for (const std::string_view line : lines_of(text)) {
        const auto words = cue_words(line);
        if (words.empty()) {
            continue;
        }
        const std::string command = upper(words[0]);
        const std::string value = words.size() > 1 ? words[1] : std::string{};
        if (command == "FILE") {
            file = value;
        } else if (command == "TRACK") {
            CueTrack next;
            next.number = std::atoi(value.c_str());
            next.file = file;
            sheet.tracks.push_back(std::move(next));
            track = &sheet.tracks.back();
        } else if (command == "TITLE") {
            (track != nullptr ? track->title : sheet.title) = value;
        } else if (command == "PERFORMER") {
            (track != nullptr ? track->performer : sheet.performer) = value;
        } else if (command == "SONGWRITER" && track != nullptr) {
            track->songwriter = value;
        } else if (command == "ISRC" && track != nullptr) {
            track->isrc = value;
        } else if (command == "CATALOG") {
            sheet.catalog = value;
        } else if (command == "REM" && track == nullptr && words.size() > 2) {
            sheet.rem[upper(value)] = rest_of(line, 2);
        } else if (command == "INDEX" && track != nullptr && words.size() > 2 && std::atoi(value.c_str()) == 1) {
            track->file = file;  // EAC can put INDEX 00 in the file before.
            track->start_frames = frames_of(words[2]).value_or(0);
        }
    }
    if (sheet.tracks.empty()) {
        return Error{ErrorCode::parse, "The CUE sheet has no track."};
    }
    return sheet;
}

/// Writes the disc lines, then each track with a FILE line when the file changes.
std::string format_cue_sheet(const CueSheet& sheet) {
    std::string out;
    for (const auto& [name, value] : sheet.rem) {
        const bool spaces = value.find(' ') != std::string::npos;
        out += "REM " + name + " " + (spaces ? cue_quoted(value) : value) + "\r\n";
    }
    if (!sheet.catalog.empty()) {
        out += "CATALOG " + sheet.catalog + "\r\n";
    }
    if (!sheet.performer.empty()) {
        out += "PERFORMER " + cue_quoted(sheet.performer) + "\r\n";
    }
    if (!sheet.title.empty()) {
        out += "TITLE " + cue_quoted(sheet.title) + "\r\n";
    }
    std::optional<std::string> file;
    for (const CueTrack& t : sheet.tracks) {
        if (!file || *file != t.file) {
            out += "FILE " + cue_quoted(t.file) + " " + std::string(file_type(t.file)) + "\r\n";
            file = t.file;
        }
        char number[16];
        std::snprintf(number, sizeof number, "%02d", t.number);
        out += std::string("  TRACK ") + number + " AUDIO\r\n";
        out += "    TITLE " + cue_quoted(t.title) + "\r\n";
        if (!t.performer.empty()) {
            out += "    PERFORMER " + cue_quoted(t.performer) + "\r\n";
        }
        if (!t.songwriter.empty()) {
            out += "    SONGWRITER " + cue_quoted(t.songwriter) + "\r\n";
        }
        if (!t.isrc.empty()) {
            out += "    ISRC " + t.isrc + "\r\n";
        }
        out += "    INDEX 01 " + frames_text(t.start_frames) + "\r\n";
    }
    return out;
}

/// Reads the header lines, the range section and each track section.
Result<EacLog> parse_eac_log(std::string_view bytes) {
    const std::string text = detail::decode_text(bytes);
    const auto lines = lines_of(text);
    EacLog log;
    bool header = false;
    bool range = false;
    EacLogTrack* track = nullptr;
    for (const std::string_view raw : lines) {
        const std::string_view line = detail::trim(raw);
        if (line.empty()) {
            continue;
        }
        if (log.program.empty()) {
            std::string_view program = line;
            for (const std::string_view cut :
                 {std::string_view(" extraction logfile from"), std::string_view(" from ")}) {
                if (const std::size_t at = program.find(cut); at != std::string_view::npos) {
                    program = program.substr(0, at);
                    break;
                }
            }
            log.program = program;
        }
        if (line.find("extraction logfile from") != std::string_view::npos) {
            header = true;
            continue;
        }
        if (!header) {
            continue;
        }
        if (log.artist.empty() && log.album.empty() && log.drive.empty()) {
            if (const std::size_t at = line.find(" / "); at != std::string_view::npos) {
                log.artist = detail::trim(line.substr(0, at));
                log.album = detail::trim(line.substr(at + 3));
                continue;
            }
        }
        if (line.starts_with("Used drive")) {
            log.drive = value_after_colon(line);
        } else if (line.starts_with("Read offset correction")) {
            const std::string_view v = value_after_colon(line);
            int offset = 0;
            if (const auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), offset); ec == std::errc{}) {
                log.read_offset = offset;
            }
        } else if (line.starts_with("Range status")) {
            range = true;
        } else if (const auto n = track_line(line)) {
            range = false;
            log.tracks.push_back({});
            track = &log.tracks.back();
            track->number = *n;
        } else if (line.starts_with("Filename ")) {
            const std::string name(detail::trim(line.substr(9)));
            if (track != nullptr) {
                track->filename = name;
            } else if (range) {
                log.range_file = name;
            }
        } else if (track != nullptr && line.starts_with("Peak level ")) {
            track->peak_percent = detail::parse_double(line.substr(11), false);
        } else if (track != nullptr && line.starts_with("Test CRC ")) {
            track->test_crc = crc_of(line.substr(9));
        } else if (track != nullptr && line.starts_with("Copy CRC ")) {
            track->copy_crc = crc_of(line.substr(9));
        } else if (track != nullptr && line.starts_with("Accurately ripped")) {
            if (const std::size_t at = line.find("confidence "); at != std::string_view::npos) {
                const std::string_view v = line.substr(at + 11);
                int confidence = 0;
                if (std::from_chars(v.data(), v.data() + v.size(), confidence).ec != std::errc{}) {
                    confidence = 0;
                }
                track->accurate_confidence = confidence;
            } else {
                track->accurate_confidence = 0;
            }
        } else if (track != nullptr && line == "Copy OK") {
            track->copy_ok = true;
        }
    }
    if (!header) {
        return Error{ErrorCode::parse, "The text is not an extraction log of EAC or Ripper."};
    }
    return log;
}

/// Reads the log and the CUE sheet, finds the files, and adds the tracks in one transaction.
Result<Report> import_eac_rip(library::Library& library, const std::filesystem::path& log_file,
                              const ImportOptions& options) {
    auto bytes = detail::read_file(log_file);
    if (!bytes) {
        return bytes.error();
    }
    auto log = parse_eac_log(bytes.value());
    if (!log) {
        return log.error();
    }
    if (log.value().tracks.empty() || std::all_of(log.value().tracks.begin(), log.value().tracks.end(),
                                                  [](const EacLogTrack& t) { return t.filename.empty(); })) {
        return Error{ErrorCode::unsupported, log.value().range_file
                                                 ? "The log is of a range rip (one file for the CD). The library "
                                                   "needs one file for each track."
                                                 : "The log has no track files."};
    }
    Report report;
    std::optional<CueSheet> sheet;
    if (const auto cue = find_cue_sheet(log_file)) {
        auto cue_bytes = detail::read_file(*cue);
        if (cue_bytes) {
            if (auto parsed = parse_cue_sheet(cue_bytes.value())) {
                sheet = std::move(parsed).value();
            }
        }
    }
    if (!sheet) {
        report.warnings.push_back("No CUE sheet: the titles come from the file names.");
    }
    const std::filesystem::path folder = log_file.parent_path();
    const auto& log_tracks = log.value().tracks;
    const int total = static_cast<int>(sheet ? sheet->tracks.size() : log_tracks.size());

    auto batch = detail::Batch::begin(library.connection());
    if (!batch) {
        return batch.error();
    }
    for (const EacLogTrack& lt : log_tracks) {
        if (lt.filename.empty()) {
            continue;
        }
        const CueTrack* ct = nullptr;
        if (sheet) {
            for (const CueTrack& c : sheet->tracks) {
                if (c.number == lt.number) {
                    ct = &c;
                }
            }
        }
        auto file = find_track_file(folder, file_name_of(lt.filename));
        if (!file && ct != nullptr) {
            file = find_track_file(folder, file_name_of(ct->file));
        }
        if (!file) {
            report.warnings.push_back("Track " + std::to_string(lt.number) + ": the file " +
                                      std::string(file_name_of(lt.filename)) + " is not in the folder.");
            continue;
        }
        library::Track t;
        t.path = map_path(*file, options.path_prefixes);
        t.track_number = lt.number;
        t.track_total = total;
        t.album = sheet && !sheet->title.empty() ? sheet->title : log.value().album;
        t.album_artist = sheet && !sheet->performer.empty() ? sheet->performer : log.value().artist;
        t.artist = t.album_artist;
        t.title = path_to_utf8(path_from_utf8(file_name_of(lt.filename)).stem());
        if (sheet) {
            t.barcode = sheet->catalog;
            if (const auto date = sheet->rem.find("DATE"); date != sheet->rem.end()) {
                t.date = date->second;
            }
            if (const auto genre = sheet->rem.find("GENRE"); genre != sheet->rem.end()) {
                t.genre = genre->second;
            }
        }
        if (ct != nullptr) {
            if (!ct->title.empty()) {
                t.title = ct->title;
            }
            if (!ct->performer.empty()) {
                t.artist = ct->performer;
            }
            t.composer = ct->songwriter;
            t.isrc = ct->isrc;
        }
        if (auto id = detail::find_or_add(library, t, options, report); !id) {
            return id.error();
        }
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return report;
}

/// Reads the playlist and writes one FILE and TRACK for each entry.
Result<Report> export_cue_sheet(library::Library& library, library::PlaylistId playlist,
                                const std::filesystem::path& file, const ExportOptions& options) {
    auto ids = library.playlist_tracks(playlist);
    if (!ids) {
        return ids.error();
    }
    auto lists = library.playlists();
    if (!lists) {
        return lists.error();
    }
    CueSheet sheet;
    for (const library::Playlist& p : lists.value()) {
        if (p.id == playlist) {
            sheet.title = p.name;
        }
    }
    Report report;
    std::optional<std::string> common_artist;
    bool same_artist = true;
    for (const library::TrackId id : ids.value()) {
        auto track = library.find_track(id);
        if (!track) {
            return track.error();
        }
        if (!track.value()) {
            continue;
        }
        const library::Track& t = *track.value();
        CueTrack ct;
        ct.number = static_cast<int>(sheet.tracks.size()) + 1;
        ct.file = detail::windows_backslashes(path_to_utf8(map_path(t.path, options.path_prefixes)));
        ct.title = t.title;
        ct.performer = t.artist;
        ct.songwriter = t.composer;
        ct.isrc = t.isrc;
        const std::string& artist = t.album_artist.empty() ? t.artist : t.album_artist;
        if (!common_artist) {
            common_artist = artist;
        } else if (*common_artist != artist) {
            same_artist = false;
        }
        sheet.tracks.push_back(std::move(ct));
        ++report.tracks_written;
    }
    if (sheet.tracks.size() > 99) {
        return Error{ErrorCode::invalid_argument, "A CD has at most 99 tracks."};
    }
    if (same_artist && common_artist) {
        sheet.performer = *common_artist;
    }
    if (auto written = detail::write_file(file, format_cue_sheet(sheet)); !written) {
        return written.error();
    }
    report.playlists = 1;
    return report;
}

}  // namespace dc::exchange
