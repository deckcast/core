// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "common.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iterator>
#include <locale>
#include <sstream>
#include <system_error>
#include <utility>

namespace dc::exchange {

/// Compares the generic UTF-8 form of the path with each prefix.
std::filesystem::path map_path(const std::filesystem::path& path, const std::vector<PathPrefix>& prefixes) {
    if (prefixes.empty()) {
        return path;
    }
    const std::u8string generic = path.generic_u8string();
    const std::string text(generic.begin(), generic.end());
    for (const PathPrefix& p : prefixes) {
        if (!p.from.empty() && text.starts_with(p.from)) {
            return path_from_utf8(p.to + text.substr(p.from.size()));
        }
    }
    return path;
}

}  // namespace dc::exchange

namespace dc::exchange::detail {

namespace {

/// Gives the value of a hexadecimal digit, or -1.
int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/// Copies a text field when the incoming value is not empty.
void merge_text(std::string& into, const std::string& from) {
    if (!from.empty()) {
        into = from;
    }
}

/// Copies an optional field when the incoming value is set.
template <class T>
void merge_optional(std::optional<T>& into, const std::optional<T>& from) {
    if (from) {
        into = from;
    }
}

/// Copies the fields of the incoming track that have a value. The date added stays.
void merge(library::Track& into, const library::Track& from) {
    merge_text(into.title, from.title);
    merge_text(into.artist, from.artist);
    merge_text(into.album, from.album);
    merge_text(into.album_artist, from.album_artist);
    merge_text(into.genre, from.genre);
    merge_text(into.composer, from.composer);
    merge_text(into.comment, from.comment);
    merge_text(into.grouping, from.grouping);
    merge_text(into.label, from.label);
    merge_text(into.isrc, from.isrc);
    merge_text(into.catalog_number, from.catalog_number);
    merge_text(into.barcode, from.barcode);
    merge_text(into.key, from.key);
    merge_text(into.date, from.date);
    merge_optional(into.track_number, from.track_number);
    merge_optional(into.track_total, from.track_total);
    merge_optional(into.disc_number, from.disc_number);
    merge_optional(into.disc_total, from.disc_total);
    merge_optional(into.bpm, from.bpm);
    merge_optional(into.replay_gain_track, from.replay_gain_track);
    merge_optional(into.replay_gain_album, from.replay_gain_album);
    merge_optional(into.color, from.color);
    if (from.length_ms > 0) {
        into.length_ms = from.length_ms;
    }
    if (from.bitrate_kbps > 0) {
        into.bitrate_kbps = from.bitrate_kbps;
    }
    if (from.sample_rate > 0) {
        into.sample_rate = from.sample_rate;
    }
    if (from.rating > 0) {
        into.rating = from.rating;
    }
}

}  // namespace

/// Checks each sequence of lead and continuation bytes. Overlong forms and surrogates are not valid.
bool is_utf8(std::string_view text) noexcept {
    usize i = 0;
    while (i < text.size()) {
        const auto c = static_cast<unsigned char>(text[i]);
        usize extra = 0;
        u32 code = 0;
        if (c < 0x80) {
            ++i;
            continue;
        }
        if ((c & 0xE0U) == 0xC0U) {
            extra = 1;
            code = c & 0x1FU;
        } else if ((c & 0xF0U) == 0xE0U) {
            extra = 2;
            code = c & 0x0FU;
        } else if ((c & 0xF8U) == 0xF0U) {
            extra = 3;
            code = c & 0x07U;
        } else {
            return false;
        }
        if (i + extra >= text.size()) {
            return false;  // The sequence is cut at the end.
        }
        for (usize k = 1; k <= extra; ++k) {
            const auto cc = static_cast<unsigned char>(text[i + k]);
            if ((cc & 0xC0U) != 0x80U) {
                return false;
            }
            code = (code << 6U) | (cc & 0x3FU);
        }
        const u32 minimum = extra == 1 ? 0x80U : extra == 2 ? 0x800U : 0x10000U;
        if (code < minimum || code > 0x10FFFFU || (code >= 0xD800U && code <= 0xDFFFU)) {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

/// Each byte is its code point.
std::string latin1_to_utf8(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x80) {
            out.push_back(ch);
        } else {
            out.push_back(static_cast<char>(0xC0U | (c >> 6U)));
            out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
        }
    }
    return out;
}

/// Keeps valid UTF-8, and converts other text from Latin-1.
std::string to_utf8(std::string_view text) {
    return is_utf8(text) ? std::string(text) : latin1_to_utf8(text);
}

/// Removes white space at both ends.
std::string_view trim(std::string_view text) noexcept {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && space(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

/// Uses a stream with the classic locale.
std::optional<f64> parse_double(std::string_view text, bool whole) {
    text = trim(text);
    if (text.empty()) {
        return std::nullopt;
    }
    std::istringstream in{std::string(text)};
    in.imbue(std::locale::classic());
    f64 value = 0.0;
    in >> value;
    if (in.fail()) {
        return std::nullopt;
    }
    if (whole && in.peek() != std::char_traits<char>::eof()) {
        return std::nullopt;
    }
    return value;
}

/// Joins the two bytes of each unit in the order of big_endian, and encodes each code point.
std::string utf16_to_utf8(std::string_view b, bool big_endian) {
    std::string out;
    out.reserve(b.size() / 2);
    const auto unit = [&](usize i) {
        const auto first = static_cast<u32>(static_cast<unsigned char>(b[i]));
        const auto second = static_cast<u32>(static_cast<unsigned char>(b[i + 1]));
        return big_endian ? (first << 8U) | second : (second << 8U) | first;
    };
    for (usize i = 0; i + 1 < b.size(); i += 2) {
        u32 c = unit(i);
        if (c >= 0xD800U && c <= 0xDBFFU && i + 3 < b.size()) {
            const u32 low = unit(i + 2);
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

/// Removes a byte order mark and decodes UTF-16 or UTF-8. Other text is read as Latin-1.
std::string decode_text(std::string_view bytes) {
    if (bytes.starts_with("\xFF\xFE")) {
        return utf16_to_utf8(bytes.substr(2), false);
    }
    if (bytes.starts_with("\xFE\xFF")) {
        return utf16_to_utf8(bytes.substr(2), true);
    }
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        bytes.remove_prefix(3);
    }
    return to_utf8(bytes);
}

/// Checks for a drive ("X:" and a backslash) or two backslashes (a network path) at the start.
std::string windows_separators(std::string text) {
    const bool drive = text.size() >= 3 && text[1] == ':' && text[2] == '\\' &&
                       ((text[0] >= 'A' && text[0] <= 'Z') || (text[0] >= 'a' && text[0] <= 'z'));
    const bool unc = text.starts_with("\\\\");
    if (drive || unc) {
        std::replace(text.begin(), text.end(), '\\', '/');
    }
    return text;
}

/// Reads "YYYY-MM-DD HH:MM:SS" (more digits after it are ignored) as a local time, and gives ms
/// since 1970 (UTC). Gives no value for other text.
std::optional<s64> local_time_ms(std::string_view text) {
    text = detail::trim(text);
    if (text.size() < 19 || text[4] != '-' || text[7] != '-' || (text[10] != ' ' && text[10] != 'T') ||
        text[13] != ':' || text[16] != ':') {
        return std::nullopt;
    }
    const auto part = [&](usize at, usize n) -> std::optional<int> {
        int v = 0;
        const auto [end, ec] = std::from_chars(text.data() + at, text.data() + at + n, v);
        if (ec != std::errc{} || end != text.data() + at + n) {
            return std::nullopt;
        }
        return v;
    };
    const auto y = part(0, 4);
    const auto mo = part(5, 2);
    const auto d = part(8, 2);
    const auto h = part(11, 2);
    const auto mi = part(14, 2);
    const auto s = part(17, 2);
    if (!y || !mo || !d || !h || !mi || !s || *mo < 1 || *mo > 12 || *d < 1 || *d > 31) {
        return std::nullopt;
    }
    std::tm tm{};
    tm.tm_year = *y - 1900;
    tm.tm_mon = *mo - 1;
    tm.tm_mday = *d;
    tm.tm_hour = *h;
    tm.tm_min = *mi;
    tm.tm_sec = *s;
    tm.tm_isdst = -1;  // The C library finds daylight saving time.
    const std::time_t t = std::mktime(&tm);
    if (t == static_cast<std::time_t>(-1)) {
        return std::nullopt;
    }
    return static_cast<s64>(t) * 1000;
}

/// Changes "/" to backslashes when the text starts with a drive letter and "/".
std::string windows_backslashes(std::string text) {
    const bool drive = text.size() >= 3 && text[1] == ':' && text[2] == '/' &&
                       ((text[0] >= 'A' && text[0] <= 'Z') || (text[0] >= 'a' && text[0] <= 'z'));
    if (drive) {
        std::replace(text.begin(), text.end(), '/', '\\');
    }
    return text;
}

/// Replaces each valid "%XX" with its byte.
std::string percent_decode(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (usize i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            const int hi = hex_value(text[i + 1]);
            const int lo = hex_value(text[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>(hi * 16 + lo));
                i += 2;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

/// Escapes the bytes that a URL path cannot hold.
std::string file_url(const std::filesystem::path& path) {
    const std::u8string generic = path.generic_u8string();
    std::string out = "file://localhost";
    if (generic.empty() || generic.front() != u8'/') {
        out.push_back('/');
    }
    constexpr char digits[] = "0123456789ABCDEF";
    for (const char8_t ch : generic) {
        const auto c = static_cast<unsigned char>(ch);
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                           c == '.' || c == '_' || c == '~' || c == '/' || c == ':';
        if (plain) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(digits[c >> 4U]);
            out.push_back(digits[c & 0x0FU]);
        }
    }
    return out;
}

/// Removes the scheme and host, decodes the escapes and removes the "/" before a drive letter.
std::optional<std::filesystem::path> path_from_file_url(std::string_view url) {
    std::string_view rest;
    if (url.starts_with("file://localhost")) {
        rest = url.substr(16);
    } else if (url.starts_with("file://")) {
        rest = url.substr(7);
    } else {
        return std::nullopt;
    }
    std::string decoded = percent_decode(rest);
    // "/C:/Music/x.mp3" is "C:/Music/x.mp3".
    if (decoded.size() > 3 && decoded[0] == '/' && decoded[2] == ':' &&
        ((decoded[1] >= 'A' && decoded[1] <= 'Z') || (decoded[1] >= 'a' && decoded[1] <= 'z'))) {
        decoded.erase(0, 1);
    }
    return path_from_utf8(decoded);
}

/// Reads the bytes of the file.
Result<std::string> read_file(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return Error{ErrorCode::not_found, "The file " + path_to_utf8(file) + " does not exist."};
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return Error{ErrorCode::io, "The file " + path_to_utf8(file) + " cannot be read."};
    }
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/// Writes next to the file, then renames, so that a failed write does not destroy the old file.
Result<void> write_file(const std::filesystem::path& file, std::string_view bytes) {
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            return Error{ErrorCode::io, "The file " + path_to_utf8(temporary) + " cannot be written."};
        }
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            return Error{ErrorCode::io, "The file " + path_to_utf8(temporary) + " cannot be written."};
        }
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        return Error{ErrorCode::io, "The file " + path_to_utf8(file) + " cannot be replaced."};
    }
    return {};
}

/// Starts a transaction when none is open.
Result<Batch> Batch::begin(db::Connection& connection) {
    if (connection.in_transaction()) {
        return Batch(std::nullopt);
    }
    auto t = db::Transaction::begin(connection);
    if (!t) {
        return t.error();
    }
    return Batch(std::move(t).value());
}

/// Commits the transaction of this Batch, if it has one.
Result<void> Batch::commit() {
    return transaction_ ? transaction_->commit() : Result<void>{};
}

/// Looks up the path, then updates or adds the track.
Result<library::TrackId> find_or_add(library::Library& library, const library::Track& incoming,
                                     const ImportOptions& options, Report& report) {
    auto existing = library.find_track_by_path(incoming.path);
    if (!existing) {
        return existing.error();
    }
    if (!existing.value()) {
        library::Track t = incoming;
        t.id = 0;
        auto id = library.add_track(t);
        if (!id) {
            return id.error();
        }
        ++report.tracks_added;
        return id.value();
    }
    library::Track t = *existing.value();
    if (options.update_existing) {
        library::Track merged = t;
        merge(merged, incoming);
        if (merged != t) {
            if (auto updated = library.update_track(merged); !updated) {
                return updated.error();
            }
            ++report.tracks_updated;
        }
    }
    return t.id;
}

/// Reads the statistics of the program and writes the higher count.
Result<void> raise_play_count(library::Library& library, std::string_view app, library::TrackId id, s64 count) {
    auto stats = library.play_stats(app, id);
    if (!stats) {
        return stats.error();
    }
    if (stats.value().play_count >= count) {
        return {};
    }
    library::PlayStats raised = stats.value();
    raised.play_count = count;
    return library.set_play_stats(app, id, raised);
}

}  // namespace dc::exchange::detail
