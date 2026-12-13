// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal: the boot record and the boot catalog of a bootable disc, as the El Torito Bootable
/// CD-ROM Format Specification 1.0 gives them. IsoBuilder places the catalog and the images and
/// calls these functions.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <span>
#include <vector>

namespace dc::fs::el_torito {

/// The most boot entries of one catalog.
inline constexpr usize kMaxEntries = 8;

/// Checks the entries: the count, the size of each floppy image, the partition table of a hard
/// disk image and the boot information table.
[[nodiscard]] Result<void> check_entries(const std::vector<BootEntry>& entries);

/// Writes the boot record volume descriptor into one block, with the block of the catalog.
void write_boot_record(std::span<u8> block, u32 catalog);

/// Writes the catalog into one block. images gives the block of each image on the disc, and
/// system_types the partition type of each hard disk image (0 for others).
void write_catalog(std::span<u8> block, const std::vector<BootEntry>& entries, const std::vector<u32>& images,
                   const std::vector<u8>& system_types);

/// Gives the number of 512-byte sectors that the firmware loads for an entry.
[[nodiscard]] u16 load_sectors(const BootEntry& entry) noexcept;

/// Writes the boot information table into bytes 8 to 63 of an image: the block of the primary
/// volume descriptor, the block of the image, its size and the 32-bit sum from byte 64.
void write_info_table(std::span<u8> image, u32 descriptor, u32 block);

/// The values of a hybrid master boot record.
struct Hybrid {
    std::span<const u8> code;  ///< The BIOS boot code: up to 432 bytes. Empty for UEFI only.
    u32 bios_block{0};         ///< The block of the BIOS boot image, when there is code.
    u32 efi_block{0};          ///< The block of the UEFI boot image. 0: no EFI system partition.
    u64 efi_bytes{0};          ///< The size of the UEFI boot image.
    u64 total_blocks{0};       ///< The size of the whole image in blocks.
    u32 signature{0};          ///< The disk signature.
};

/// Writes a master boot record into the first 512 bytes of block 0: the code, the disk signature,
/// the partitions and 55 AA.
void write_hybrid_mbr(std::span<u8> sector, const Hybrid& h);

}  // namespace dc::fs::el_torito
