// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/metadata.hpp>

#include "sha1.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace dc::net {

namespace {

/// The number of sectors in one second of CD audio.
constexpr std::int64_t sectors_per_second = 75;

/// A length difference that still gives full credit to a track.
constexpr double full_credit_seconds = 2.0;

/// A length difference that gives no credit to a track.
constexpr double no_credit_seconds = 10.0;

/// Gives the number of tracks of a medium, from its tracks or from its track count.
std::size_t medium_tracks(const MediumInfo& medium) noexcept {
    return medium.tracks.empty() ? static_cast<std::size_t>(std::max(medium.track_count, 0)) : medium.tracks.size();
}

}  // namespace

/// Gives the length of a track from the sector counts.
std::chrono::milliseconds DiscToc::track_length(std::size_t index) const {
    if (index >= offsets.size()) {
        return std::chrono::milliseconds{0};
    }
    const std::int64_t end = index + 1 < offsets.size() ? offsets[index + 1] : leadout;
    return std::chrono::milliseconds{(end - offsets[index]) * 1000 / sectors_per_second};
}

/// Tells if the TOC is usable.
bool DiscToc::valid() const noexcept {
    if (offsets.empty() || first_track < 1 || last_track() > 99) {
        return false;
    }
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        if (offsets[i] < 0 || (i > 0 && offsets[i] <= offsets[i - 1])) {
            return false;
        }
    }
    return leadout > offsets.back();
}

/// Calculates the MusicBrainz disc ID of a TOC.
Result<std::string> musicbrainz_disc_id(const DiscToc& toc) {
    if (!toc.valid()) {
        return fail(ErrorCode::invalid_argument, "The CD table of contents is not valid");
    }
    // The hash input: first and last track as 2 hex digits, then 100 offsets as 8 hex digits.
    // Entry 0 is the leadout, entries 1 to 99 are the track offsets, and missing tracks are 0.
    std::string text;
    text.reserve(4 + 100 * 8);
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "%02X%02X", static_cast<unsigned>(toc.first_track),
                  static_cast<unsigned>(toc.last_track()));
    text += buffer;
    std::array<std::uint32_t, 100> frames{};
    frames[0] = static_cast<std::uint32_t>(toc.leadout);
    for (std::size_t i = 0; i < toc.offsets.size(); ++i) {
        frames[static_cast<std::size_t>(toc.first_track) + i] = static_cast<std::uint32_t>(toc.offsets[i]);
    }
    for (const std::uint32_t frame : frames) {
        std::snprintf(buffer, sizeof buffer, "%08X", static_cast<unsigned>(frame));
        text += buffer;
    }
    const auto digest = detail::sha1(text);
    std::string id = detail::base64(digest.data(), digest.size());
    for (char& c : id) {
        if (c == '+') {
            c = '.';
        } else if (c == '/') {
            c = '_';
        } else if (c == '=') {
            c = '-';
        }
    }
    return id;
}

/// Makes the "toc" parameter of a MusicBrainz disc ID lookup.
std::string musicbrainz_toc_string(const DiscToc& toc) {
    std::string out = std::to_string(toc.first_track);
    out += '+';
    out += std::to_string(toc.last_track());
    out += '+';
    out += std::to_string(toc.leadout);
    for (const std::int32_t offset : toc.offsets) {
        out += '+';
        out += std::to_string(offset);
    }
    return out;
}

/// Gives the total number of tracks on all media.
int ReleaseInfo::track_count() const noexcept {
    std::size_t total = 0;
    for (const auto& medium : media) {
        total += medium_tracks(medium);
    }
    return static_cast<int>(total);
}

/// Calculates how well a medium matches a TOC.
double toc_match(const MediumInfo& medium, const DiscToc& toc, std::string_view disc_id) {
    if (!disc_id.empty() &&
        std::find(medium.disc_ids.begin(), medium.disc_ids.end(), disc_id) != medium.disc_ids.end()) {
        return 1.0;
    }
    const std::size_t toc_tracks = toc.offsets.size();
    const std::size_t tracks = medium_tracks(medium);
    if (tracks == 0 || toc_tracks == 0) {
        return 0.0;
    }
    if (tracks != toc_tracks) {
        return 0.25 * static_cast<double>(std::min(tracks, toc_tracks)) /
               static_cast<double>(std::max(tracks, toc_tracks));
    }
    if (medium.tracks.empty()) {
        return 0.5;
    }
    double credit = 0.0;
    for (std::size_t i = 0; i < tracks; ++i) {
        const auto known = medium.tracks[i].length;
        if (known.count() <= 0) {
            credit += 0.5;
            continue;
        }
        const double diff = std::abs(static_cast<double>((known - toc.track_length(i)).count())) / 1000.0;
        credit += std::clamp((no_credit_seconds - diff) / (no_credit_seconds - full_credit_seconds), 0.0, 1.0);
    }
    // A length match stays below a disc ID match.
    return 0.5 + 0.49 * credit / static_cast<double>(tracks);
}

/// Scores the releases against a TOC and sorts them from the best match to the worst.
void rank_releases(std::vector<ReleaseInfo>& releases, const DiscToc& toc) {
    const auto id = musicbrainz_disc_id(toc);
    const std::string disc_id = id.ok() ? id.value() : std::string{};
    for (auto& release : releases) {
        release.score = 0.0;
        release.matched_medium = -1;
        for (std::size_t i = 0; i < release.media.size(); ++i) {
            const double score = toc_match(release.media[i], toc, disc_id);
            if (score > release.score) {
                release.score = score;
                release.matched_medium = static_cast<int>(i);
            }
        }
    }
    std::stable_sort(releases.begin(), releases.end(),
                     [](const ReleaseInfo& a, const ReleaseInfo& b) { return a.score > b.score; });
}

/// Reads a length such as "4:05", "1:02:03" or "245".
std::chrono::milliseconds parse_duration(std::string_view text) noexcept {
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    if (text.empty()) {
        return std::chrono::milliseconds{0};
    }
    std::int64_t total = 0;
    int parts = 0;
    while (true) {
        const auto colon = text.find(':');
        const std::string_view part = text.substr(0, colon);
        std::int64_t value = 0;
        const auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (ec != std::errc{} || end != part.data() + part.size() || part.empty() || value < 0 ||
            (parts > 0 && value >= 60) || ++parts > 3) {
            return std::chrono::milliseconds{0};
        }
        total = total * 60 + value;
        if (colon == std::string_view::npos) {
            break;
        }
        text.remove_prefix(colon + 1);
    }
    return std::chrono::milliseconds{total * 1000};
}

}  // namespace dc::net
