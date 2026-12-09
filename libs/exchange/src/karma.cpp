// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/folders.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/karma.hpp>

#include <pugixml.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <locale>
#include <set>
#include <sstream>
#include <system_error>

#include "common.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h must come first.
#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace dc::exchange {

namespace {

/// The PowerShell script of karma_export_script(). It tries the Jet 4.0 driver first, then the
/// two ACE drivers.
constexpr std::string_view export_script = R"ps(param($db, $out)
$ErrorActionPreference = 'Stop'
$inv = [Globalization.CultureInfo]::InvariantCulture
$c = $null
foreach ($p in 'Microsoft.Jet.OLEDB.4.0', 'Microsoft.ACE.OLEDB.12.0', 'Microsoft.ACE.OLEDB.16.0') {
  try { $c = New-Object System.Data.OleDb.OleDbConnection("Provider=$p;Data Source=`"$db`";Mode=Read"); $c.Open(); break } catch { $c = $null }
}
if ($c -eq $null) { Write-Error 'No database driver could open the file'; exit 2 }
$w = New-Object System.IO.StreamWriter($out, $false, (New-Object System.Text.UTF8Encoding($false)))
foreach ($n in 'MediaCategories', 'MediaFolders', 'Media', 'Singers', 'SingerHistory', 'FillerHistory') {
  try { $cmd = $c.CreateCommand(); $cmd.CommandText = "SELECT * FROM [$n]"; $r = $cmd.ExecuteReader() } catch { continue }
  $cols = @(); for ($i = 0; $i -lt $r.FieldCount; $i++) { $cols += $r.GetName($i) }
  $w.WriteLine("#TABLE`t$n`t" + ($cols -join "`t"))
  while ($r.Read()) {
    $vals = @()
    for ($i = 0; $i -lt $r.FieldCount; $i++) {
      $v = $r.GetValue($i)
      if ($v -is [DateTime]) { $s = $v.ToString('yyyy-MM-ddTHH:mm:ss', $inv) }
      elseif ($v -is [DBNull]) { $s = '' }
      else { $s = [Convert]::ToString($v, $inv) }
      $vals += ($s -replace "[`t`r`n]", ' ')
    }
    $w.WriteLine($vals -join "`t")
  }
  $r.Close()
}
$w.Close(); $c.Close()
)ps";

/// Splits a line at each tab.
std::vector<std::string_view> split_tabs(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (true) {
        const std::size_t tab = line.find('\t', start);
        if (tab == std::string_view::npos) {
            out.push_back(line.substr(start));
            return out;
        }
        out.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

/// Gives the value of a column, or an empty text when the row has no such column.
std::string_view value_of(const KarmaRow& row, std::string_view column) {
    const auto found = row.find(column);
    return found != row.end() ? std::string_view(detail::trim(found->second)) : std::string_view{};
}

/// Gives the rows of a table, or no rows when the dump has no such table.
const std::vector<KarmaRow>& rows_of(const KarmaTables& tables, std::string_view table) {
    static const std::vector<KarmaRow> none;
    const auto found = tables.find(table);
    return found != tables.end() ? found->second : none;
}

/// Changes a path from Karma into a path of the library.
std::filesystem::path library_path(std::string_view text, const ImportOptions& options) {
    return map_path(path_from_utf8(detail::windows_separators(std::string(text))), options.path_prefixes);
}

/// Finds the crate with the name at the top level, or makes it.
Result<library::CrateId> top_crate(library::Library& library, std::vector<library::Crate>& known,
                                   const std::string& name, Report& report) {
    for (const library::Crate& c : known) {
        if (c.name == name && !c.parent) {
            return c.id;
        }
    }
    auto made = library.create_crate(name);
    if (!made) {
        return made.error();
    }
    known.push_back({made.value(), name, std::nullopt});
    ++report.crates;
    return made.value();
}

/// Gives a number as text without a decimal part when it is whole: 215 or 215.5.
std::string number_text(double value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(15);
    out << value;
    return out.str();
}

/// Gives seconds as "MM:SS", as Karma writes TimeMS.
std::string minutes_seconds(double seconds) {
    const auto whole = static_cast<long long>(std::floor(std::max(0.0, seconds)));
    char text[32];
    std::snprintf(text, sizeof text, "%02lld:%02lld", whole / 60, whole % 60);
    return text;
}

/// Gives a path for Karma: a path with a drive letter ("D:/") gets backslashes, as Windows writes it.
std::string karma_path(const std::filesystem::path& path) {
    std::string text = path_to_utf8(path);
    if (text.size() >= 3 && text[1] == ':' && text[2] == '/') {
        std::replace(text.begin(), text.end(), '/', '\\');
    }
    return text;
}

/// Tells if a DataSet value is true.
bool is_true(std::string_view text) {
    text = detail::trim(text);
    return text == "true" || text == "True" || text == "1" || text == "-1";
}

#if defined(_WIN32)
/// Runs a command line without a window, waits for it and gives its exit code.
Result<unsigned long> run_hidden(std::wstring command) {
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                        &process)) {
        return Error{ErrorCode::not_found, "Windows PowerShell could not start."};
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<unsigned long>(code);
}
#endif

}  // namespace

/// Gives the script constant.
std::string_view karma_export_script() noexcept {
    return export_script;
}

/// Reads the dump line by line. A "#TABLE" line starts a table with its columns.
Result<KarmaTables> parse_karma_tables(std::string_view dump) {
    if (dump.starts_with("\xEF\xBB\xBF")) {
        dump.remove_prefix(3);
    }
    KarmaTables tables;
    std::vector<KarmaRow>* current = nullptr;
    std::vector<std::string> columns;
    std::size_t start = 0;
    int line_number = 0;
    while (start < dump.size()) {
        std::size_t end = dump.find('\n', start);
        if (end == std::string_view::npos) {
            end = dump.size();
        }
        std::string_view line = dump.substr(start, end - start);
        start = end + 1;
        ++line_number;
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line.starts_with("#TABLE\t")) {
            const auto fields = split_tabs(line.substr(7));
            columns.assign(fields.begin() + 1, fields.end());
            current = &tables[std::string(fields.front())];
            continue;
        }
        if (current == nullptr) {
            if (line.empty()) {
                continue;
            }
            return Error{ErrorCode::parse,
                         "Line " + std::to_string(line_number) + " of the Karma dump is before the first table."};
        }
        if (line.empty() && columns.size() > 1) {
            continue;  // Not a row: a row of more than one column has tabs.
        }
        const auto fields = split_tabs(line);
        KarmaRow row;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            row.emplace(columns[i], i < fields.size() ? detail::to_utf8(fields[i]) : std::string{});
        }
        current->push_back(std::move(row));
    }
    return tables;
}

/// Writes the script to the temporary folder and runs it with the 32-bit PowerShell.
Result<KarmaTables> read_karma_database(const std::filesystem::path& mdb) {
#if defined(_WIN32)
    std::error_code ec;
    if (!std::filesystem::exists(mdb, ec)) {
        return Error{ErrorCode::not_found, "The Karma database " + path_to_utf8(mdb) + " does not exist."};
    }
    const auto folder =
        std::filesystem::temp_directory_path(ec) / ("deckcast_karma_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(folder, ec);
    const auto script = folder / "export.ps1";
    const auto dump = folder / "export.tsv";
    if (auto written = detail::write_file(script, export_script); !written) {
        return written.error();
    }
    std::wstring windows(MAX_PATH, L'\0');
    windows.resize(GetWindowsDirectoryW(windows.data(), MAX_PATH));
    std::filesystem::path shell = std::filesystem::path(windows) / L"SysWOW64\\WindowsPowerShell\\v1.0\\powershell.exe";
    if (!std::filesystem::exists(shell, ec)) {
        shell = L"powershell.exe";  // A 32-bit Windows has no SysWOW64.
    }
    const std::wstring command = L"\"" + shell.wstring() + L"\" -NoProfile -ExecutionPolicy Bypass -File \"" +
                                 script.wstring() + L"\" \"" + mdb.wstring() + L"\" \"" + dump.wstring() + L"\"";
    auto ran = run_hidden(command);
    auto text = detail::read_file(dump);
    std::filesystem::remove_all(folder, ec);
    if (!ran) {
        return ran.error();
    }
    if (!text) {
        return Error{ErrorCode::io,
                     "The Karma database could not be read. The Microsoft Access database driver may be missing."};
    }
    return parse_karma_tables(text.value());
#else
    (void)mdb;
    return Error{ErrorCode::unsupported, "Only Windows can read a Karma database (KDB.mdb)."};
#endif
}

/// Uses the Documents known folder on Windows, and HOME/Documents on other systems.
std::optional<std::filesystem::path> karma_data_folder() {
#if defined(_WIN32)
    PWSTR documents = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) {
        CoTaskMemFree(documents);
        return std::nullopt;
    }
    std::filesystem::path folder(documents);
    CoTaskMemFree(documents);
    return folder / L"Karaosoft Data";
#else
    const auto home = environment_variable("HOME");
    if (!home || home->empty()) {
        return std::nullopt;
    }
    return path_from_utf8(*home) / "Documents" / "Karaosoft Data";
#endif
}

/// Adds the songs, the category crates and the plays, in one transaction of the library.
Result<Report> import_karma(library::Library& library, const KarmaTables& tables, const ImportOptions& options) {
    if (!tables.contains("Media")) {
        return Error{ErrorCode::parse, "The Karma data has no Media table."};
    }
    auto batch = detail::Batch::begin(library.connection());
    if (!batch) {
        return batch.error();
    }
    Report report;
    auto existing = library.crates();
    if (!existing) {
        return existing.error();
    }
    std::vector<library::Crate> known = std::move(existing).value();
    for (const KarmaRow& r : rows_of(tables, "MediaCategories")) {
        if (const auto name = value_of(r, "MediaCategory"); !name.empty()) {
            if (auto crate = top_crate(library, known, std::string(name), report); !crate) {
                return crate.error();
            }
        }
    }

    std::map<std::string, library::TrackId, std::less<>> by_path;
    std::map<library::CrateId, std::vector<library::TrackId>> crate_tracks;
    for (const KarmaRow& r : rows_of(tables, "Media")) {
        const auto path = value_of(r, "Path");
        if (path.empty()) {
            continue;
        }
        library::Track t;
        t.path = library_path(path, options);
        t.title = value_of(r, "Title");
        t.artist = value_of(r, "Artist");
        t.catalog_number = value_of(r, "DiscID");
        auto id = detail::find_or_add(library, t, options, report);
        if (!id) {
            return id.error();
        }
        by_path[std::string(path)] = id.value();
        if (const auto category = value_of(r, "MediaCategory"); !category.empty()) {
            auto crate = top_crate(library, known, std::string(category), report);
            if (!crate) {
                return crate.error();
            }
            crate_tracks[crate.value()].push_back(id.value());
        }
    }
    for (const auto& [crate, tracks] : crate_tracks) {
        if (auto added = library.add_to_crate(crate, tracks); !added) {
            return added.error();
        }
    }

    // Only the plays after the newest play of an earlier import.
    auto newest = library.connection().query("SELECT MAX(played_at_ms) FROM play_history WHERE source = ?",
                                             {std::string(karma_history_source)});
    if (!newest) {
        return newest.error();
    }
    const auto& cell = newest.value().rows.at(0).at(0);
    const std::int64_t after = std::holds_alternative<std::int64_t>(cell) ? std::get<std::int64_t>(cell) : 0;
    struct Play {
        std::int64_t at_ms;
        library::TrackId track;
    };
    std::vector<Play> plays;
    for (const char* table : {"SingerHistory", "FillerHistory"}) {
        for (const KarmaRow& r : rows_of(tables, table)) {
            const auto when = detail::local_time_ms(value_of(r, "TimeStamp"));
            if (!when || *when <= after) {
                continue;
            }
            const auto track = by_path.find(value_of(r, "MediaPath"));
            if (track == by_path.end()) {
                continue;  // A song that is no longer in Media.
            }
            plays.push_back({*when, track->second});
        }
    }
    std::stable_sort(plays.begin(), plays.end(), [](const Play& a, const Play& b) { return a.at_ms < b.at_ms; });
    for (const Play& p : plays) {
        if (auto recorded = library.record_play(p.track, p.at_ms, karma_history_source); !recorded) {
            return recorded.error();
        }
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return report;
}

/// Reads the dtPlayList records below the root with pugixml, and sorts them by Place.
Result<std::vector<KarmaPlaylistItem>> parse_karma_playlist(std::string_view xml) {
    pugi::xml_document doc;
    const auto parsed = doc.load_buffer(xml.data(), xml.size());
    if (!parsed) {
        return Error{ErrorCode::parse, std::string("The Karma playlist is not valid XML: ") + parsed.description()};
    }
    const auto number = [](const pugi::xml_node& record, const char* name) {
        return detail::parse_double(detail::trim(record.child_value(name))).value_or(0.0);
    };
    std::vector<std::pair<double, KarmaPlaylistItem>> rows;
    for (const pugi::xml_node record : doc.document_element().children("dtPlayList")) {
        KarmaPlaylistItem item;
        item.path = detail::trim(record.child_value("Path"));
        if (item.path.empty()) {
            continue;
        }
        item.singer = record.child_value("Singer");
        item.title = record.child_value("Title");
        item.artist = record.child_value("Artist");
        item.disc_id = record.child_value("DiscID");
        item.time_s = number(record, "Time");
        item.auto_play = is_true(record.child_value("AP"));
        item.pitch = number(record, "Pitch");
        item.tempo = number(record, "Tempo");
        item.start_s = number(record, "StartPoint");
        item.end_s = number(record, "EndPoint");
        rows.emplace_back(number(record, "Place"), std::move(item));
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<KarmaPlaylistItem> out;
    out.reserve(rows.size());
    for (auto& row : rows) {
        out.push_back(std::move(row.second));
    }
    return out;
}

/// Builds the dsShow document with pugixml, so that the text is escaped.
std::string format_karma_playlist(const std::vector<KarmaPlaylistItem>& items) {
    pugi::xml_document doc;
    auto declaration = doc.append_child(pugi::node_declaration);
    declaration.append_attribute("version") = "1.0";
    declaration.append_attribute("standalone") = "yes";
    auto root = doc.append_child("dsShow");
    int place = 1;
    for (const KarmaPlaylistItem& item : items) {
        auto record = root.append_child("dtPlayList");
        const auto add = [&](const char* name, const std::string& value) {
            record.append_child(name).text().set(value.c_str());
        };
        add("Place", std::to_string(place++));
        add("Singer", item.singer);
        add("Path", item.path);
        add("Title", item.title);
        add("Artist", item.artist);
        add("DiscID", item.disc_id);
        add("Time", number_text(item.time_s));
        add("TimeMS", minutes_seconds(item.time_s));
        add("AP", item.auto_play ? "true" : "false");
        add("Pitch", number_text(item.pitch));
        add("Tempo", number_text(item.tempo));
        add("StartPoint", number_text(item.start_s));
        add("EndPoint", number_text(item.end_s));
    }
    std::ostringstream out;
    doc.save(out, "  ", pugi::format_default, pugi::encoding_utf8);
    return out.str();
}

/// Reads the file, finds or adds each track, then makes the playlist with the tracks in order.
Result<library::PlaylistId> import_karma_playlist(library::Library& library, const std::filesystem::path& file,
                                                  const ImportOptions& options, Report& report) {
    auto text = detail::read_file(file);
    if (!text) {
        return text.error();
    }
    auto items = parse_karma_playlist(text.value());
    if (!items) {
        return items.error();
    }
    auto batch = detail::Batch::begin(library.connection());
    if (!batch) {
        return batch.error();
    }
    std::vector<library::TrackId> ids;
    ids.reserve(items.value().size());
    for (const KarmaPlaylistItem& item : items.value()) {
        library::Track t;
        t.path = library_path(item.path, options);
        t.title = item.title;
        t.artist = item.artist;
        t.catalog_number = item.disc_id;
        t.length_ms = std::llround(std::max(0.0, item.time_s) * 1000.0);
        auto id = detail::find_or_add(library, t, options, report);
        if (!id) {
            return id.error();
        }
        ids.push_back(id.value());
    }
    auto created = library.create_playlist(path_to_utf8(file.stem()));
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

/// Reads the tracks of the playlist and writes them as dtPlayList records.
Result<Report> export_karma_playlist(library::Library& library, library::PlaylistId playlist,
                                     const std::filesystem::path& file, const ExportOptions& options) {
    auto ids = library.playlist_tracks(playlist);
    if (!ids) {
        return ids.error();
    }
    Report report;
    std::vector<KarmaPlaylistItem> items;
    for (const library::TrackId id : ids.value()) {
        auto track = library.find_track(id);
        if (!track) {
            return track.error();
        }
        if (!track.value()) {
            continue;
        }
        const library::Track& t = *track.value();
        KarmaPlaylistItem item;
        item.path = karma_path(map_path(t.path, options.path_prefixes));
        item.title = t.title;
        item.artist = t.artist;
        item.disc_id = t.catalog_number;
        item.time_s = static_cast<double>(t.length_ms) / 1000.0;
        items.push_back(std::move(item));
        ++report.tracks_written;
    }
    if (auto written = detail::write_file(file, format_karma_playlist(items)); !written) {
        return written.error();
    }
    report.playlists = 1;
    return report;
}

}  // namespace dc::exchange
