// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/caption.hpp>

#include <algorithm>
#include <array>
#include <cstdio>

namespace dc::broadcast {

namespace {

/// Counts the characters of a UTF-8 text.
usize count_chars(std::string_view text) {
    return static_cast<usize>(
        std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<u8>(c) & 0xC0U) != 0x80U; }));
}

/// Gives the bytes of the first characters of a UTF-8 text.
usize size_of_chars(std::string_view text, usize chars) {
    usize at = 0;
    for (; at < text.size(); ++at) {
        if ((static_cast<u8>(text[at]) & 0xC0U) != 0x80U && chars-- == 0) {
            break;
        }
    }
    return at;
}

/// Divides a text into lines of at most max_chars characters.
std::vector<std::string> split_lines(std::string_view text, usize max_chars) {
    constexpr std::string_view spaces = " \t\r\n";
    std::vector<std::string> lines;
    usize used = max_chars;  // The first word starts a line.
    for (usize at = text.find_first_not_of(spaces); at != std::string_view::npos;) {
        const usize end = std::min(text.find_first_of(spaces, at), text.size());
        std::string_view word = text.substr(at, end - at);
        usize chars = count_chars(word);
        if (used + 1 + chars <= max_chars) {
            lines.back().append(" ").append(word);
            used += 1 + chars;
        } else {
            for (; chars > max_chars; chars -= max_chars) {
                const usize size = size_of_chars(word, max_chars);
                lines.emplace_back(word.substr(0, size));
                word.remove_prefix(size);
            }
            lines.emplace_back(word);
            used = chars;
        }
        at = text.find_first_not_of(spaces, end);
    }
    return lines;
}

/// Adds a time as hours, minutes, seconds and milliseconds.
void append_time(std::string& out, s64 ms, char point) {
    std::array<char, 96> buffer{};
    const int size = std::snprintf(buffer.data(), buffer.size(), "%02lld:%02lld:%02lld%c%03lld",
                                   static_cast<long long>(ms / 3'600'000), static_cast<long long>(ms / 60'000 % 60),
                                   static_cast<long long>(ms / 1000 % 60), point, static_cast<long long>(ms % 1000));
    out.append(buffer.data(), static_cast<usize>(std::max(size, 0)));
}

/// Adds the two times of each caption, and then its text. The two file formats are different only in the point of the
/// seconds, the numbers and the characters that need an escape.
void append_captions(std::string& out, std::span<const Caption> captions, s64 origin_ms, bool webvtt) {
    const char point = webvtt ? '.' : ',';
    usize number = 0;
    for (const Caption& c : captions) {
        if (c.ends_ms <= origin_ms || c.ends_ms <= c.starts_ms) {
            continue;
        }
        if (!webvtt) {
            out.append(std::to_string(++number)).append("\n");
        }
        append_time(out, std::max<s64>(c.starts_ms - origin_ms, 0), point);
        out.append(" --> ");
        append_time(out, c.ends_ms - origin_ms, point);
        out.append("\n");
        bool line_start = true;
        for (const char ch : c.text) {
            if (ch == '\n' && line_start) {
                continue;  // An empty line ends a caption, so the text must not have one.
            }
            line_start = ch == '\n';
            if (webvtt && ch == '&') {
                out.append("&amp;");
            } else if (webvtt && ch == '<') {
                out.append("&lt;");
            } else if (webvtt && ch == '>') {
                out.append("&gt;");
            } else if (ch != '\r') {
                out.push_back(ch);
            }
        }
        out.append(line_start ? "\n" : "\n\n");
    }
}

}  // namespace

/// Counts the time from the start for each caption, so that the rounding does not add up.
std::vector<Caption> split_captions(std::string_view text, s64 starts_ms, s64 ends_ms, const CaptionRules& rules) {
    const std::vector<std::string> lines = split_lines(text, std::max<usize>(rules.max_chars, 1));
    const usize max_lines = std::max<usize>(rules.max_lines, 1);
    s64 all_chars = 0;
    for (const std::string& line : lines) {
        all_chars += static_cast<s64>(count_chars(line));
    }
    const s64 length_ms = std::max<s64>(ends_ms - starts_ms, 0);
    std::vector<Caption> captions;
    s64 done_chars = 0;
    s64 from_ms = starts_ms;
    for (usize i = 0; i < lines.size(); i += max_lines) {
        Caption caption;
        for (usize j = i; j < std::min(i + max_lines, lines.size()); ++j) {
            caption.text.append(j > i ? "\n" : "").append(lines[j]);
            done_chars += static_cast<s64>(count_chars(lines[j]));
        }
        caption.starts_ms = from_ms;
        caption.ends_ms = starts_ms + length_ms * done_chars / all_chars;
        from_ms = caption.ends_ms;
        captions.push_back(std::move(caption));
    }
    return captions;
}

/// The file starts with its name and an empty line.
std::string to_webvtt(std::span<const Caption> captions, s64 origin_ms) {
    std::string out = "WEBVTT\n\n";
    append_captions(out, captions, origin_ms, true);
    return out;
}

/// The captions have numbers from 1.
std::string to_srt(std::span<const Caption> captions, s64 origin_ms) {
    std::string out;
    append_captions(out, captions, origin_ms, false);
    return out;
}

}  // namespace dc::broadcast
