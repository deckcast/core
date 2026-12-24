// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The read offset of a drive: the AccurateRip drive offset list, with a cache file, and the key
/// disc search. The methods are in core (deckcast/cd/offset.hpp).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/offset.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/disc_jobs/accuraterip_db.hpp>
#include <deckcast/disc_jobs/disc.hpp>
#include <deckcast/net/http.hpp>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dc::disc_jobs {

/// The age after which the cache of the drive offset list is downloaded again.
inline constexpr std::chrono::hours kDriveOffsetsMaxAge{24 * 7};

/// Downloads and reads the AccurateRip drive offset list. It fails with io when the server does not
/// answer or gives an error status, and with parse for data that is not the list.
[[nodiscard]] Result<std::vector<cd::DriveOffset>> fetch_drive_offsets(net::HttpClient& http);

/// Gives the drive offset list from a cache file. When the file is older than max_age or is not
/// there, it downloads the list and writes the file. When the download fails, an old file is used.
/// http can be null: then only the file is used. It fails when there is no list from the file or
/// the server.
[[nodiscard]] Result<std::vector<cd::DriveOffset>> load_drive_offsets(net::HttpClient* http,
                                                                      const std::filesystem::path& cache,
                                                                      std::chrono::hours max_age = kDriveOffsetsMaxAge);

/// Finds the read offset correction of a drive in the list, from its INQUIRY data.
[[nodiscard]] std::optional<s32> drive_offset_of(const std::vector<cd::DriveOffset>& list,
                                                 const cd::DriveIdentity& drive);

/// Finds the read offset of the drive with a key disc: a disc that AccurateRip has. The reader must
/// not correct the offset. A disc that AccurateRip does not have gives no votes. Add the votes of
/// two or more discs to a cd::OffsetFinder.
[[nodiscard]] Result<std::vector<cd::OffsetVote>> detect_offset_with_disc(cd::DiscReader& reader, const cd::Toc& toc,
                                                                          const AccurateRipData& accuraterip,
                                                                          s32 range = cd::offset_search_range);

/// The result of the key discs of a drive so far.
struct KeyDiscResult {
    cd::OffsetDecision decision;        ///< The decision from all key discs of the drive.
    std::vector<cd::OffsetVote> votes;  ///< All votes of the drive, the best first.
    int discs{0};                       ///< The key discs of the drive in the file.
};

/// Keeps the votes of a key disc in a text file, so that the discs of more than one run count
/// together, then gives the decision for the drive. The votes of the same disc in the same drive
/// replace the old votes. Each line of the file is: drive name, disc ID, offset, tracks and
/// confidence, with a tab between them. It fails with io when the file cannot be written.
[[nodiscard]] Result<KeyDiscResult> add_key_disc(const std::filesystem::path& file, const std::string& drive,
                                                 const std::string& disc_id, const std::vector<cd::OffsetVote>& votes);

/// What find_read_offset() learned about the read offset of a drive.
struct OffsetSearch {
    /// How the check with the disc in the drive ended.
    enum class KeyDisc {
        checked,   ///< The disc was checked. votes can be empty: no offset matches.
        no_audio,  ///< The disc has no audio track.
        unknown,   ///< AccurateRip does not have the disc.
        failed,    ///< The check failed: see error.
    };

    std::string drive;                  ///< The drive name of AccurateRip.
    std::optional<s32> listed;          ///< The offset in the drive offset list, or nothing.
    std::string list_error;             ///< Why there is no drive offset list, or empty.
    KeyDisc key_disc{KeyDisc::failed};  ///< The end of the check with the disc.
    std::string error;                  ///< Why the check failed, or empty.
    std::vector<cd::OffsetVote> votes;  ///< The offsets that match this disc, the best first.
    KeyDiscResult discs;                ///< The decision from all key discs of the drive, when key_disc is checked.

    /// Gives the offset to use: the decision of the key discs, else the offset of the list, else nothing.
    [[nodiscard]] std::optional<s32> best() const noexcept {
        return discs.decision.found ? std::optional<s32>(discs.decision.offset) : listed;
    }
};

/// Finds the read offset of the drive of a disc: from the drive offset list (load_drive_offsets() with the cache
/// file), and with the disc as a key disc (detect_offset_with_disc()). The votes of the disc go into votes_file (see
/// add_key_disc()). The reader must not correct the offset. A part that fails is in the result, so the other part
/// can still give the offset.
[[nodiscard]] OffsetSearch find_read_offset(net::HttpClient& http, cd::DiscReader& reader, const DiscInfo& disc,
                                            const std::filesystem::path& cache,
                                            const std::filesystem::path& votes_file);

/// Gives the result of a search as lines of text for people.
[[nodiscard]] std::vector<std::string> offset_search_lines(const OffsetSearch& search);

/// Writes a signed offset, for example "+30" or "-1164".
[[nodiscard]] std::string signed_offset(s32 samples);

}  // namespace dc::disc_jobs
