// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Finds the read offset of a drive: from the AccurateRip drive offset list by the drive name, and
/// from key discs: discs in the AccurateRip database, read with no offset correction.
///
/// The AccurateRip database keeps the checksum of frame 450 of each track: the sum of (i + 1) times
/// sample i of the sector at 450 sectors from the start of the track, for i from 0 to 587. A drive
/// with read offset correction R gives the correct sample j at the raw position j + R. Thus the
/// checksum of the raw audio at the shift R is the checksum of the database.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/toc.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::cd {

/// The default search range of the read offset in samples. Known drives are in about -1200 to 1900.
inline constexpr std::int32_t offset_search_range = 3000;

/// The largest search range in samples (10 sectors).
inline constexpr std::int32_t offset_search_range_max = 5880;

/// Gives the AccurateRip checksum of one frame (588 samples, 2352 bytes) with the multipliers 1 to 588.
[[nodiscard]] std::uint32_t frame_checksum(std::span<const std::uint8_t> frame) noexcept;

/// Gives the sectors at each side of frame 450 that the search reads for a range in samples.
[[nodiscard]] std::int32_t offset_margin_sectors(std::int32_t range) noexcept;

/// One read offset that matches the database.
struct OffsetVote {
    std::int32_t offset{0};  ///< The read offset correction in samples, as in the AccurateRip drive offset list.
    int tracks{0};           ///< The tracks whose frame 450 matches at this offset.
    int confidence{0};       ///< The sum of the confidence of the matching entries.
};

/// Finds the offsets at which the raw audio of the tracks matches the frame 450 checksums of the
/// entries. `raw` has one item for each audio track (in the order of Toc::audio_tracks()): the
/// sectors from 450 - m to 451 + m of the track (m = offset_margin_sectors(range)), read with no
/// offset correction, or empty for a track that was not read. Entries of other discs are ignored.
/// The result has the best offset first: the most tracks, then the most confidence.
[[nodiscard]] std::vector<OffsetVote> find_read_offsets(const std::vector<AccurateRipEntry>& entries,
                                                        const AccurateRipId& id,
                                                        const std::vector<std::vector<std::uint8_t>>& raw,
                                                        std::int32_t range = offset_search_range);

/// Reads the sectors around frame 450 of each audio track that is long enough, and calls
/// find_read_offsets(). The reader must give the raw audio, with no offset correction. It fails with
/// invalid_argument for a range out of 1 to 5880 or a TOC with no audio, and with io for a read error.
[[nodiscard]] Result<std::vector<OffsetVote>> detect_read_offset(SectorReader& reader, const Toc& toc,
                                                                 const std::vector<AccurateRipEntry>& entries,
                                                                 std::int32_t range = offset_search_range);

/// Adds the votes of one more disc to the votes of other discs, and sorts them again.
[[nodiscard]] std::vector<OffsetVote> merge_offset_votes(std::vector<OffsetVote> votes,
                                                         const std::vector<OffsetVote>& more);

/// The result of a key disc search.
struct OffsetDecision {
    bool found{false};       ///< True when one offset is clearly the best.
    std::int32_t offset{0};  ///< The offset, when found.
    int tracks{0};           ///< The tracks that match at the offset.
    int discs{0};            ///< The discs that match at the offset.
};

/// Collects the votes of key discs and decides the offset. An offset is found when it matches at
/// least `min_tracks` tracks on at least `min_discs` discs, and no other offset has as many tracks.
class OffsetFinder {
public:
    /// Makes a finder with the rules of the decision.
    explicit OffsetFinder(int min_discs = 2, int min_tracks = 3) : min_discs_(min_discs), min_tracks_(min_tracks) {}

    /// Adds the votes of one disc.
    void add_disc(const std::vector<OffsetVote>& votes);

    /// Gives the decision from the discs so far.
    [[nodiscard]] OffsetDecision decision() const;

    /// Gives all votes so far, the best first.
    [[nodiscard]] const std::vector<OffsetVote>& votes() const noexcept { return votes_; }

private:
    int min_discs_;
    int min_tracks_;
    std::vector<OffsetVote> votes_;
    std::vector<std::pair<std::int32_t, int>> discs_;  ///< The number of discs for each offset.
};

/// One drive of the AccurateRip drive offset list.
struct DriveOffset {
    std::string name;        ///< The drive name, as accuraterip_drive_name() gives it.
    std::int32_t offset{0};  ///< The read offset correction in samples.
};

/// Gives the drive name of the AccurateRip drive offset list: the vendor, padded with spaces to 8
/// characters, then " - " and the product. For example "PLEXTOR  - DVDR   PX-716A".
[[nodiscard]] std::string accuraterip_drive_name(const DriveIdentity& identity);

/// Gives the URL of the AccurateRip drive offset list (DriveOffsets.bin). Send a GET request. Keep the
/// file and get it again only after some days.
[[nodiscard]] std::string drive_offsets_url();

/// Reads the drive offset list: records of 69 bytes, each with the offset (16-bit little-endian), the
/// drive name (33 bytes, padded with 0) and 34 other bytes. It fails with parse when the size is not
/// a whole number of records.
[[nodiscard]] Result<std::vector<DriveOffset>> parse_drive_offsets(std::span<const std::uint8_t> data);

/// Finds the offset of a drive in the list by its name. It ignores the case of the letters.
[[nodiscard]] std::optional<std::int32_t> find_drive_offset(const std::vector<DriveOffset>& list,
                                                            std::string_view name);

}  // namespace dc::cd
