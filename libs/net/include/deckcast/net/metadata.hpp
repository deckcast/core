// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The release model that every metadata service fills, the table of contents (TOC) of an audio
/// CD, the MusicBrainz disc ID, and the ranking of candidate releases against a TOC.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dc::net {

/// The table of contents of an audio CD. Offsets are in sectors (1/75 second) and include the
/// 150-sector lead-in, as MusicBrainz expects. Give only the audio tracks of the first session.
struct DiscToc {
    int first_track{1};        ///< The number of the first track, normally 1.
    std::vector<s32> offsets;  ///< The start sector of each track, in track order.
    s32 leadout{0};            ///< The sector after the last audio track.

    /// Gives the number of the last track.
    [[nodiscard]] int last_track() const noexcept { return first_track + static_cast<int>(offsets.size()) - 1; }

    /// Gives the length of a track (an index into offsets), from the sector counts.
    [[nodiscard]] std::chrono::milliseconds track_length(usize index) const;

    /// Tells if the TOC is usable: 1 to 99 tracks, offsets that increase, and a leadout after the last track.
    [[nodiscard]] bool valid() const noexcept;
};

/// Calculates the MusicBrainz disc ID of a TOC: 28 characters, for example "49HHV7Eb8UKF3aQiNmu1GR8vKTY-".
/// It fails with invalid_argument when the TOC is not valid.
[[nodiscard]] Result<std::string> musicbrainz_disc_id(const DiscToc& toc);

/// Makes the "toc" parameter of a MusicBrainz disc ID lookup: "1+12+267257+150+22767+...".
[[nodiscard]] std::string musicbrainz_toc_string(const DiscToc& toc);

/// One track of a release.
struct TrackInfo {
    std::string position;                 ///< The position as the service writes it, for example "3", "A1" or "2-05".
    int number{0};                        ///< The track number on its medium, from 1.
    std::string title;                    ///< The track title.
    std::string artist;                   ///< The track artist. Empty when it is the release artist.
    std::chrono::milliseconds length{0};  ///< The length. Zero when the service does not know it.
    std::string recording_id;             ///< The MusicBrainz recording ID. Empty for other services.
    std::vector<std::string> isrcs;       ///< The ISRCs of the recording, when the service gives them.
};

/// One medium of a release, for example one CD of a double album.
struct MediumInfo {
    int position{1};                    ///< The medium number, from 1.
    std::string format;                 ///< The format, for example "CD" or "Vinyl".
    std::string title;                  ///< The medium title. Usually empty.
    int track_count{0};                 ///< The number of tracks. Search results can give this without tracks.
    std::vector<std::string> disc_ids;  ///< The MusicBrainz disc IDs attached to this medium.
    std::vector<TrackInfo> tracks;      ///< The tracks, in order. Empty in search results.
};

/// A release from a metadata service.
struct ReleaseInfo {
    std::string source;             ///< The service: "musicbrainz" or "discogs".
    std::string id;                 ///< The ID of the release at the service.
    std::string group_id;           ///< The MusicBrainz release group ID, or the Discogs master ID.
    std::string title;              ///< The release title.
    std::string artist;             ///< The release artist, as credited.
    std::string date;               ///< The release date: "YYYY", "YYYY-MM" or "YYYY-MM-DD".
    std::string country;            ///< The release country or region, as the service writes it.
    std::string label;              ///< The first label.
    std::string catalog_number;     ///< The first catalogue number.
    std::string barcode;            ///< The barcode (UPC or EAN).
    std::vector<MediumInfo> media;  ///< The media of the release.
    f64 score{0.0};                 ///< The match quality, 0 to 1. The search and rank functions set it.
    int matched_medium{-1};         ///< The index of the medium that best matches a TOC, or -1.

    /// Gives the total number of tracks on all media.
    [[nodiscard]] int track_count() const noexcept;
};

/// Calculates how well a medium matches a TOC, from 0 (no match) to 1. The same track count gives
/// at least 0.5; each track length within a few seconds adds to the score. A medium that holds the
/// disc ID of the TOC gives 1.
[[nodiscard]] f64 toc_match(const MediumInfo& medium, const DiscToc& toc, std::string_view disc_id = {});

/// Sets score and matched_medium of each release from its best medium, then sorts the releases
/// from the best match to the worst. Releases with the same score keep their order.
void rank_releases(std::vector<ReleaseInfo>& releases, const DiscToc& toc);

/// Reads a length such as "4:05", "1:02:03" or "245" (seconds). Gives zero for text that is not a length.
[[nodiscard]] std::chrono::milliseconds parse_duration(std::string_view text) noexcept;

}  // namespace dc::net
