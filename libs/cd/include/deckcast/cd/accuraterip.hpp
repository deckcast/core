// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Disc IDs (freedb and AccurateRip), the AccurateRip v1 and v2 track checksums, and the reading
/// of AccurateRip database files. The algorithms follow the public descriptions of AccurateRip;
/// see docs/modules/cd.md for the sources.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/toc.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace dc::cd {

/// Calculates the freedb (CDDB) disc ID of a TOC. It uses every track, data tracks too, and the lead-out.
[[nodiscard]] std::uint32_t freedb_disc_id(const Toc& toc) noexcept;

/// The AccurateRip identity of a disc.
struct AccurateRipId {
    int track_count{0};    ///< The number of audio tracks.
    std::uint32_t id1{0};  ///< The sum of the audio track offsets and the audio lead-out.
    std::uint32_t id2{
        0};  ///< The sum of each offset (at least 1) times its track number, and the lead-out times (count + 1).
    std::uint32_t freedb{0};  ///< The freedb disc ID.

    /// Gives the database file name, for example "dBAR-012-0012e7b6-00b2f8a5-b20ac10c.bin".
    [[nodiscard]] std::string file_name() const;

    /// Gives the URL of the database file. Its folders are the last three hexadecimal digits of id1, in reverse order.
    [[nodiscard]] std::string url() const;
};

/// Calculates the AccurateRip identity of a TOC. It uses only the audio tracks; for an enhanced CD,
/// the audio lead-out is the lead-out of the audio session. It fails with invalid_argument when the
/// TOC is not valid or has no audio tracks.
[[nodiscard]] Result<AccurateRipId> accuraterip_disc_id(const Toc& toc);

/// Calculates the AccurateRip v1 and v2 checksums of one track, in parts. Give the audio with the
/// read offset of the drive corrected. Each sample is 4 bytes: 16-bit left, then 16-bit right,
/// little-endian. The first 5 sectors of the first track of the disc, and the last 5 sectors of
/// the last track, are not counted (2939 and 2940 samples).
class AccurateRipChecksum {
public:
    /// Starts a checksum for a track with a number of samples. first and last tell if the track is the
    /// first or the last audio track of the disc.
    AccurateRipChecksum(std::uint64_t track_samples, bool first, bool last) noexcept;

    /// Adds audio bytes. A part need not end at a sample boundary.
    void update(std::span<const std::uint8_t> audio) noexcept;

    /// Gives the v1 checksum of the samples so far.
    [[nodiscard]] std::uint32_t v1() const noexcept { return low_; }

    /// Gives the v2 checksum of the samples so far.
    [[nodiscard]] std::uint32_t v2() const noexcept { return low_ + high_; }

    /// Gives the number of whole samples added so far.
    [[nodiscard]] std::uint64_t samples() const noexcept { return position_; }

private:
    /// Adds one sample.
    void add(std::uint32_t sample) noexcept;

    std::uint64_t from_{1};
    std::uint64_t to_{0};
    std::uint64_t position_{0};
    std::uint32_t low_{0};
    std::uint32_t high_{0};
    std::array<std::uint8_t, 4> partial_{};
    std::size_t partial_size_{0};
};

/// One track of an AccurateRip database entry.
struct AccurateRipTrack {
    int confidence{0};          ///< The number of rips that gave this checksum.
    std::uint32_t checksum{0};  ///< The v1 or the v2 checksum. The file does not tell which.
    std::uint32_t frame450{0};  ///< The checksum of frame 450, for offset detection.
};

/// One entry (one pressing) of an AccurateRip database file.
struct AccurateRipEntry {
    AccurateRipId id;                      ///< The disc identity of the entry.
    std::vector<AccurateRipTrack> tracks;  ///< One item for each audio track.
};

/// Reads an AccurateRip database file: one or more entries of a 13-byte header (track count,
/// id1, id2, freedb ID; little-endian) and 9 bytes for each track (confidence, checksum, frame 450
/// checksum). It fails with parse for a file that ends inside an entry.
[[nodiscard]] Result<std::vector<AccurateRipEntry>> parse_accuraterip(std::span<const std::uint8_t> data);

/// The result of comparing the checksums of one track with a database file.
struct AccurateRipMatch {
    int confidence_v1{0};  ///< The total confidence of the entries whose checksum is the v1 checksum.
    int confidence_v2{0};  ///< The total confidence of the entries whose checksum is the v2 checksum.
    int total{0};          ///< The total confidence of all entries for this track.

    /// Tells if the track is accurate: at least one entry has its v1 or v2 checksum.
    [[nodiscard]] bool accurate() const noexcept { return confidence_v1 > 0 || confidence_v2 > 0; }
};

/// Compares the checksums of a track (an index from 0 into the audio tracks) with the entries of a
/// database file. Entries with another disc identity are ignored.
[[nodiscard]] AccurateRipMatch match_accuraterip(const std::vector<AccurateRipEntry>& entries, const AccurateRipId& id,
                                                 std::size_t track, std::uint32_t v1, std::uint32_t v2) noexcept;

}  // namespace dc::cd
