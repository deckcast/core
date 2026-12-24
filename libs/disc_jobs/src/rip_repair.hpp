// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The repair of a rip with the CTDB repair data, and the CTDB submission. Only the sources of this library use it.

#include "rip_files.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/cd/ctdb.hpp>
#include <deckcast/disc_jobs/accuraterip_db.hpp>
#include <deckcast/disc_jobs/album.hpp>
#include <deckcast/disc_jobs/disc.hpp>
#include <deckcast/disc_jobs/rip_session.hpp>

#include <optional>
#include <utility>
#include <vector>

namespace dc::disc_jobs {

/// The CTDB entry that matches a rip best, and its check.
using CtdbBest = std::optional<std::pair<cd::CtdbEntry, cd::CtdbCheck>>;

/// Finds the entry that matches the rip best with the syndromes: an entry with no errors first, then the entry with the
/// most confidence. Gives nothing when no entry matches.
/// @param sum   The checksums and the syndromes of the rip.
/// @param ctdb  The lookup answer.
[[nodiscard]] CtdbBest best_ctdb_check(const cd::CtdbAccumulator& sum, const cd::CtdbData& ctdb);

/// Repairs the rip with the repair data of an entry that matches with errors: gets 4, 8, then 16 rows, until the repair
/// gives the checksum of the entry. Then it changes the words of the audio.
/// @param sum       The checksums and the syndromes of the rip.
/// @param entry     The entry.
/// @param check     The check of the entry.
/// @param settings  The settings. ctdb_parity must be set.
/// @param toc       The TOC of the disc.
/// @param audio     The audio of the rip.
[[nodiscard]] CtdbRepairReport repair_rip(const cd::CtdbAccumulator& sum, const cd::CtdbEntry& entry,
                                          const cd::CtdbCheck& check, const RipSettings& settings, const cd::Toc& toc,
                                          DiscAudio& audio);

/// Calculates the CRCs and the HDCD report of each file, and the CRCs and the AccurateRip checksums of the TOC range of
/// each track, from the audio after a repair. Then it checks the AccurateRip result again.
/// @param audio        The audio of the rip.
/// @param files        The files. Their results change.
/// @param disc         The disc.
/// @param accuraterip  The AccurateRip data, when there is any.
[[nodiscard]] Result<void> recalculate(DiscAudio& audio, std::vector<FileState>& files, const DiscInfo& disc,
                                       const std::optional<AccurateRipData>& accuraterip);

/// Calculates the CTDB checksums of the audio of all tracks again, after a repair.
/// @param audio  The audio of the rip.
/// @param toc    The TOC of the disc.
[[nodiscard]] Result<cd::CtdbAccumulator> accumulate_again(DiscAudio& audio, const cd::Toc& toc);

/// Makes the CTDB submission of the rip when it may go to CTDB: all tracks, all secure, not repaired, and either an
/// entry that matches with no errors or an accurate AccurateRip result. Else the report tells why there is none.
/// @param report      The report of the rip. It receives the submission or the note.
/// @param sum         The checksums and the syndromes of the rip.
/// @param lookup      The lookup answer.
/// @param best        The entry that matches best.
/// @param settings    The settings.
/// @param disc        The disc.
/// @param album       The album data.
/// @param all_tracks  True when the rip has all audio tracks.
void make_submission(RipReport& report, const cd::CtdbAccumulator& sum, const cd::CtdbData& lookup,
                     const CtdbBest& best, const RipSettings& settings, const DiscInfo& disc,
                     const AlbumMetadata& album, bool all_tracks);

}  // namespace dc::disc_jobs
