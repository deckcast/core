// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/discogs.hpp>

#include <deckcast/base/types.hpp>

#include "service.hpp"

#include <algorithm>
#include <cctype>
#include <map>

namespace dc::net {

namespace {

using detail::id_text;
using detail::integer;
using detail::member;
using detail::text;
using nlohmann::json;

/// The name of the service in error messages.
constexpr std::string_view service_name = "Discogs";

/// Gives the first string of a JSON array of strings, or an empty string.
std::string first_string(const json& array) {
    if (array.is_array()) {
        for (const auto& item : array) {
            if (item.is_string()) {
                return item.get<std::string>();
            }
        }
    }
    return {};
}

/// Writes a list of Discogs artists as text, with their join words.
std::string artist_names(const json& artists) {
    std::string out;
    if (!artists.is_array()) {
        return out;
    }
    for (const auto& artist : artists) {
        std::string name = text(artist, "anv");
        if (name.empty()) {
            name = text(artist, "name");
        }
        out += discogs_clean_name(name);
        const std::string join = text(artist, "join");
        if (join == ",") {
            out += ", ";
        } else if (!join.empty()) {
            out += ' ';
            out += join;
            out += ' ';
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == ',')) {
        out.pop_back();
    }
    return out;
}

/// Finds the medium number in a position such as "2-05", "CD2-5" or "2.5". Gives 0 for others, such as "A1" or "7".
int medium_of(std::string_view position) noexcept {
    usize i = 0;
    while (i < position.size() && std::isalpha(static_cast<unsigned char>(position[i])) != 0) {
        ++i;
    }
    int medium = 0;
    usize digits = 0;
    while (i < position.size() && std::isdigit(static_cast<unsigned char>(position[i])) != 0) {
        medium = medium * 10 + (position[i] - '0');
        ++i;
        ++digits;
    }
    if (digits == 0 || i + 1 >= position.size() || (position[i] != '-' && position[i] != '.')) {
        return 0;
    }
    return std::isdigit(static_cast<unsigned char>(position[i + 1])) != 0 ? medium : 0;
}

/// Removes "-00" parts from a Discogs date such as "1994-00-00".
std::string clean_date(std::string date) {
    while (date.size() >= 3 && date.ends_with("-00")) {
        date.resize(date.size() - 3);
    }
    return date == "0" ? std::string{} : date;
}

/// Reads a release from parsed Discogs JSON.
ReleaseInfo parse_release(const json& release) {
    ReleaseInfo out;
    out.source = "discogs";
    out.id = id_text(release, "id");
    out.group_id = id_text(release, "master_id");
    out.title = text(release, "title");
    out.artist = artist_names(member(release, "artists"));
    out.date = clean_date(text(release, "released"));
    if (out.date.empty()) {
        const auto year = integer(release, "year");
        out.date = year > 0 ? std::to_string(year) : std::string{};
    }
    out.country = text(release, "country");
    const json& labels = member(release, "labels");
    if (labels.is_array() && !labels.empty()) {
        out.label = discogs_clean_name(text(labels.front(), "name"));
        out.catalog_number = text(labels.front(), "catno");
    }
    const json& identifiers = member(release, "identifiers");
    if (identifiers.is_array()) {
        for (const auto& identifier : identifiers) {
            if (text(identifier, "type") == "Barcode") {
                std::string code;
                for (const char c : text(identifier, "value")) {
                    if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
                        code += c;
                    }
                }
                out.barcode = code;
                break;
            }
        }
    }
    std::string format;
    const json& formats = member(release, "formats");
    if (formats.is_array() && !formats.empty()) {
        format = text(formats.front(), "name");
    }

    // Tracks with a medium number in their position go to that medium; others go to the current medium.
    std::map<int, MediumInfo> media;
    int current = 1;
    /// Adds one track to its medium.
    const auto add = [&](const json& track) {
        TrackInfo t;
        t.position = text(track, "position");
        t.title = text(track, "title");
        t.artist = artist_names(member(track, "artists"));
        if (t.artist == out.artist) {
            t.artist.clear();
        }
        t.length = parse_duration(text(track, "duration"));
        if (const int medium = medium_of(t.position); medium > 0) {
            current = medium;
        }
        MediumInfo& m = media[current];
        m.position = current;
        m.format = format;
        t.number = static_cast<int>(m.tracks.size()) + 1;
        m.tracks.push_back(std::move(t));
        m.track_count = static_cast<int>(m.tracks.size());
    };
    const json& tracklist = member(release, "tracklist");
    if (tracklist.is_array()) {
        for (const auto& track : tracklist) {
            const std::string type = text(track, "type_");
            if (type == "heading") {
                continue;
            }
            const json& sub_tracks = member(track, "sub_tracks");
            if (type == "index" && sub_tracks.is_array() && !sub_tracks.empty()) {
                for (const auto& sub : sub_tracks) {
                    add(sub);
                }
            } else {
                add(track);
            }
        }
    }
    for (auto& [position, medium] : media) {
        out.media.push_back(std::move(medium));
    }
    return out;
}

/// Reads a search result. The title has the form "Artist - Title".
ReleaseInfo parse_search_result(const json& result) {
    ReleaseInfo out;
    out.source = "discogs";
    out.id = id_text(result, "id");
    out.group_id = id_text(result, "master_id");
    if (out.group_id == "0") {
        out.group_id.clear();
    }
    const std::string title = text(result, "title");
    if (const auto split = title.find(" - "); split != std::string::npos) {
        out.artist = discogs_clean_name(title.substr(0, split));
        out.title = title.substr(split + 3);
    } else {
        out.title = title;
    }
    out.date = detail::id_text(result, "year");
    out.country = text(result, "country");
    out.label = discogs_clean_name(first_string(member(result, "label")));
    out.catalog_number = text(result, "catno");
    out.barcode = first_string(member(result, "barcode"));
    MediumInfo medium;
    medium.format = first_string(member(result, "format"));
    out.media.push_back(std::move(medium));
    return out;
}

}  // namespace

/// Removes the number that Discogs adds to names that are not unique.
std::string discogs_clean_name(std::string_view name) {
    if (name.size() >= 4 && name.back() == ')') {
        const auto open = name.rfind(" (");
        if (open != std::string_view::npos && open + 3 < name.size()) {
            const std::string_view digits = name.substr(open + 2, name.size() - open - 3);
            if (std::all_of(digits.begin(), digits.end(),
                            [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; })) {
                return std::string(name.substr(0, open));
            }
        }
    }
    return std::string(name);
}

/// Makes a client that sends its requests through an HTTP client.
DiscogsClient::DiscogsClient(HttpClient& http, DiscogsOptions options)
    : http_(http),
      options_(std::move(options)),
      limiter_(options_.interval.count() > 0 ? options_.interval
               : options_.token.empty()      ? std::chrono::milliseconds{2400}
                                             : std::chrono::milliseconds{1000}) {}

/// Sends a GET request, and waits for the next rate limit window when Discogs reports no requests left.
Result<HttpResponse> DiscogsClient::get(const std::string& path_and_query) {
    HttpRequest request;
    request.url = options_.base_url + path_and_query;
    request.headers.emplace_back("Accept", "application/vnd.discogs.v2.discogs+json");
    if (!options_.user_agent.empty()) {
        request.headers.emplace_back("User-Agent", options_.user_agent);
    }
    if (!options_.token.empty()) {
        request.headers.emplace_back("Authorization", "Discogs token=" + options_.token);
    }
    auto response = send_with_retry(http_, request, limiter_, options_.retry);
    if (response.ok() && response.value().header("X-Discogs-Ratelimit-Remaining") == "0") {
        limiter_.hold_for(options_.exhausted_wait);
    }
    return response;
}

/// Searches for releases.
Result<std::vector<ReleaseInfo>> DiscogsClient::search(const ReleaseQuery& query) {
    if (options_.token.empty()) {
        return fail(ErrorCode::unsupported, "The Discogs search needs a personal access token");
    }
    Fields fields{{"type", "release"}};
    if (!query.barcode.empty()) {
        fields.emplace_back("barcode", query.barcode);
    }
    if (!query.catalog_number.empty()) {
        fields.emplace_back("catno", query.catalog_number);
    }
    if (!query.artist.empty()) {
        fields.emplace_back("artist", query.artist);
    }
    if (!query.title.empty()) {
        fields.emplace_back("release_title", query.title);
    }
    if (fields.size() == 1) {
        return fail(ErrorCode::invalid_argument, "The release search has no fields");
    }
    fields.emplace_back("per_page", std::to_string(std::clamp(query.limit, 1, 100)));
    auto body = detail::json_response(get("/database/search" + query_string(fields)), service_name);
    if (!body.ok()) {
        return body.error();
    }
    std::vector<ReleaseInfo> releases;
    const json& results = member(body.value(), "results");
    if (results.is_array()) {
        for (const auto& result : results) {
            if (text(result, "type") == "release" || text(result, "type").empty()) {
                releases.push_back(parse_search_result(result));
            }
        }
    }
    return releases;
}

/// Gets one release with its tracks.
Result<ReleaseInfo> DiscogsClient::release(std::string_view release_id) {
    if (release_id.empty()) {
        return fail(ErrorCode::invalid_argument, "The release ID is empty");
    }
    auto body = detail::json_response(get("/releases/" + url_encode(release_id)), service_name);
    if (!body.ok()) {
        return body.error();
    }
    return parse_release(body.value());
}

/// Searches, gets the first candidates with their tracks, and ranks them against a TOC.
Result<std::vector<ReleaseInfo>> DiscogsClient::match_disc(const ReleaseQuery& query, const DiscToc& toc,
                                                           int max_candidates) {
    auto found = search(query);
    if (!found.ok()) {
        return found.error();
    }
    std::vector<ReleaseInfo> releases;
    const auto count = std::min(found.value().size(), static_cast<usize>(std::max(max_candidates, 0)));
    for (usize i = 0; i < count; ++i) {
        auto full = release(found.value()[i].id);
        if (!full.ok()) {
            if (full.error().code == ErrorCode::not_found) {
                continue;
            }
            return full.error();
        }
        releases.push_back(std::move(full).value());
    }
    if (releases.empty()) {
        return fail(ErrorCode::not_found, "Discogs found no release for the search");
    }
    rank_releases(releases, toc);
    return releases;
}

/// Reads a release from the JSON of a Discogs release lookup.
Result<ReleaseInfo> parse_discogs_release(std::string_view json_text) {
    const auto parsed = json::parse(json_text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return fail(ErrorCode::parse, "The Discogs release is not a JSON object");
    }
    return parse_release(parsed);
}

}  // namespace dc::net
