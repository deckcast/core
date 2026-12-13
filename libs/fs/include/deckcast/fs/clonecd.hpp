// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CloneCD images: a CCD control file (INI text with the full TOC and the tracks), an IMG file of raw 2352-byte
/// sectors from LBA 0 to the lead-out of the last session, and a SUB file with 96 bytes of packed sub-channel
/// (P to W) for each sector of the IMG file.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>

namespace dc::fs {

/// Opens a CloneCD image from its CCD file. The IMG and SUB files have the same name with the extension .img and
/// .sub (in lower or upper case). Without a SUB file, or with a short one, the image has no sub-channel. It fails
/// with not_found when the CCD or the IMG file is missing, and with parse for a CCD file without a usable TOC.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_clonecd(const std::filesystem::path& ccd);

/// Writes a disc image as a CloneCD image: the CCD file and, next to it, the IMG and SUB files. The IMG file has
/// all sectors from LBA 0 to the lead-out of the last session; sectors between sessions are zeros. The SUB file has
/// the sub-channel of the image, or P and Q made from the layout. The files are written under temporary names and
/// renamed at the end, so a failure does not leave a part-written image. The progress gives 0 to 1. It fails with
/// invalid_argument for an image whose first track starts before LBA 0, with the errors of the image, with io, and
/// with conflict when cancel becomes true.
[[nodiscard]] Result<void> write_clonecd(const std::filesystem::path& ccd, DiscImage& image,
                                         const std::function<void(f64)>& progress = {},
                                         const std::atomic<bool>* cancel = nullptr);

/// Gives the text of the CCD file of a layout.
[[nodiscard]] std::string format_ccd(const DiscLayout& layout);

}  // namespace dc::fs
