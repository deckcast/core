// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/cue.hpp>

#include <deckcast/base/types.hpp>

#include <charconv>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "byte_io.hpp"
#include "text_util.hpp"

namespace dc::formats {
namespace {

using detail::iequals;
using detail::trim;

/// Splits a CUE line into words. Text in double quotes is one word, without the quotes.
std::vector<std::string> tokenize(std::string_view line) {
    std::vector<std::string> words;
    usize i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        if (line[i] == '"') {
            const auto close = line.find('"', i + 1);
            const auto end = close == std::string_view::npos ? line.size() : close;
            words.emplace_back(line.substr(i + 1, end - i - 1));
            i = end + 1;
        } else {
            const auto end = line.find_first_of(" \t", i);
            const auto stop = end == std::string_view::npos ? line.size() : end;
            words.emplace_back(line.substr(i, stop - i));
            i = stop;
        }
    }
    return words;
}

/// Gives the text after the first word of a line, without surrounding quotes.
std::string rest_after_word(std::string_view line, usize word_count) {
    usize i = 0;
    for (usize w = 0; w < word_count; ++w) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        if (i < line.size() && line[i] == '"') {
            const auto close = line.find('"', i + 1);
            i = close == std::string_view::npos ? line.size() : close + 1;
        } else {
            const auto end = line.find_first_of(" \t", i);
            i = end == std::string_view::npos ? line.size() : end;
        }
    }
    std::string_view rest = trim(line.substr(i < line.size() ? i : line.size()));
    if (rest.size() >= 2 && rest.front() == '"' && rest.back() == '"') {
        rest = rest.substr(1, rest.size() - 2);
    }
    return std::string(rest);
}

/// Parses a decimal integer that fills the whole text.
std::optional<int> parse_int(std::string_view text) noexcept {
    int value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

/// Makes a parse error that names the line.
Error line_error(usize line, const std::string& what) {
    return fail(ErrorCode::parse, "CUE line " + std::to_string(line) + ": " + what);
}

/// Puts a value in double quotes. A double quote in the value becomes a single quote.
std::string quote(std::string_view value) {
    std::string out = "\"";
    for (const char c : value) {
        out += c == '"' ? '\'' : c;
    }
    out += '"';
    return out;
}

/// Appends one command line, with the indent, to the output, if the value is not empty.
void put_text(std::string& out, std::string_view indent, std::string_view command, std::string_view value) {
    if (!value.empty()) {
        out.append(indent).append(command).append(" ").append(quote(value)).append("\r\n");
    }
}

/// Appends REM lines to the output.
void put_rems(std::string& out, std::string_view indent, const std::vector<CueRem>& rems) {
    for (const auto& rem : rems) {
        out.append(indent).append("REM ").append(rem.key);
        if (!rem.value.empty()) {
            const bool needs_quotes = rem.value.find(' ') != std::string::npos;
            out.append(" ").append(needs_quotes ? quote(rem.value) : rem.value);
        }
        out.append("\r\n");
    }
}

/// Formats a track number with two digits.
std::string two_digits(int n) {
    std::string s = std::to_string(n);
    return s.size() < 2 ? "0" + s : s;
}

}  // namespace

/// Gives the frames of INDEX 01, or of the first index.
std::optional<u32> CueTrack::start() const noexcept {
    for (const auto& index : indexes) {
        if (index.number == 1) {
            return index.frames;
        }
    }
    if (!indexes.empty()) {
        return indexes.front().frames;
    }
    return std::nullopt;
}

/// Parses "mm:ss:ff" to CD frames.
std::optional<u32> parse_msf(std::string_view text) noexcept {
    const auto c1 = text.find(':');
    const auto c2 = c1 == std::string_view::npos ? c1 : text.find(':', c1 + 1);
    if (c2 == std::string_view::npos) {
        return std::nullopt;
    }
    const auto m = parse_int(text.substr(0, c1));
    const auto s = parse_int(text.substr(c1 + 1, c2 - c1 - 1));
    const auto f = parse_int(text.substr(c2 + 1));
    if (!m || !s || !f || *m < 0 || *s < 0 || *s > 59 || *f < 0 || *f >= static_cast<int>(cd_frames_per_second)) {
        return std::nullopt;
    }
    return (static_cast<u32>(*m) * 60 + static_cast<u32>(*s)) * cd_frames_per_second + static_cast<u32>(*f);
}

/// Formats CD frames as "mm:ss:ff".
std::string format_msf(u32 frames) {
    const u32 f = frames % cd_frames_per_second;
    const u32 total_s = frames / cd_frames_per_second;
    const u32 s = total_s % 60;
    const u32 m = total_s / 60;
    std::string out = m < 10 ? "0" + std::to_string(m) : std::to_string(m);
    out += s < 10 ? ":0" : ":";
    out += std::to_string(s);
    out += f < 10 ? ":0" : ":";
    out += std::to_string(f);
    return out;
}

/// Parses the text of a CUE sheet.
Result<CueSheet> parse_cue(std::string_view text) {
    CueSheet sheet;
    CueFile* file = nullptr;
    CueTrack* track = nullptr;
    usize track_file_index = 0;       // The FILE block of the track.
    usize track_slot = 0;             // The position of the track in its FILE block.
    std::optional<usize> index_file;  // The FILE block of the next INDEX lines, when not that of the track.
    const auto lines = detail::split_lines(detail::strip_bom(text));
    for (usize n = 0; n < lines.size(); ++n) {
        const usize line_no = n + 1;
        const std::string_view line = trim(lines[n]);
        const auto words = tokenize(line);
        if (words.empty()) {
            continue;
        }
        const std::string_view cmd = words[0];
        const bool has_arg = words.size() >= 2;

        if (iequals(cmd, "REM")) {
            if (!has_arg) {
                continue;
            }
            CueRem rem{words[1], rest_after_word(line, 2)};
            (track != nullptr ? track->rems : sheet.rems).push_back(std::move(rem));
        } else if (iequals(cmd, "FILE")) {
            if (!has_arg) {
                return line_error(line_no, "FILE has no file name.");
            }
            // A FILE line in a track keeps the track: its next INDEX lines are positions in the new file.
            const auto track_file = track != nullptr ? std::optional<usize>(track_file_index) : std::nullopt;
            const auto track_number = track != nullptr ? std::optional<usize>(track_slot) : std::nullopt;
            sheet.files.push_back(CueFile{words[1], words.size() >= 3 ? words[2] : "WAVE", {}});
            file = &sheet.files.back();
            track = track_file ? &sheet.files[*track_file].tracks[*track_number] : nullptr;
            index_file = track != nullptr ? std::optional<usize>(sheet.files.size() - 1) : std::nullopt;
        } else if (iequals(cmd, "TRACK")) {
            if (file == nullptr) {
                return line_error(line_no, "TRACK comes before FILE.");
            }
            const auto number = has_arg ? parse_int(words[1]) : std::nullopt;
            if (!number || *number < 1 || *number > 99) {
                return line_error(line_no, "The track number is not from 1 to 99.");
            }
            CueTrack t;
            t.number = *number;
            if (words.size() >= 3) {
                t.type = words[2];
            }
            file->tracks.push_back(std::move(t));
            track = &file->tracks.back();
            track_file_index = sheet.files.size() - 1;
            track_slot = file->tracks.size() - 1;
            index_file.reset();
        } else if (iequals(cmd, "INDEX")) {
            if (track == nullptr) {
                return line_error(line_no, "INDEX comes before TRACK.");
            }
            const auto number = has_arg ? parse_int(words[1]) : std::nullopt;
            const auto frames = words.size() >= 3 ? parse_msf(words[2]) : std::nullopt;
            if (!number || *number < 0 || *number > 99 || !frames) {
                return line_error(line_no, "INDEX needs a number from 0 to 99 and a time mm:ss:ff.");
            }
            track->indexes.push_back(CueIndex{*number, *frames, index_file});
        } else if (iequals(cmd, "PREGAP") || iequals(cmd, "POSTGAP")) {
            const auto frames = has_arg ? parse_msf(words[1]) : std::nullopt;
            if (track == nullptr || !frames) {
                return line_error(line_no, std::string(cmd) + " needs a track and a time mm:ss:ff.");
            }
            (iequals(cmd, "PREGAP") ? track->pregap : track->postgap) = *frames;
        } else if (iequals(cmd, "FLAGS")) {
            if (track != nullptr) {
                track->flags.assign(words.begin() + 1, words.end());
            }
        } else if (iequals(cmd, "ISRC")) {
            if (track != nullptr && has_arg) {
                track->isrc = words[1];
            }
        } else if (iequals(cmd, "CATALOG")) {
            if (has_arg) {
                sheet.catalog = words[1];
            }
        } else if (iequals(cmd, "CDTEXTFILE")) {
            if (has_arg) {
                sheet.cdtextfile = words[1];
            }
        } else if (iequals(cmd, "TITLE") || iequals(cmd, "PERFORMER") || iequals(cmd, "SONGWRITER")) {
            const std::string value = rest_after_word(line, 1);
            std::string& target = iequals(cmd, "TITLE") ? (track != nullptr ? track->title : sheet.title)
                                  : iequals(cmd, "PERFORMER")
                                      ? (track != nullptr ? track->performer : sheet.performer)
                                      : (track != nullptr ? track->songwriter : sheet.songwriter);
            target = value;
        }
        // Other commands (for example ARRANGER in some writers) are ignored.
    }
    return sheet;
}

/// Formats a CUE sheet as text.
std::string format_cue(const CueSheet& sheet) {
    std::string out;
    put_rems(out, "", sheet.rems);
    if (!sheet.catalog.empty()) {
        out.append("CATALOG ").append(sheet.catalog).append("\r\n");
    }
    put_text(out, "", "CDTEXTFILE", sheet.cdtextfile);
    put_text(out, "", "PERFORMER", sheet.performer);
    put_text(out, "", "SONGWRITER", sheet.songwriter);
    put_text(out, "", "TITLE", sheet.title);
    // A FILE block that an index of an earlier track opened already has its FILE line.
    std::vector<bool> written(sheet.files.size(), false);
    const auto put_file = [&](usize f) {
        const auto& file = sheet.files[f];
        out.append("FILE ").append(quote(file.path)).append(" ").append(file.type).append("\r\n");
        written[f] = true;
    };
    for (usize f = 0; f < sheet.files.size(); ++f) {
        if (!written[f]) {
            put_file(f);
        }
        usize current = f;
        for (const auto& t : sheet.files[f].tracks) {
            out.append("  TRACK ").append(two_digits(t.number)).append(" ").append(t.type).append("\r\n");
            if (!t.flags.empty()) {
                out.append("    FLAGS");
                for (const auto& flag : t.flags) {
                    out.append(" ").append(flag);
                }
                out.append("\r\n");
            }
            put_text(out, "    ", "TITLE", t.title);
            put_text(out, "    ", "PERFORMER", t.performer);
            put_text(out, "    ", "SONGWRITER", t.songwriter);
            if (!t.isrc.empty()) {
                out.append("    ISRC ").append(t.isrc).append("\r\n");
            }
            put_rems(out, "    ", t.rems);
            if (t.pregap) {
                out.append("    PREGAP ").append(format_msf(*t.pregap)).append("\r\n");
            }
            for (const auto& index : t.indexes) {
                if (index.file && *index.file != current && *index.file < sheet.files.size()) {
                    current = *index.file;
                    put_file(current);
                }
                out.append("    INDEX ").append(two_digits(index.number)).append(" ");
                out.append(format_msf(index.frames)).append("\r\n");
            }
            if (t.postgap) {
                out.append("    POSTGAP ").append(format_msf(*t.postgap)).append("\r\n");
            }
        }
    }
    return out;
}

/// Reads and parses a CUE sheet file.
Result<CueSheet> read_cue(const std::filesystem::path& file) {
    auto bytes = detail::read_file(file);
    if (!bytes) {
        return bytes.error();
    }
    const auto& b = bytes.value();
    return parse_cue(std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
}

/// Formats and writes a CUE sheet file.
Result<void> write_cue(const std::filesystem::path& file, const CueSheet& sheet) {
    const std::string text = format_cue(sheet);
    return detail::write_file(file, std::as_bytes(std::span<const char>(text)));
}

}  // namespace dc::formats
