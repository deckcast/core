// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Lyrics from LRCLIB, and a reader for synchronized lyrics in LRC format.

#include <deckcast/net/http.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::net {

/// One word of a line, with the time at which the singer starts it.
struct LyricWord {
    std::chrono::milliseconds time{0};  ///< The time at which the word starts.
    std::string text;                   ///< The word, without spaces around it.
};

/// One line of synchronized lyrics.
struct LyricLine {
    std::chrono::milliseconds time{0};               ///< The time at which the line starts.
    std::string text;                                ///< The text of the line. It can be empty (a pause).
    std::vector<LyricWord> words{};                  ///< The timed words, or empty when the line has no word times.
    std::optional<std::chrono::milliseconds> end{};  ///< The end of the last word, when the line gives it.
};

/// The lyrics of one track.
struct Lyrics {
    std::string id;                       ///< The ID at the service.
    std::string artist;                   ///< The artist name of the service.
    std::string title;                    ///< The track title of the service.
    std::string album;                    ///< The album title of the service.
    std::chrono::milliseconds length{0};  ///< The track length of the service.
    bool instrumental{false};             ///< True when the track has no lyrics.
    std::string plain;                    ///< The lyrics as plain text. Can be empty.
    std::string synced;                   ///< The lyrics in LRC format. Can be empty.
    std::vector<LyricLine> lines;         ///< The synchronized lines read from synced.
};

/// The fields of a lyrics lookup.
struct LyricsQuery {
    std::string artist;                   ///< The track artist. Necessary.
    std::string title;                    ///< The track title. Necessary.
    std::string album;                    ///< The album title. Optional.
    std::chrono::milliseconds length{0};  ///< The track length. Optional; LRCLIB accepts a difference of 2 s.
};

/// The settings of an LRCLIB client.
struct LrclibOptions {
    std::string user_agent;                          ///< The User-Agent header: the application, its version and a URL.
    std::string base_url{"https://lrclib.net/api"};  ///< The API root, without "/" at the end.
    std::chrono::milliseconds interval{200};         ///< The shortest time between requests.
    RetryPolicy retry{};                             ///< The retry settings.
};

/// Gets lyrics from LRCLIB. Thread-safe when the HttpClient is thread-safe.
class LrclibClient {
public:
    /// Makes a client that sends its requests through an HTTP client. The HTTP client must stay alive.
    LrclibClient(HttpClient& http, LrclibOptions options);

    /// Gets the lyrics of one track by its signature. It fails with not_found when LRCLIB has no lyrics for it.
    [[nodiscard]] Result<Lyrics> get(const LyricsQuery& query);

    /// Searches lyrics by free text, for example "artist title".
    [[nodiscard]] Result<std::vector<Lyrics>> search(std::string_view text);

private:
    HttpClient& http_;
    LrclibOptions options_;
    RateLimiter limiter_;
};

/// Reads synchronized lyrics in LRC format. It reads "[mm:ss.xx]" time tags (more than one tag on a
/// line gives one line for each) and the "[offset:ms]" tag, and skips other tags. It also reads the
/// "<mm:ss.xx>" word times of the enhanced format; a word time at the end of a line is the end of the
/// last word. The lines are sorted by time.
[[nodiscard]] std::vector<LyricLine> parse_lrc(std::string_view lrc);

}  // namespace dc::net
