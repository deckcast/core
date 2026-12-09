// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/serato.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <system_error>

#include "common.hpp"

namespace dc::exchange {

namespace {

/// The version text of a crate file.
constexpr std::string_view crate_version = "1.0/Serato ScratchLive Crate";

/// The separator of parent and child names in a crate file name.
constexpr std::string_view crate_separator = "%%";

/// The deepest nesting of records that the parser reads.
constexpr int max_depth = 16;

/// Reads a 32-bit big-endian integer.
std::uint32_t read_u32(std::string_view b, std::size_t at) noexcept {
    return (static_cast<std::uint32_t>(static_cast<unsigned char>(b[at])) << 24U) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[at + 1])) << 16U) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[at + 2])) << 8U) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(b[at + 3]));
}

/// Appends a 32-bit big-endian integer.
void write_u32(std::string& out, std::uint32_t v) {
    out.push_back(static_cast<char>((v >> 24U) & 0xFFU));
    out.push_back(static_cast<char>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<char>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<char>(v & 0xFFU));
}

/// Converts UTF-16BE bytes to UTF-8. Unpaired surrogates become U+FFFD.
std::string utf16be_to_utf8(std::string_view b) {
    std::string out;
    out.reserve(b.size() / 2);
    const auto unit = [&](std::size_t i) {
        return static_cast<std::uint32_t>((static_cast<unsigned char>(b[i]) << 8U) |
                                          static_cast<unsigned char>(b[i + 1]));
    };
    for (std::size_t i = 0; i + 1 < b.size(); i += 2) {
        std::uint32_t c = unit(i);
        if (c >= 0xD800U && c <= 0xDBFFU && i + 3 < b.size()) {
            const std::uint32_t low = unit(i + 2);
            if (low >= 0xDC00U && low <= 0xDFFFU) {
                c = 0x10000U + ((c - 0xD800U) << 10U) + (low - 0xDC00U);
                i += 2;
            } else {
                c = 0xFFFDU;
            }
        } else if (c >= 0xD800U && c <= 0xDFFFU) {
            c = 0xFFFDU;
        }
        if (c < 0x80U) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800U) {
            out.push_back(static_cast<char>(0xC0U | (c >> 6U)));
            out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
        } else if (c < 0x10000U) {
            out.push_back(static_cast<char>(0xE0U | (c >> 12U)));
            out.push_back(static_cast<char>(0x80U | ((c >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
        } else {
            out.push_back(static_cast<char>(0xF0U | (c >> 18U)));
            out.push_back(static_cast<char>(0x80U | ((c >> 12U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | ((c >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
        }
    }
    return out;
}

/// Converts UTF-8 to UTF-16BE bytes. Invalid bytes become U+FFFD.
std::string utf8_to_utf16be(std::string_view s) {
    std::string out;
    out.reserve(s.size() * 2);
    const auto put = [&](std::uint32_t u) {
        out.push_back(static_cast<char>((u >> 8U) & 0xFFU));
        out.push_back(static_cast<char>(u & 0xFFU));
    };
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        std::uint32_t code = 0xFFFDU;
        std::size_t len = 1;
        if (c < 0x80U) {
            code = c;
        } else if ((c & 0xE0U) == 0xC0U && i + 1 < s.size()) {
            code = ((c & 0x1FU) << 6U) | (static_cast<unsigned char>(s[i + 1]) & 0x3FU);
            len = 2;
        } else if ((c & 0xF0U) == 0xE0U && i + 2 < s.size()) {
            code = ((c & 0x0FU) << 12U) | ((static_cast<unsigned char>(s[i + 1]) & 0x3FU) << 6U) |
                   (static_cast<unsigned char>(s[i + 2]) & 0x3FU);
            len = 3;
        } else if ((c & 0xF8U) == 0xF0U && i + 3 < s.size()) {
            code = ((c & 0x07U) << 18U) | ((static_cast<unsigned char>(s[i + 1]) & 0x3FU) << 12U) |
                   ((static_cast<unsigned char>(s[i + 2]) & 0x3FU) << 6U) |
                   (static_cast<unsigned char>(s[i + 3]) & 0x3FU);
            len = 4;
        }
        if (code >= 0x10000U && code <= 0x10FFFFU) {
            code -= 0x10000U;
            put(0xD800U + (code >> 10U));
            put(0xDC00U + (code & 0x3FFU));
        } else {
            put(code);
        }
        i += len;
    }
    return out;
}

/// Reads the records in the bytes, to the given depth.
Result<std::vector<SeratoRecord>> parse_records(std::string_view b, int depth) {
    std::vector<SeratoRecord> out;
    std::size_t at = 0;
    while (at < b.size()) {
        if (b.size() - at < 8) {
            return Error{ErrorCode::parse, "A Serato record is cut at its header."};
        }
        SeratoRecord r;
        r.tag = std::string(b.substr(at, 4));
        const std::uint32_t length = read_u32(b, at + 4);
        at += 8;
        if (length > b.size() - at) {
            return Error{ErrorCode::parse, "The Serato record " + r.tag + " goes past the end of the file."};
        }
        const std::string_view data = b.substr(at, length);
        at += length;
        switch (r.tag[0]) {
            case 't':
            case 'p':
            case 'v': r.text = utf16be_to_utf8(data); break;
            case 'u':
                if (data.size() >= 4) {
                    r.number = read_u32(data, 0);
                }
                break;
            case 's':
                if (data.size() >= 2) {
                    r.number = (static_cast<std::uint32_t>(static_cast<unsigned char>(data[0])) << 8U) |
                               static_cast<unsigned char>(data[1]);
                }
                break;
            case 'b':
                if (!data.empty()) {
                    r.number = static_cast<unsigned char>(data[0]);
                }
                break;
            case 'o':
            case 'r': {
                if (depth >= max_depth) {
                    return Error{ErrorCode::parse, "The Serato records are nested too deep."};
                }
                auto children = parse_records(data, depth + 1);
                if (!children) {
                    return children.error();
                }
                r.children = std::move(children).value();
                break;
            }
            default: break;  // A type that this code does not know: the record is kept by its tag.
        }
        out.push_back(std::move(r));
    }
    return out;
}

/// Gives the text of the first child record with the tag, or empty.
std::string child_text(const SeratoRecord& r, std::string_view tag) {
    for (const SeratoRecord& c : r.children) {
        if (c.tag == tag) {
            return c.text;
        }
    }
    return {};
}

/// Gives the number of the first child record with the tag, or no value.
std::optional<std::uint32_t> child_number(const SeratoRecord& r, std::string_view tag) {
    for (const SeratoRecord& c : r.children) {
        if (c.tag == tag) {
            return c.number;
        }
    }
    return std::nullopt;
}

/// Reads a decimal number at the start of the text, for example "128.00" or "320.0kbps".
std::optional<double> leading_number(std::string_view text) {
    return detail::parse_double(text, false);
}

/// Reads a length "mm:ss.cc" or "hh:mm:ss" as milliseconds.
std::int64_t parse_length(std::string_view text) {
    double total = 0.0;
    bool any = false;
    while (!text.empty()) {
        const std::size_t colon = text.find(':');
        auto part = leading_number(text.substr(0, colon));
        if (!part) {
            return 0;
        }
        total = total * 60.0 + *part;
        any = true;
        text = colon == std::string_view::npos ? std::string_view{} : text.substr(colon + 1);
    }
    return any ? std::llround(total * 1000.0) : 0;
}

/// Gives the path of a Serato entry on this computer.
std::filesystem::path serato_path(const std::string& entry, const std::filesystem::path& root) {
    std::string relative = entry;
    while (!relative.empty() && relative.front() == '/') {
        relative.erase(0, 1);
    }
    return (root / path_from_utf8(relative)).lexically_normal();
}

/// Gives the path of a library track relative to the root, with "/" separators, or no value when
/// the track is not below the root.
std::optional<std::string> entry_of(const std::filesystem::path& path, const std::filesystem::path& root) {
    const std::filesystem::path rel = path.lexically_normal().lexically_relative(root.lexically_normal());
    if (rel.empty()) {
        return std::nullopt;
    }
    const std::u8string g = rel.generic_u8string();
    std::string text(g.begin(), g.end());
    if (text.starts_with("..")) {
        return std::nullopt;
    }
    return text;
}

/// Reads a track record of "database V2".
library::Track read_track(const SeratoRecord& r, const std::filesystem::path& path) {
    library::Track t;
    t.path = path;
    t.title = child_text(r, "tsng");
    t.artist = child_text(r, "tart");
    t.album = child_text(r, "talb");
    t.genre = child_text(r, "tgen");
    t.comment = child_text(r, "tcom");
    t.grouping = child_text(r, "tgrp");
    t.label = child_text(r, "tlbl");
    t.composer = child_text(r, "tcmp");
    t.key = child_text(r, "tkey");
    t.date = child_text(r, "ttyr");
    t.length_ms = parse_length(child_text(r, "tlen"));
    if (auto bpm = leading_number(child_text(r, "tbpm")); bpm && *bpm > 0.0) {
        t.bpm = *bpm;
    }
    if (auto kbps = leading_number(child_text(r, "tbit")); kbps && *kbps > 0.0) {
        t.bitrate_kbps = static_cast<int>(std::lround(*kbps));
    }
    if (auto khz = leading_number(child_text(r, "tsmp")); khz && *khz > 0.0) {
        t.sample_rate = static_cast<int>(std::lround(*khz < 1000.0 ? *khz * 1000.0 : *khz));
    }
    if (auto added = child_number(r, "uadd"); added && *added > 0) {
        t.date_added_ms = static_cast<std::int64_t>(*added) * 1000;
    }
    return t;
}

/// Finds the crate with the name in the parent, or makes it.
Result<library::CrateId> crate_for(library::Library& library, std::vector<library::Crate>& known,
                                   const std::string& name, std::optional<library::CrateId> parent, Report& report) {
    for (const library::Crate& c : known) {
        if (c.name == name && c.parent == parent) {
            return c.id;
        }
    }
    auto id = library.create_crate(name, parent);
    if (!id) {
        return id.error();
    }
    known.push_back({id.value(), name, parent});
    ++report.crates;
    return id.value();
}

/// Makes a file name from crate names: the names joined with "%%", with characters that file
/// systems do not permit changed to "-".
std::string crate_file_name(const std::vector<std::string>& names) {
    std::string out;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i > 0) {
            out += crate_separator;
        }
        for (char c : names[i]) {
            if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
                c == '|') {
                c = '-';
            }
            out.push_back(c);
        }
    }
    return out + ".crate";
}

/// Gives the bytes of a crate file with the entries.
std::string crate_bytes(const std::vector<std::string>& entries) {
    std::vector<SeratoRecord> records;
    records.push_back({"vrsn", std::string(crate_version), 0, {}});
    SeratoRecord sort{"osrt", {}, 0, {{"tvcn", "song", 0, {}}, {"brev", {}, 0, {}}}};
    records.push_back(std::move(sort));
    for (const char* column : {"song", "artist", "bpm", "key", "album", "length"}) {
        records.push_back({"ovct", {}, 0, {{"tvcn", column, 0, {}}, {"tvcw", "0", 0, {}}}});
    }
    for (const std::string& e : entries) {
        records.push_back({"otrk", {}, 0, {{"ptrk", e, 0, {}}}});
    }
    return format_serato_records(records);
}

/// Gives the names from the top crate down to the crate.
std::vector<std::string> crate_names(
    const std::map<std::int64_t, std::pair<std::string, std::optional<std::int64_t>>>& all, std::int64_t id) {
    std::vector<std::string> names;
    std::optional<std::int64_t> at = id;
    for (int guard = 0; at && guard < 64; ++guard) {
        const auto found = all.find(*at);
        if (found == all.end()) {
            break;
        }
        names.push_back(found->second.first);
        at = found->second.second;
    }
    std::reverse(names.begin(), names.end());
    return names;
}

}  // namespace

/// Reads from depth 0.
Result<std::vector<SeratoRecord>> parse_serato_records(std::string_view bytes) {
    return parse_records(bytes, 0);
}

/// Writes each record with its tag and length. The type comes from the first letter of the tag.
std::string format_serato_records(const std::vector<SeratoRecord>& records) {
    std::string out;
    for (const SeratoRecord& r : records) {
        std::string data;
        switch (r.tag.empty() ? '\0' : r.tag[0]) {
            case 't':
            case 'p':
            case 'v': data = utf8_to_utf16be(r.text); break;
            case 'u': write_u32(data, r.number); break;
            case 's':
                data.push_back(static_cast<char>((r.number >> 8U) & 0xFFU));
                data.push_back(static_cast<char>(r.number & 0xFFU));
                break;
            case 'b': data.push_back(static_cast<char>(r.number & 0xFFU)); break;
            default: data = format_serato_records(r.children); break;
        }
        std::string tag = r.tag;
        tag.resize(4, ' ');
        out += tag;
        write_u32(out, static_cast<std::uint32_t>(data.size()));
        out += data;
    }
    return out;
}

/// The root name and root folder of the absolute path.
std::filesystem::path serato_volume_root(const std::filesystem::path& serato_folder) {
    const std::filesystem::path absolute = std::filesystem::absolute(serato_folder);
    std::filesystem::path root = absolute.root_name();
    root /= absolute.root_directory();
    return root.empty() ? std::filesystem::path("/") : root;
}

/// Reads the database, then each crate file in the order of the names, in one transaction.
Result<Report> import_serato(library::Library& library, const std::filesystem::path& serato_folder,
                             const ImportOptions& options, std::optional<std::filesystem::path> volume_root) {
    const std::filesystem::path root = volume_root.value_or(serato_volume_root(serato_folder));
    auto batch = detail::Batch::begin(library.connection());
    if (!batch) {
        return batch.error();
    }
    Report report;
    std::map<std::string, library::TrackId> by_entry;
    auto database = detail::read_file(serato_folder / "database V2");
    if (database) {
        auto records = parse_serato_records(database.value());
        if (!records) {
            return records.error();
        }
        for (const SeratoRecord& r : records.value()) {
            if (r.tag != "otrk") {
                continue;
            }
            const std::string entry = child_text(r, "pfil");
            if (entry.empty()) {
                continue;
            }
            const library::Track incoming = read_track(r, map_path(serato_path(entry, root), options.path_prefixes));
            auto id = detail::find_or_add(library, incoming, options, report);
            if (!id) {
                return id.error();
            }
            by_entry[entry] = id.value();
        }
    } else if (database.error().code != ErrorCode::not_found) {
        return database.error();
    } else {
        report.warnings.push_back("The folder has no \"database V2\" file. Only the crates are imported.");
    }

    std::vector<std::filesystem::path> crate_files;
    std::error_code ec;
    for (const auto& item : std::filesystem::directory_iterator(serato_folder / "Subcrates", ec)) {
        if (item.is_regular_file(ec) && item.path().extension() == ".crate") {
            crate_files.push_back(item.path());
        }
    }
    std::sort(crate_files.begin(), crate_files.end());
    auto existing = library.crates();
    if (!existing) {
        return existing.error();
    }
    std::vector<library::Crate> known = std::move(existing).value();
    for (const std::filesystem::path& file : crate_files) {
        auto bytes = detail::read_file(file);
        if (!bytes) {
            return bytes.error();
        }
        auto records = parse_serato_records(bytes.value());
        if (!records) {
            report.warnings.push_back("The crate " + path_to_utf8(file.filename()) +
                                      " is not correct: " + records.error().message);
            continue;
        }
        std::optional<library::CrateId> parent;
        std::string name = path_to_utf8(file.stem());
        std::size_t start = 0;
        library::CrateId crate = 0;
        while (true) {
            const std::size_t sep = name.find(crate_separator, start);
            auto id = crate_for(library, known, name.substr(start, sep - start), parent, report);
            if (!id) {
                return id.error();
            }
            crate = id.value();
            if (sep == std::string::npos) {
                break;
            }
            parent = crate;
            start = sep + crate_separator.size();
        }
        std::vector<library::TrackId> tracks;
        for (const SeratoRecord& r : records.value()) {
            if (r.tag != "otrk") {
                continue;
            }
            const std::string entry = child_text(r, "ptrk");
            if (entry.empty()) {
                continue;
            }
            const auto found = by_entry.find(entry);
            if (found != by_entry.end()) {
                tracks.push_back(found->second);
                continue;
            }
            library::Track t;
            t.path = map_path(serato_path(entry, root), options.path_prefixes);
            auto id = detail::find_or_add(library, t, options, report);
            if (!id) {
                return id.error();
            }
            by_entry[entry] = id.value();
            tracks.push_back(id.value());
        }
        if (auto added = library.add_to_crate(crate, tracks); !added) {
            return added.error();
        }
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return report;
}

/// Writes one crate file for each crate, and for each playlist when asked.
Result<Report> export_serato_crates(library::Library& library, const std::filesystem::path& serato_folder,
                                    const ExportOptions& options, bool playlists,
                                    std::optional<std::filesystem::path> volume_root) {
    const std::filesystem::path root = volume_root.value_or(serato_volume_root(serato_folder));
    Report report;
    const auto entries_of = [&](const std::vector<library::TrackId>& ids) -> Result<std::vector<std::string>> {
        std::vector<std::string> out;
        for (const library::TrackId id : ids) {
            auto t = library.find_track(id);
            if (!t) {
                return t.error();
            }
            if (!t.value()) {
                continue;
            }
            const auto path = map_path(t.value()->path, options.path_prefixes);
            if (auto entry = entry_of(path, root)) {
                out.push_back(*entry);
            } else {
                report.warnings.push_back("The track " + path_to_utf8(path) +
                                          " is not on the drive of the Serato folder.");
            }
        }
        return out;
    };
    const auto write_crate = [&](const std::vector<std::string>& names,
                                 const std::vector<library::TrackId>& ids) -> Result<void> {
        auto entries = entries_of(ids);
        if (!entries) {
            return entries.error();
        }
        report.tracks_written += static_cast<int>(entries.value().size());
        return detail::write_file(serato_folder / "Subcrates" / path_from_utf8(crate_file_name(names)),
                                  crate_bytes(entries.value()));
    };

    auto crates = library.crates();
    if (!crates) {
        return crates.error();
    }
    std::map<std::int64_t, std::pair<std::string, std::optional<std::int64_t>>> crate_tree;
    for (const library::Crate& c : crates.value()) {
        crate_tree[c.id] = {c.name, c.parent};
    }
    for (const library::Crate& c : crates.value()) {
        auto ids = library.crate_tracks(c.id);
        if (!ids) {
            return ids.error();
        }
        if (auto written = write_crate(crate_names(crate_tree, c.id), ids.value()); !written) {
            return written.error();
        }
        ++report.crates;
    }
    if (playlists) {
        auto lists = library.playlists();
        if (!lists) {
            return lists.error();
        }
        std::map<std::int64_t, std::pair<std::string, std::optional<std::int64_t>>> tree;
        for (const library::Playlist& p : lists.value()) {
            tree[p.id] = {p.name, p.parent};
        }
        for (const library::Playlist& p : lists.value()) {
            if (p.is_folder) {
                continue;
            }
            auto ids = library.playlist_tracks(p.id);
            if (!ids) {
                return ids.error();
            }
            if (auto written = write_crate(crate_names(tree, p.id), ids.value()); !written) {
                return written.error();
            }
            ++report.playlists;
        }
    }
    return report;
}

}  // namespace dc::exchange
