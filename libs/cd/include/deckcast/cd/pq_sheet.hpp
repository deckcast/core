// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The PQ sheet of a disc layout: the list of the track and index starts, the lengths, the ISRC
/// codes, the flags and the catalogue number that a replication plant checks against the master.

#include <deckcast/cd/burn.hpp>

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <string>

namespace dc::cd {

/// Writes an absolute disc time as minutes, seconds and frames: "MM:SS:FF". LBA 0 is "00:02:00".
[[nodiscard]] std::string format_absolute_msf(s32 lba);

/// Writes a length in sectors as minutes, seconds and frames: "MM:SS:FF".
[[nodiscard]] std::string format_length_msf(s32 sectors);

/// Writes the PQ sheet of a valid layout as UTF-8 text with LF line ends: a header (title and
/// performer from the CD-TEXT, catalogue number, track count, total time and lead-out), and one
/// row for each index of each track, then the lead-out.
[[nodiscard]] std::string format_pq_sheet(const DiscLayout& layout);

/// Writes the PQ sheet of a valid layout as CSV (RFC 4180) with a header row, one row for each
/// index and one row for the lead-out (track "AA").
[[nodiscard]] std::string format_pq_csv(const DiscLayout& layout);

}  // namespace dc::cd
