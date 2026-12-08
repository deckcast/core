// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/musicbrainz.hpp>

#include "service.hpp"

#include <algorithm>

namespace dc::net {

namespace {

using detail::integer;
using detail::member;
using detail::text;
using nlohmann::json;

/// The name of the service in error messages.
constexpr std::string_view service_name = "MusicBrainz";

/// The includes of a full release: everything that ReleaseInfo holds.
constexpr std::string_view release_includes = "artist-credits+labels+recordings+release-groups+isrcs";

/// Writes a MusicBrainz artist credit as text: the credited names with their join phrases.
std::string artist_credit(const json& credit) {
    std::string out;
    if (!credit.is_array()) {
        return out;
    }
    for (const auto& part : credit) {
        std::string name = text(part, "name");
        if (name.empty()) {
            name = text(member(part, "artist"), "name");
        }
        out += name;
        out += text(part, "joinphrase");
    }
    return out;
}

/// Gives the strings of a JSON array of strings.
std::vector<std::string> strings(const json& array) {
    std::vector<std::string> out;
    if (array.is_array()) {
        for (const auto& item : array) {
            if (item.is_string()) {
                out.push_back(item.get<std::string>());
            }
        }
    }
    return out;
}

/// Reads one track of a medium.
TrackInfo parse_track(const json& track, const std::string& release_artist) {
    TrackInfo out;
    out.position = text(track, "number");
    out.number = static_cast<int>(integer(track, "position"));
    out.title = text(track, "title");
    const json& recording = member(track, "recording");
    if (out.title.empty()) {
        out.title = text(recording, "title");
    }
    out.artist = artist_credit(member(track, "artist-credit"));
    if (out.artist == release_artist) {
        out.artist.clear();
    }
    std::int64_t length = integer(track, "length");
    if (length <= 0) {
        length = integer(recording, "length");
    }
    out.length = std::chrono::milliseconds{std::max<std::int64_t>(length, 0)};
    out.recording_id = text(recording, "id");
    out.isrcs = strings(member(recording, "isrcs"));
    return out;
}

/// Reads a release from parsed MusicBrainz JSON.
ReleaseInfo parse_release(const json& release) {
    ReleaseInfo out;
    out.source = "musicbrainz";
    out.id = text(release, "id");
    out.title = text(release, "title");
    out.date = text(release, "date");
    out.country = text(release, "country");
    out.barcode = text(release, "barcode");
    out.artist = artist_credit(member(release, "artist-credit"));
    out.group_id = text(member(release, "release-group"), "id");
    const json& labels = member(release, "label-info");
    if (labels.is_array() && !labels.empty()) {
        out.label = text(member(labels.front(), "label"), "name");
        out.catalog_number = text(labels.front(), "catalog-number");
    }
    out.score = static_cast<double>(integer(release, "score")) / 100.0;
    const json& media = member(release, "media");
    if (media.is_array()) {
        for (const auto& medium : media) {
            MediumInfo m;
            m.position = static_cast<int>(integer(medium, "position", static_cast<std::int64_t>(out.media.size() + 1)));
            m.format = text(medium, "format");
            m.title = text(medium, "title");
            m.track_count = static_cast<int>(integer(medium, "track-count"));
            const json& discs = member(medium, "discs");
            if (discs.is_array()) {
                for (const auto& disc : discs) {
                    if (auto id = text(disc, "id"); !id.empty()) {
                        m.disc_ids.push_back(std::move(id));
                    }
                }
            }
            const json& tracks = member(medium, "tracks");
            if (tracks.is_array()) {
                for (const auto& track : tracks) {
                    m.tracks.push_back(parse_track(track, out.artist));
                }
                m.track_count = std::max(m.track_count, static_cast<int>(m.tracks.size()));
            }
            out.media.push_back(std::move(m));
        }
    }
    return out;
}

/// Makes a Lucene phrase for a search field: the text in quotes, with " and \ escaped.
std::string phrase(std::string_view field, std::string_view value) {
    std::string out(field);
    out += ":\"";
    for (const char c : value) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    out += '"';
    return out;
}

/// Joins search terms with AND.
std::string all_of(const std::vector<std::string>& terms) {
    std::string out;
    for (const auto& term : terms) {
        if (!out.empty()) {
            out += " AND ";
        }
        out += term;
    }
    return out;
}

}  // namespace

/// Makes a client that sends its requests through an HTTP client.
MusicBrainzClient::MusicBrainzClient(HttpClient& http, MusicBrainzOptions options)
    : http_(http), options_(std::move(options)), limiter_(options_.interval), cover_limiter_(options_.interval) {}

/// Sends a GET request to the web service.
Result<HttpResponse> MusicBrainzClient::get(const std::string& path_and_query) {
    HttpRequest request;
    request.url = options_.base_url + path_and_query;
    request.headers.emplace_back("Accept", "application/json");
    if (!options_.user_agent.empty()) {
        request.headers.emplace_back("User-Agent", options_.user_agent);
    }
    return send_with_retry(http_, request, limiter_, options_.retry);
}

/// Finds the releases that contain a CD.
Result<std::vector<ReleaseInfo>> MusicBrainzClient::lookup_disc(const DiscToc& toc) {
    auto id = musicbrainz_disc_id(toc);
    if (!id.ok()) {
        return id.error();
    }
    // The toc and inc values hold only digits, letters, "-" and "+", so they need no encoding.
    auto body = detail::json_response(get("/discid/" + id.value() + "?toc=" + musicbrainz_toc_string(toc) +
                                          "&cdstubs=no&inc=" + std::string(release_includes) + "&fmt=json"),
                                      service_name);
    if (!body.ok()) {
        return body.error();
    }
    std::vector<ReleaseInfo> releases;
    const json& list = member(body.value(), "releases");
    if (list.is_array()) {
        for (const auto& release : list) {
            releases.push_back(parse_release(release));
        }
    }
    if (releases.empty()) {
        return fail(ErrorCode::not_found, "MusicBrainz knows no release with this disc");
    }
    rank_releases(releases, toc);
    return releases;
}

/// Gets one release.
Result<ReleaseInfo> MusicBrainzClient::release(std::string_view release_id) {
    if (release_id.empty()) {
        return fail(ErrorCode::invalid_argument, "The release ID is empty");
    }
    auto body = detail::json_response(
        get("/release/" + url_encode(release_id) + "?inc=" + std::string(release_includes) + "&fmt=json"),
        service_name);
    if (!body.ok()) {
        return body.error();
    }
    return parse_release(body.value());
}

/// Searches for releases.
Result<std::vector<ReleaseInfo>> MusicBrainzClient::search_releases(const ReleaseQuery& query) {
    std::vector<std::string> terms;
    if (!query.barcode.empty()) {
        terms.push_back(phrase("barcode", query.barcode));
    }
    if (!query.catalog_number.empty()) {
        terms.push_back(phrase("catno", query.catalog_number));
    }
    if (!query.artist.empty()) {
        terms.push_back(phrase("artist", query.artist));
    }
    if (!query.title.empty()) {
        terms.push_back(phrase("release", query.title));
    }
    if (terms.empty()) {
        return fail(ErrorCode::invalid_argument, "The release search has no fields");
    }
    const int limit = std::clamp(query.limit, 1, 100);
    auto body = detail::json_response(
        get("/release" + query_string({{"query", all_of(terms)}, {"limit", std::to_string(limit)}, {"fmt", "json"}})),
        service_name);
    if (!body.ok()) {
        return body.error();
    }
    std::vector<ReleaseInfo> releases;
    const json& list = member(body.value(), "releases");
    if (list.is_array()) {
        for (const auto& release : list) {
            releases.push_back(parse_release(release));
        }
    }
    return releases;
}

/// Searches for recordings by artist and title.
Result<std::vector<RecordingMatch>> MusicBrainzClient::search_recordings(std::string_view artist,
                                                                         std::string_view title, int limit) {
    if (title.empty()) {
        return fail(ErrorCode::invalid_argument, "The recording search has no title");
    }
    std::vector<std::string> terms{phrase("recording", title)};
    if (!artist.empty()) {
        terms.push_back(phrase("artist", artist));
    }
    auto body =
        detail::json_response(get("/recording" + query_string({{"query", all_of(terms)},
                                                               {"limit", std::to_string(std::clamp(limit, 1, 100))},
                                                               {"fmt", "json"}})),
                              service_name);
    if (!body.ok()) {
        return body.error();
    }
    std::vector<RecordingMatch> matches;
    const json& list = member(body.value(), "recordings");
    if (list.is_array()) {
        for (const auto& recording : list) {
            RecordingMatch match;
            match.id = text(recording, "id");
            match.title = text(recording, "title");
            match.artist = artist_credit(member(recording, "artist-credit"));
            match.length = std::chrono::milliseconds{std::max<std::int64_t>(integer(recording, "length"), 0)};
            match.score = static_cast<int>(integer(recording, "score"));
            match.isrcs = strings(member(recording, "isrcs"));
            const json& releases = member(recording, "releases");
            if (releases.is_array()) {
                for (const auto& release : releases) {
                    match.release_ids.push_back(text(release, "id"));
                    match.release_titles.push_back(text(release, "title"));
                }
            }
            matches.push_back(std::move(match));
        }
    }
    return matches;
}

/// Gives the URL of the front cover of a release.
std::string MusicBrainzClient::front_cover_url(std::string_view release_id, int size) const {
    std::string url = options_.cover_art_url + "/release/" + url_encode(release_id) + "/front";
    if (size == 250 || size == 500 || size == 1200) {
        url += '-';
        url += std::to_string(size);
    }
    return url;
}

/// Downloads the front cover of a release.
Result<CoverImage> MusicBrainzClient::front_cover(std::string_view release_id, int size) {
    if (release_id.empty()) {
        return fail(ErrorCode::invalid_argument, "The release ID is empty");
    }
    HttpRequest request;
    request.url = front_cover_url(release_id, size);
    if (!options_.user_agent.empty()) {
        request.headers.emplace_back("User-Agent", options_.user_agent);
    }
    auto response = send_with_retry(http_, request, cover_limiter_, options_.retry);
    if (!response.ok()) {
        return response.error();
    }
    if (auto status = detail::check_status(response.value(), "The Cover Art Archive"); !status.ok()) {
        return status.error();
    }
    CoverImage image;
    image.content_type = response.value().header("Content-Type");
    image.url = response.value().final_url.empty() ? request.url : response.value().final_url;
    image.data = std::move(response.value().body);
    return image;
}

/// Reads a release from the JSON of a MusicBrainz release lookup.
Result<ReleaseInfo> parse_musicbrainz_release(std::string_view text_json) {
    const auto parsed = json::parse(text_json, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return fail(ErrorCode::parse, "The MusicBrainz release is not a JSON object");
    }
    return parse_release(parsed);
}

}  // namespace dc::net
