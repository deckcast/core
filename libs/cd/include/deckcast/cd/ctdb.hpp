// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The CUETools database (CTDB): the lookup of a disc, and the check of a rip against the track
/// checksums of the database, with a search for a different offset of the pressing.
///
/// The track checksum of CTDB is the CRC-32 (the zlib form) of the audio bytes of a track. The
/// first 5880 samples (10 sectors) of the first track are not in its checksum. The last 5880 + r
/// samples of the last track are not in its checksum, where r is the audio length in samples modulo
/// 5880. A pressing with a different offset gives the same audio, shifted by a number of samples;
/// the check tries each shift from -5880 to 5880 samples.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/toc.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::cd {

/// The samples of the window of the CTDB checksums (10 sectors), and the largest shift of the search.
inline constexpr std::int32_t ctdb_window_samples = 5880;

/// One entry of the database: the checksums of one pressing of the disc.
struct CtdbEntry {
    std::int64_t id{0};                     ///< The number of the entry.
    std::uint32_t crc32{0};                 ///< The checksum of the whole disc.
    int confidence{0};                      ///< The number of rips that gave this entry.
    std::string toc;                        ///< The TOC of the entry, as CTDB writes it.
    std::vector<std::uint32_t> track_crcs;  ///< The checksum of each audio track, or empty.
    bool has_parity{false};                 ///< True when the database has repair data for the entry.
};

/// The answer of the database for a disc.
struct CtdbData {
    bool found{false};               ///< True when the database has the disc.
    std::vector<CtdbEntry> entries;  ///< The entries, one for each pressing.
};

/// Gives the TOC of a disc as CTDB writes it: the start sector (LBA) of each track, with "-" before
/// a data track, then the lead-out, with ":" between the values. For example "0:15213:32164:46442".
[[nodiscard]] std::string ctdb_toc(const Toc& toc);

/// Gives the lookup URL of a disc. Send a GET request: HTTP 404 means that the database does not
/// have the disc, and HTTP 200 gives the XML answer for parse_ctdb_response().
[[nodiscard]] std::string ctdb_lookup_url(const Toc& toc);

/// Reads the XML answer of a lookup. Entries with no toc are left out. It fails with parse for
/// text that is not a CTDB answer.
[[nodiscard]] Result<CtdbData> parse_ctdb_response(std::string_view xml);

/// The result of the check of one track.
struct CtdbTrackMatch {
    int number{0};          ///< The track number.
    bool checked{false};    ///< False when the track is too short for the check (under 20 sectors).
    std::uint32_t crc{0};   ///< The checksum of the rip, with no shift.
    int confidence{0};      ///< The confidence of the entries that match the track, at the best shift. 0: no match.
    std::int32_t shift{0};  ///< The shift in samples of the match. 0 when the pressing has the same offset.
    int total{0};           ///< The confidence of all entries that have track checksums.

    /// Tells if an entry of the database matches the track.
    [[nodiscard]] bool accurate() const noexcept { return confidence > 0; }
};

/// Calculates the CTDB checksums of the audio of a disc while it is ripped, and checks them against
/// the database. Give it the audio of all audio tracks of the first session in order: the TOC range
/// of each track, from the first audio track to the end of the audio. It keeps only the checksums
/// and 11760 samples at the edges of each track, so its memory does not depend on the disc length.
class CtdbAccumulator {
public:
    /// Makes the accumulator for the audio tracks of a TOC.
    explicit CtdbAccumulator(const Toc& toc);

    /// Adds the next bytes of the audio (16-bit stereo, little-endian). Bytes after the end are ignored.
    void add(std::span<const std::uint8_t> audio);

    /// Tells if all audio of the disc was added.
    [[nodiscard]] bool complete() const noexcept { return position_ >= total_bytes_; }

    /// Gives the checksum of each audio track at a shift in samples, from -5880 to 5880. A track that
    /// is too short gives 0. Call it only when complete() is true.
    [[nodiscard]] std::vector<std::uint32_t> track_crcs(std::int32_t shift = 0) const;

    /// Checks each audio track against the entries. A track matches when its checksum at a shift is
    /// in an entry; shift 0 comes first, then the shift with the most confidence. Call it only when
    /// complete() is true.
    [[nodiscard]] std::vector<CtdbTrackMatch> match(const CtdbData& data) const;

private:
    /// The ranges of one track, in bytes from the start of the audio.
    struct Track {
        int number{0};
        std::int64_t a{0};               ///< The first byte of the checksum with no shift.
        std::int64_t b{0};               ///< The byte after the last byte of the checksum with no shift.
        bool usable{false};              ///< True when the track is long enough.
        Crc32 core;                      ///< The CRC-32 of the bytes from a + window to b - window.
        std::vector<std::uint8_t> head;  ///< The bytes from a - window to a + window.
        std::vector<std::uint8_t> tail;  ///< The bytes from b - window to b + window.
    };

    /// Gives the checksums of one track at each shift from -window to window.
    [[nodiscard]] std::vector<std::uint32_t> all_shifts(const Track& t) const;

    std::vector<Track> tracks_;
    std::int64_t position_{0};
    std::int64_t total_bytes_{0};
};

}  // namespace dc::cd
