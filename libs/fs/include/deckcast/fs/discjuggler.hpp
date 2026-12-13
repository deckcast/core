// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// DiscJuggler images (.cdi): the sectors of the tracks from byte 0 (each track with its stored pregap in front of
/// it), then a little-endian descriptor with the sessions and a record for each track, then an 8-byte trailer with
/// the version (2, 3 or 3.5) and the position of the descriptor. A track record gives the pregap, the length, the
/// mode (audio, Mode 1 or Mode 2), the start sector and the stored sector size (2048, 2336, 2352, or 2448 with the
/// sub-channel). The layout is written from a clean-room description of the format, not from the code of other
/// readers; CI checks the files with libmirage.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>

namespace dc::fs {

/// Opens a DiscJuggler image. It fails with not_found for a missing file, with parse for a file without a known
/// trailer, with a damaged descriptor or with tracks outside the file, and with unsupported for an unknown sector
/// size or mode.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_discjuggler(const std::filesystem::path& cdi);

/// Writes a disc image as a DiscJuggler image (version 3.5): the sectors of each track from its pregap, as raw
/// 2352-byte sectors. The 150 sectors before LBA 0 are stored as the pregap of track 1. The image keeps the sessions,
/// the tracks and their modes; it does not keep the sub-channel, the indexes after index 1, the ISRCs, the catalogue
/// number and CD-TEXT. The file is written under a temporary name and renamed at the end. The progress gives 0 to 1.
/// It fails with invalid_argument for an image without a valid layout, with the errors of the image, with io, and
/// with conflict when cancel becomes true.
[[nodiscard]] Result<void> write_discjuggler(const std::filesystem::path& cdi, DiscImage& image,
                                             const std::function<void(f64)>& progress = {},
                                             const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::fs
