// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The files that a drive with UEFI boot gets from an ISO image.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/volume.hpp>
#include <deckcast/fs_jobs/usb_write.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace dc::fs_jobs::detail {

/// An open ISO 9660 or UDF volume and the files to copy.
struct IsoFiles {
    std::unique_ptr<fs::FileSource> source;  ///< The image file.
    std::unique_ptr<fs::Volume> volume;      ///< The UDF or ISO 9660 volume that the files come from.
    bool from_udf{false};                    ///< The files come from UDF, not from ISO 9660.
    std::string label;                       ///< The volume label.
    std::vector<fs::FatNode> nodes;          ///< The files and folders, with readers from the volume.
    std::vector<std::string> large_files;    ///< The files of 4 GiB or more.
    u64 file_bytes{0};                       ///< The bytes of the files.
};

/// The files of a UEFI drive: the FAT32 files of a drive with one partition, or the NTFS layout.
struct UefiPlan {
    std::vector<fs::FatNode> files;  ///< The files of the single FAT32 partition, when ntfs is false.
    bool ntfs{false};                ///< Make a FAT32 boot partition and an NTFS partition with all the files.
    usize wim_parts{0};              ///< The parts of sources/install.wim in files, or 0 when it is not split.
};

/// Opens the files of an image: from UDF when the image has UDF (a Windows ISO keeps its files only there), else
/// from ISO 9660.
[[nodiscard]] Result<IsoFiles> open_iso_files(const std::filesystem::path& image);

/// Gives the files and folders of the FAT32 boot partition of a drive with two partitions.
[[nodiscard]] std::vector<const fs::FatNode*> boot_nodes(const IsoFiles& iso);

/// Tells if the files have bootmgr (the Windows boot manager) in the root folder. The BIOS boot code of dc_fs starts
/// it, so a drive with these files boots with BIOS too.
[[nodiscard]] bool has_bios_loader(const std::vector<fs::FatNode>& nodes);

/// Chooses the files of the UEFI drives, and splits sources/install.wim when that is necessary.
[[nodiscard]] UefiPlan plan_uefi(const IsoFiles& iso, const UsbWriteSettings& settings);

}  // namespace dc::fs_jobs::detail
