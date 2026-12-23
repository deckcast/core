// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The writer of BIN/CUE images. disc_image.hpp has the reader, open_cue_image().

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace dc::fs {

/// Gives the CUE sheet of a BIN file that write_bin_cue() writes: one FILE, a TRACK for each track with FLAGS, ISRC,
/// INDEX 00 for a pregap, INDEX 01 and the other indexes, CATALOG, and "REM SESSION nn" when the image has more than
/// one session.
/// @param layout    The sessions and tracks. It must be valid.
/// @param bin_name  The file name of the BIN file, in UTF-8.
[[nodiscard]] std::string format_bin_cue(const DiscLayout& layout, std::string_view bin_name);

/// Writes a disc image as a BIN file of raw 2352-byte sectors and a CUE sheet (format_bin_cue()). The BIN file holds
/// the pregap and the sectors of each track, one track after the other. The gaps between sessions are not in it. The
/// files are written under temporary names and renamed at the end.
/// @param cue       The CUE file. The BIN file gets the same name with ".bin".
/// @param image     The image to write.
/// @param progress  Receives 0 to 1. Can be empty.
/// @param cancel    The cancel flag. Can be null.
/// It fails with invalid_argument for an image whose first track starts before LBA 0, with the errors of the image,
/// with io, and with conflict when cancel becomes true.
[[nodiscard]] Result<void> write_bin_cue(const std::filesystem::path& cue, DiscImage& image,
                                         const std::function<void(f64)>& progress = {},
                                         const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::fs
