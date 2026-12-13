// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Splits a Windows image (.wim) into a spanned set of parts (install.swm, install2.swm, ...), so that a FAT32 drive
// can keep an image of 4 GiB or more. Windows Setup reads the parts in place of install.wim. The parts are made while
// they are read: each part is a new header, resources copied from the image as they are stored, a new lookup table
// and a copy of the XML data. Nothing is decompressed or compressed.

#pragma once

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat32.hpp>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// One part of a split image.
struct WimPart {
    std::string name;  ///< The file name: the base name and ".swm" for part 1, and the base name, N and ".swm" after.
    u64 size{0};       ///< The size of the part in bytes.
    FatReader read;    ///< Gives the bytes of the part. It reads the image with the reader given to split_wim().
};

/// The options of split_wim().
struct WimSplitOptions {
    u64 max_part_bytes{u64{3800} << 20};  ///< The largest size of a part. The default is less than 4 GiB.
    std::array<u8, 16> guid{};            ///< The GUID of the spanned set. All zero takes a GUID from the image GUID.
};

/// Plans the parts of a split image.
///
/// wim_size is the size of the image, and read gives its bytes; split_wim() reads the header, the lookup table and the
/// XML data now, and the parts read the resources later. base_name is the name of the parts without ".swm", for
/// example "install". Part 1 has all the metadata resources; the file resources follow in the order of the lookup
/// table, and a new part starts when the next resource does not fit. Each part has its own lookup table, with the
/// resources of the part only, and a copy of the XML data. The integrity table is not kept.
///
/// Fails with parse when the image is not a WIM file, and with unsupported for a spanned image, an image with solid
/// resources (an .esd file) or a resource that does not fit in one part.
[[nodiscard]] Result<std::vector<WimPart>> split_wim(u64 wim_size, FatReader read, std::string_view base_name,
                                                     const WimSplitOptions& options = {});

}  // namespace dc::fs
