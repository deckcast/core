// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/lyrics.hpp>

#include <deckcast/base/types.hpp>

#include "service.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>

namespace dc::net {

namespace {

using detail::member;
using detail::text;
using nlohmann::json;

/// The name of the service in error messages.
constexpr std::string_view service_name = "LRCLIB";

/// Reads a whole number from text. Gives nothing for other text.
std::optional<s64> number(std::string_view text) noexcept {
    s64 value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size() || text.empty()) {
        return std::nullopt;
    }
    return value;
}

/// Reads a time tag such as "01:23.45", "01:23.456" or "01:23". Gives nothing for other text.
std::optional<s64> time_tag(std::string_view tag) noexcept {
    const auto colon = tag.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    const auto minutes = number(tag.substr(0, colon));
    std::string_view rest = tag.substr(colon + 1);
    std::string_view fraction;
    if (const auto dot = rest.find_first_of(".:"); dot != std::string_view::npos) {
        fraction = rest.substr(dot + 1);
        rest = rest.substr(0, dot);
    }
    const auto seconds = number(rest);
    if (!minutes || !seconds || *minutes < 0 || *seconds < 0 || *seconds >= 60) {
        return std::nullopt;
    }
    s64 ms = (*minutes * 60 + *seconds) * 1000;
    if (!fraction.empty()) {
        const auto value = number(fraction);
        if (!value || fraction.size() > 3 || *value < 0) {
            return std::nullopt;
        }
        ms += fraction.size() == 1 ? *value * 100 : fraction.size() == 2 ? *value * 10 : *value;
    }
    return ms;
}

/// Removes the spaces at both ends of a text.
std::string_view trimmed(std::string_view value) noexcept {
    const auto first = value.find_first_not_of(' ');
    return first == std::string_view::npos ? std::string_view{}
                                           : value.substr(first, value.find_last_not_of(' ') - first + 1);
}

/// Reads the text of a line and its "<mm:ss.xx>" word times. A "<" that does not start a time stays in the text. A
/// line with no word times gives only its text.
LyricLine read_words(std::string_view line) {
    LyricLine out;
    std::string word;
    std::optional<s64> start;
    /// Adds the text since the last word time to the line, and to the words when it has a time.
    const auto finish_word = [&] {
        out.text += word;
        if (const auto text = trimmed(word); start && !text.empty()) {
            out.words.push_back({std::chrono::milliseconds{*start}, std::string(text)});
            out.end.reset();
        }
        word.clear();
    };
    while (!line.empty()) {
        if (line.front() == '<') {
            const auto close = line.find('>');
            const auto time = close == std::string_view::npos ? std::nullopt : time_tag(line.substr(1, close - 1));
            if (time) {
                finish_word();
                start = time;
                if (!out.words.empty()) {
                    out.end = std::chrono::milliseconds{*time};
                }
                line.remove_prefix(close + 1);
                // One space is enough between two words when there are spaces on both sides of the time.
                while (line.starts_with(' ') && (out.text.empty() || out.text.back() == ' ')) {
                    line.remove_prefix(1);
                }
                continue;
            }
        }
        word += line.front();
        line.remove_prefix(1);
    }
    finish_word();
    if (!out.words.empty()) {
        out.text = std::string(trimmed(out.text));
    }
    return out;
}

/// Moves all times of a line. No time goes below zero.
void shift(LyricLine& line, std::chrono::milliseconds by) {
    /// Moves one time.
    const auto move = [by](std::chrono::milliseconds& time) {
        time = std::max(time + by, std::chrono::milliseconds{0});
    };
    move(line.time);
    for (LyricWord& word : line.words) {
        move(word.time);
    }
    if (line.end) {
        move(*line.end);
    }
}

/// Reads lyrics from parsed LRCLIB JSON.
Lyrics parse_lyrics(const json& item) {
    Lyrics out;
    out.id = detail::id_text(item, "id");
    out.artist = text(item, "artistName");
    out.title = text(item, "trackName");
    out.album = text(item, "albumName");
    const json& duration = member(item, "duration");
    if (duration.is_number()) {
        out.length = std::chrono::milliseconds{std::llround(duration.get<f64>() * 1000.0)};
    }
    const json& instrumental = member(item, "instrumental");
    out.instrumental = instrumental.is_boolean() && instrumental.get<bool>();
    out.plain = text(item, "plainLyrics");
    out.synced = text(item, "syncedLyrics");
    out.lines = parse_lrc(out.synced);
    return out;
}

}  // namespace

/// Makes a client that sends its requests through an HTTP client.
LrclibClient::LrclibClient(HttpClient& http, LrclibOptions options)
    : http_(http), options_(std::move(options)), limiter_(options_.interval) {}

/// Gets the lyrics of one track by its signature.
Result<Lyrics> LrclibClient::get(const LyricsQuery& query) {
    if (query.artist.empty() || query.title.empty()) {
        return fail(ErrorCode::invalid_argument, "A lyrics lookup needs the artist and the title");
    }
    Fields fields{{"artist_name", query.artist}, {"track_name", query.title}};
    if (!query.album.empty()) {
        fields.emplace_back("album_name", query.album);
    }
    if (query.length.count() > 0) {
        fields.emplace_back("duration", std::to_string((query.length.count() + 500) / 1000));
    }
    HttpRequest request;
    request.url = options_.base_url + "/get" + query_string(fields);
    if (!options_.user_agent.empty()) {
        request.headers.emplace_back("User-Agent", options_.user_agent);
    }
    auto body = detail::json_response(send_with_retry(http_, request, limiter_, options_.retry), service_name);
    if (!body.ok()) {
        return body.error();
    }
    return parse_lyrics(body.value());
}

/// Searches lyrics by free text.
Result<std::vector<Lyrics>> LrclibClient::search(std::string_view text_query) {
    if (text_query.empty()) {
        return fail(ErrorCode::invalid_argument, "The lyrics search is empty");
    }
    HttpRequest request;
    request.url = options_.base_url + "/search" + query_string({{"q", std::string(text_query)}});
    if (!options_.user_agent.empty()) {
        request.headers.emplace_back("User-Agent", options_.user_agent);
    }
    auto body = detail::json_response(send_with_retry(http_, request, limiter_, options_.retry), service_name);
    if (!body.ok()) {
        return body.error();
    }
    std::vector<Lyrics> out;
    if (body.value().is_array()) {
        for (const auto& item : body.value()) {
            out.push_back(parse_lyrics(item));
        }
    }
    return out;
}

/// Reads synchronized lyrics in LRC format.
std::vector<LyricLine> parse_lrc(std::string_view lrc) {
    std::vector<LyricLine> lines;
    s64 offset = 0;
    while (!lrc.empty()) {
        const auto end = lrc.find('\n');
        std::string_view line = lrc.substr(0, end);
        lrc = end == std::string_view::npos ? std::string_view{} : lrc.substr(end + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        std::vector<s64> times;
        while (line.starts_with('[')) {
            const auto close = line.find(']');
            if (close == std::string_view::npos) {
                break;
            }
            const std::string_view tag = line.substr(1, close - 1);
            line.remove_prefix(close + 1);
            if (const auto time = time_tag(tag)) {
                times.push_back(*time);
            } else if (tag.starts_with("offset:")) {
                std::string_view value = tag.substr(7);
                if (value.starts_with('+')) {
                    value.remove_prefix(1);
                }
                offset = number(value).value_or(0);
            }
        }
        while (!line.empty() && line.front() == ' ') {
            line.remove_prefix(1);
        }
        const LyricLine first = times.empty() ? LyricLine{} : read_words(line);
        for (const s64 time : times) {
            // The word times agree with the first time of the line. A line that repeats moves them.
            LyricLine& added = lines.emplace_back(first);
            shift(added, std::chrono::milliseconds{time - times.front()});
            added.time = std::chrono::milliseconds{time};
        }
    }
    // A positive offset shows the lyrics earlier.
    for (auto& line : lines) {
        shift(line, -std::chrono::milliseconds{offset});
    }
    std::stable_sort(lines.begin(), lines.end(),
                     [](const LyricLine& a, const LyricLine& b) { return a.time < b.time; });
    return lines;
}

}  // namespace dc::net
