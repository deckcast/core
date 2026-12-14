// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The descriptors of two proprietary CD image containers: BlindWrite 5 and 6, and WinOnCD.
///
/// - BlindWrite: a descriptor (.b5t or .b6t, "BWT5 STREAM SIGN" at byte 0) and data files (.b5i or .b6i). The
///   descriptor has data blocks (the data file, its byte offset, the first LBA, the sector count and the byte
///   length of a range of sectors), then for each session a 16-byte header and 64-byte entry records (TOC points
///   A0h to A2h and one record for each track: the type, the sub-channel flag, the pregap, the LBA of index 1, the
///   length and the session).
/// - WinOnCD (.c2d): "Adaptec CeQuadrat VirtualCD File" or "Roxio Image File Format" at byte 0, the number of
///   44-byte track blocks at byte 36 and their table offset at byte 42. Each block is one index of one track: the
///   first and the last LBA, the byte offset, the sector size, the session, the track, the index, the mode and a
///   compression flag.
///
/// These layouts come from a clean-room format description that has no code in it
/// (dub/clean-room/disc-containers-format.md in the project files). That description says that its BlindWrite
/// model was not checked against real files. When the tables of a file are not usable, the readers use
/// open_scanned_image() (deckcast/fs/raw_image.hpp) and the layout has DiscLayout::estimated set.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <filesystem>
#include <memory>

namespace dc::fs {

/// Opens a BlindWrite image from its descriptor (.b5t or .b6t) or from a data file (.b5i or .b6i) next to its
/// descriptor. It fails with not_found for a missing file and with the errors of open_scanned_image() when the
/// tables are not usable.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_blindwrite(const std::filesystem::path& file);

/// Opens a WinOnCD image (.c2d). It fails with not_found for a missing file, with unsupported for compressed
/// track data, and with the errors of open_scanned_image() for a file without the WinOnCD signature or table.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_winoncd(const std::filesystem::path& file);

}  // namespace dc::fs
