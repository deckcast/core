// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Discogs (API version 2). Discogs has no disc ID lookup: find a CD by barcode, catalogue number or
/// artist and title, then rank the candidates against the TOC.

#include <deckcast/net/http.hpp>
#include <deckcast/net/metadata.hpp>
#include <deckcast/net/musicbrainz.hpp>

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace dc::net {

/// The settings of a Discogs client.
struct DiscogsOptions {
    /// The User-Agent header. Discogs requires one that names the application and its version.
    std::string user_agent;
    /// The personal access token of the user. The database search needs it. Keep it out of logs.
    std::string token;
    std::string base_url{"https://api.discogs.com"};  ///< The API root, without "/" at the end.
    /// The shortest time between requests. Zero selects 1 s with a token (60 a minute) and 2.4 s without (25 a minute).
    std::chrono::milliseconds interval{0};
    /// The wait after Discogs reports that no requests are left (X-Discogs-Ratelimit-Remaining is 0).
    /// Discogs counts requests in a moving window of 60 s.
    std::chrono::milliseconds exhausted_wait{60000};
    RetryPolicy retry{};  ///< The retry settings.
};

/// Looks up releases at Discogs. It obeys the rate limit headers of Discogs.
/// Thread-safe when the HttpClient is thread-safe.
class DiscogsClient {
public:
    /// Makes a client that sends its requests through an HTTP client. The HTTP client must stay alive.
    DiscogsClient(HttpClient& http, DiscogsOptions options);

    /// Searches for releases. The results have no tracks. It fails with unsupported without a token.
    [[nodiscard]] Result<std::vector<ReleaseInfo>> search(const ReleaseQuery& query);

    /// Gets one release with its tracks.
    [[nodiscard]] Result<ReleaseInfo> release(std::string_view release_id);

    /// Searches for releases, gets the first candidates with their tracks, and ranks them against
    /// a TOC (see rank_releases()). Each candidate costs one request.
    [[nodiscard]] Result<std::vector<ReleaseInfo>> match_disc(const ReleaseQuery& query, const DiscToc& toc,
                                                              int max_candidates = 5);

private:
    /// Sends a GET request. The text is the path after the root, with its query.
    [[nodiscard]] Result<HttpResponse> get(const std::string& path_and_query);

    HttpClient& http_;
    DiscogsOptions options_;
    RateLimiter limiter_;
};

/// Reads a release from the JSON of a Discogs release lookup. It fails with parse for text that is
/// not a JSON object.
[[nodiscard]] Result<ReleaseInfo> parse_discogs_release(std::string_view json);

/// Removes the number that Discogs adds to names that are not unique: "Nirvana (2)" becomes "Nirvana".
[[nodiscard]] std::string discogs_clean_name(std::string_view name);

}  // namespace dc::net
