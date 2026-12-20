// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Alcohol 120% images: an MDS descriptor ("MEDIA DESCRIPTOR", version 1) with session blocks, TOC entry blocks
/// (A0h, A1h, A2h and one for each track), extra blocks (the pregap and the length of each track) and the name of
/// the data file, and an MDF data file with the sectors of the tracks, one after the other. A CD track has raw
/// 2352-byte sectors, or 2448 bytes with the raw 96-byte sub-channel after each sector. A DVD image has one track of
/// 2048-byte sectors. The layout is written from public notes about the format; CI checks the files with libmirage.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>

namespace dc::fs {

/// Opens an Alcohol image from its MDS file. The data file is the MDF file of the same name ("*.mdf") or the file
/// that the MDS names. It fails with not_found for a missing file, with parse for an MDS file without a usable
/// layout, and with unsupported for an MDS version 2 file (Daemon Tools MDX). The first DPM block of the MDS file
/// becomes DiscImage::dpm().
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_alcohol(const std::filesystem::path& mds);

/// Writes a disc image as an Alcohol image: the MDS file and, next to it, the MDF file with the sectors of each
/// track from its pregap (the pregap of track 1 is not stored), as raw 2352-byte sectors, or 2448 bytes with the
/// sub-channel when the image has one, and the DPM data of the image as a DPM block. The files are written under
/// temporary names and renamed at the end. The progress gives 0 to 1. It fails with invalid_argument for an image whose
/// first track starts before LBA 0, with the errors of the image, with io, and with conflict when cancel becomes true.
[[nodiscard]] Result<void> write_alcohol(const std::filesystem::path& mds, DiscImage& image,
                                         const std::function<void(f64)>& progress = {},
                                         const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::fs
