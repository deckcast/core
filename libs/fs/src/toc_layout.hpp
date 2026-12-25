// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The layout of a disc from the entries of its table of contents (TOC), for the readers of images that keep the TOC:
/// CloneCD control files and the TOC files of scrambled dumps.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace dc::fs::detail {

/// One entry of a full TOC.
struct TocEntry {
    int session{1};  ///< The session.
    int point{0};    ///< The point: 1 to 99 for a track, A0h, A1h, A2h, B0h, C0h, ...
    int adr{1};      ///< The ADR.
    u8 control{0};   ///< The control bits.
    s32 plba{0};     ///< The PMIN, PSEC and PFRAME address as an LBA.
    u8 pmin{0};      ///< PMIN.
    u8 psec{0};      ///< PSEC. For point A0h, this is the disc type.
};

/// Gives the sessions, the disc types and the tracks of the entries, in order. The control bits give the mode of a
/// track: audio or Mode 1. The pregap of each track is its start, and its end is not set: call finish_tracks().
[[nodiscard]] DiscLayout layout_of_toc(std::span<const TocEntry> entries);

/// Sets the end of each track: the pregap of the next track of the session, or the lead-out. The first track of a later
/// session gets a pregap of 150 sectors or more. It fails with parse when a session has no lead-out.
[[nodiscard]] Result<void> finish_tracks(DiscLayout& layout);

/// Reads the entries of a response of READ TOC/PMA/ATIP format 2 (full TOC): 11 bytes each, with or without the 4-byte
/// header. It gives no entries for bytes that are not such a response.
[[nodiscard]] std::vector<TocEntry> full_toc_entries(std::span<const u8> bytes);

/// Reads the entries of a response of READ TOC/PMA/ATIP format 0: 8 bytes each, with or without the 4-byte header. All
/// tracks are in session 1. The addresses can be times or LBAs. It gives no entries for other bytes.
[[nodiscard]] std::vector<TocEntry> toc_entries(std::span<const u8> bytes);

/// The layout of a CloneCD control file.
struct CcdLayout {
    DiscLayout layout;              ///< The layout.
    std::vector<s32> stored_first;  ///< The first sector of each session that the IMG file holds.
};

/// Reads the layout of a CCD file. It fails with not_found for a missing file and with parse for a file without a
/// usable TOC.
[[nodiscard]] Result<CcdLayout> read_ccd_layout(const std::filesystem::path& ccd);

}  // namespace dc::fs::detail
