// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers that the importers and exporters share. Internal to dc_exchange.

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/exchange/exchange.hpp>
#include <deckcast/library/library.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace dc::exchange::detail {

/// Tells if the bytes are valid UTF-8.
[[nodiscard]] bool is_utf8(std::string_view text) noexcept;

/// Converts ISO 8859-1 (Latin-1) text to UTF-8.
[[nodiscard]] std::string latin1_to_utf8(std::string_view text);

/// Gives the text as UTF-8: valid UTF-8 stays, other text is read as Latin-1.
[[nodiscard]] std::string to_utf8(std::string_view text);

/// Converts UTF-16 bytes (big or little endian, without a byte order mark) to UTF-8. Unpaired
/// surrogates become U+FFFD.
[[nodiscard]] std::string utf16_to_utf8(std::string_view bytes, bool big_endian);

/// Gives the text of a file as UTF-8: a byte order mark selects UTF-16LE, UTF-16BE or UTF-8; text
/// without one goes through to_utf8().
[[nodiscard]] std::string decode_text(std::string_view bytes);

/// Removes spaces, tabs and line ends at the two ends, with trim() of dc_base.
using text::trim;

/// Reads a decimal number with a point as the decimal sign, in all locales. With whole true, the
/// number must be all of the text; else it is at the start ("320.0kbps" gives 320). Gives no value
/// for other text. std::from_chars for double is missing from some standard libraries.
[[nodiscard]] std::optional<f64> parse_double(std::string_view text, bool whole = true);

/// Changes each backslash to "/" in a Windows path: a path that starts with a drive ("C:" and a
/// backslash) or with two backslashes (a network path). Thus the path is the same on all systems,
/// and a path map can match it. Other text stays.
[[nodiscard]] std::string windows_separators(std::string text);

/// Changes "/" to backslashes in a path that starts with a drive letter ("D:/"), as Windows
/// programs write it. Other text stays.
[[nodiscard]] std::string windows_backslashes(std::string text);

/// Reads a local date and time, "YYYY-MM-DD HH:MM:SS" or "YYYY-MM-DDTHH:MM:SS" (more digits after
/// it are ignored), and gives milliseconds since 1970 (UTC). Gives no value for other text.
[[nodiscard]] std::optional<s64> local_time_ms(std::string_view text);

/// Decodes "%XX" escapes. Invalid escapes stay as they are.
[[nodiscard]] std::string percent_decode(std::string_view text);

/// Makes a "file://localhost/..." URL from a path, with "%XX" escapes for bytes other than
/// letters, digits and "-._~/:". A Windows path gets a "/" before its drive letter.
[[nodiscard]] std::string file_url(const std::filesystem::path& path);

/// Reads a "file://" URL (with or without "localhost") as a path. Gives no value for other text.
[[nodiscard]] std::optional<std::filesystem::path> path_from_file_url(std::string_view url);

/// Reads the bytes of a file, with read_text_file() of dc_base. A missing file gives ErrorCode::not_found.
[[nodiscard]] inline Result<std::string> read_file(const std::filesystem::path& file) {
    return read_text_file(file);
}

/// Writes a file through a temporary file and a rename, with write_file_atomic() of dc_base, so that a failed write
/// does not destroy the old file. The folder of the file is made when it does not exist.
[[nodiscard]] inline Result<void> write_file(const std::filesystem::path& file, std::string_view bytes) {
    return write_file_atomic(file, bytes, true);
}

/// Starts a transaction when the connection has none, and commits only that one. Thus an import is
/// one transaction, also inside a transaction of the caller.
class Batch {
public:
    /// Starts a transaction when the connection has none.
    [[nodiscard]] static Result<Batch> begin(db::Connection& connection);

    /// Commits the transaction that this Batch started.
    [[nodiscard]] Result<void> commit();

private:
    /// Keeps the transaction, or no value.
    explicit Batch(std::optional<db::Transaction> transaction) : transaction_(std::move(transaction)) {}

    std::optional<db::Transaction> transaction_;
};

/// Finds the track with the path of the incoming track, or adds it. When the track exists and
/// options.update_existing is true, copies the fields of the incoming track that have a value into
/// it. The date added and the play statistics of the library stay. Counts the result in report.
[[nodiscard]] Result<library::TrackId> find_or_add(library::Library& library, const library::Track& incoming,
                                                   const ImportOptions& options, Report& report);

/// Raises the play count of a track in one program to count, when the count in the library is
/// lower. A program can count plays that its history no longer has. The last play stays.
[[nodiscard]] Result<void> raise_play_count(library::Library& library, std::string_view app, library::TrackId id,
                                            s64 count);

}  // namespace dc::exchange::detail
