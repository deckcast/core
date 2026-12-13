// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Nero images (.nrg): the sectors of the tracks, then big-endian chunks, then a footer with the offset of the first
/// chunk ("NER5" and 64 bits in version 2, "NERO" and 32 bits in version 1). For each session, a CUEX (CUES) chunk
/// gives the indexes of the tracks as sector addresses, and a DAOX (DAOI) chunk gives the catalogue number, and for
/// each track the ISRC, the sector size, the mode and the file offsets of index 0, index 1 and the end. An ETN2
/// (ETNF) chunk lists track-at-once tracks. SINF chunks give the tracks of each session, CDTX the CD-TEXT packs. The
/// layout is written from public notes about the format; CI checks the files with libmirage.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>

namespace dc::fs {

/// Opens a Nero image. It fails with not_found for a missing file, and with parse for a file without a Nero footer
/// or without usable chunks.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_nero(const std::filesystem::path& nrg);

/// Writes a disc image as a Nero image (version 2, disc-at-once): the sectors of each track from its pregap, as raw
/// 2352-byte sectors, or 2448 bytes with the raw sub-channel when the image has one. The 150 sectors before LBA 0
/// are stored as the pregap of track 1. The chunks keep the indexes, the ISRCs, the catalogue number, the sessions
/// and the CD-TEXT. The file is written under a temporary name and renamed at the end. The progress gives 0 to 1.
/// It fails with invalid_argument for an image whose first track starts before LBA 0, with the errors of the
/// image, with io, and with conflict when cancel becomes true.
[[nodiscard]] Result<void> write_nero(const std::filesystem::path& nrg, DiscImage& image,
                                      const std::function<void(f64)>& progress = {},
                                      const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::fs
