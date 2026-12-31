// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of CHD files (Compressed Hunks of Data, version 5) of MAME and its chdman program. A CHD file has the
/// sectors of a CD, a GD-ROM, a DVD or a hard disk in hunks, and each hunk is compressed alone.

#include "packed_internal.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <filesystem>
#include <memory>

namespace dc::fs::detail {

/// Tells if a file has the signature of a CHD file.
[[nodiscard]] bool is_chd(const std::filesystem::path& file);

/// Opens the bytes of the DVD or the hard disk of a CHD file. It fails with unsupported for a CD, whose tracks need
/// open_chd_image(), for a version before 5, for a file that needs its parent file, and for a LaserDisc.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_chd(std::unique_ptr<RandomFile> file);

/// Opens a CHD file as a disc image. A CD or a GD-ROM has all its tracks; other files have one data track.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_chd_image(const std::filesystem::path& file);

}  // namespace dc::fs::detail
