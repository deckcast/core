// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// MusicBrainz (web service version 2) and the Cover Art Archive.

#include <deckcast/net/http.hpp>
#include <deckcast/net/metadata.hpp>

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace dc::net {

/// The fields of a release search. Empty fields are not used. MusicBrainz and Discogs use the same fields.
struct ReleaseQuery {
    std::string barcode;         ///< The barcode (UPC or EAN).
    std::string catalog_number;  ///< The catalogue number.
    std::string artist;          ///< The release artist.
    std::string title;           ///< The release title.
    int limit{10};               ///< The most results, 1 to 100.
};

/// A recording from a MusicBrainz recording search.
struct RecordingMatch {
    std::string id;                           ///< The MusicBrainz recording ID.
    std::string title;                        ///< The recording title.
    std::string artist;                       ///< The artist, as credited.
    std::chrono::milliseconds length{0};      ///< The length, or zero when MusicBrainz does not know it.
    int score{0};                             ///< The search score of MusicBrainz, 0 to 100.
    std::vector<std::string> isrcs;           ///< The ISRCs, when the search gives them.
    std::vector<std::string> release_ids;     ///< The releases that contain the recording.
    std::vector<std::string> release_titles;  ///< The titles of those releases, in the same order.
};

/// The settings of a MusicBrainz client.
struct MusicBrainzOptions {
    /// The User-Agent header. MusicBrainz requires one that names the application, its version and a
    /// contact URL or e-mail address, for example "DeckCast-Ripper/1.0 ( https://example.org )".
    std::string user_agent;
    std::string base_url{"https://musicbrainz.org/ws/2"};      ///< The web service root, without "/" at the end.
    std::string cover_art_url{"https://coverartarchive.org"};  ///< The Cover Art Archive root.
    std::chrono::milliseconds interval{
        1000};            ///< The shortest time between requests. MusicBrainz permits 1 per second.
    RetryPolicy retry{};  ///< The retry settings.
};

/// An image from the Cover Art Archive.
struct CoverImage {
    std::string content_type;  ///< The MIME type, for example "image/jpeg".
    std::string data;          ///< The image file bytes.
    std::string url;           ///< The URL of the image, after redirects.
};

/// Looks up releases and recordings at MusicBrainz, and cover images at the Cover Art Archive.
/// It obeys the MusicBrainz rate limit: one client sends at most one request per interval.
/// Thread-safe when the HttpClient is thread-safe.
class MusicBrainzClient {
public:
    /// Makes a client that sends its requests through an HTTP client. The HTTP client must stay alive.
    MusicBrainzClient(HttpClient& http, MusicBrainzOptions options);

    /// Finds the releases that contain a CD. It uses the disc ID, and the TOC when no release has
    /// the disc ID. The releases have all their tracks, and they are ranked against the TOC
    /// (see rank_releases()). It fails with not_found when MusicBrainz knows no such disc.
    [[nodiscard]] Result<std::vector<ReleaseInfo>> lookup_disc(const DiscToc& toc);

    /// Gets one release with its media, tracks, recordings, ISRCs, labels and release group.
    [[nodiscard]] Result<ReleaseInfo> release(std::string_view release_id);

    /// Searches for releases. The results have the track count of each medium but no tracks.
    [[nodiscard]] Result<std::vector<ReleaseInfo>> search_releases(const ReleaseQuery& query);

    /// Searches for recordings by artist and title. An empty artist searches by title only.
    [[nodiscard]] Result<std::vector<RecordingMatch>> search_recordings(std::string_view artist, std::string_view title,
                                                                        int limit = 10);

    /// Gives the URL of the front cover of a release. Size 250, 500 or 1200 gives a thumbnail of
    /// that width; 0 gives the original image.
    [[nodiscard]] std::string front_cover_url(std::string_view release_id, int size = 500) const;

    /// Downloads the front cover of a release. It fails with not_found when the release has no front cover.
    [[nodiscard]] Result<CoverImage> front_cover(std::string_view release_id, int size = 500);

private:
    /// Sends a GET request to the web service. The text is the path after the root, with its query.
    [[nodiscard]] Result<HttpResponse> get(const std::string& path_and_query);

    HttpClient& http_;
    MusicBrainzOptions options_;
    RateLimiter limiter_;
    RateLimiter cover_limiter_;
};

/// Reads a release from the JSON of a MusicBrainz release lookup. It fails with parse for text
/// that is not a JSON object.
[[nodiscard]] Result<ReleaseInfo> parse_musicbrainz_release(std::string_view json);

}  // namespace dc::net
