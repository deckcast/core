// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Scrambled CD dumps: the bytes of a CD as a drive gives them when it reads all sectors as audio. The data sectors
/// still have the scrambler of ECMA-130, and the sectors do not start at a multiple of 2352 bytes, because the write
/// offset of the disc moves them.
///
/// - .scram (redumper): the disc from LBA -45150, which is 10 minutes before LBA 0. The companions have the same name:
///   .fulltoc and .toc (the READ TOC responses of the drive) and .subcode (96 bytes of raw sub-channel for each
///   sector).
/// - .scrap (redumper): as .scram, with data sectors that the drive descrambled.
/// - .scm (DiscImageCreator): the disc without the lead-in. The companions are .ccd (a CloneCD control file) and .sub
///   (96 bytes of packed sub-channel for each sector).
///
/// The reader takes the tracks from the first companion that is usable: .fulltoc, .ccd, .toc. Then the sub-channel
/// gives the pregaps and the indexes. Without a TOC, the layout comes from the sub-channel, or from the headers of the
/// sectors. The headers of the data sectors give the write offset of each session. A disc without a data track gives no
/// write offset: its sectors are read with an offset of 0.
///
/// The rules come from ECMA-130, MMC and the public documentation of the programs only. No code of another program was
/// examined. See dub/clean-room/scram-format.md in the project files.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <filesystem>
#include <memory>

namespace dc::fs {

/// The sectors before LBA 0 in a .scram file.
inline constexpr u32 kScramLeadInSectors = 45150;

/// Opens a scrambled CD dump from its .scram, .scrap or .scm file. DiscImage::read_raw() gives data sectors without the
/// scrambler. It fails with not_found for a missing file, and with parse when the TOC has a data track but the file has
/// no data sector of it, or when no usable track layout is found.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_scrambled_image(const std::filesystem::path& file);

}  // namespace dc::fs
