// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Virtual disk files of virtual machines: the sectors of a disk in a file that keeps only the parts that were
/// written. The readers give the sectors of the disk as a BlockSource:
///
/// - VHD: fixed, dynamic and differencing disks (the Virtual Hard Disk Image Format Specification of Microsoft).
/// - VHDX: fixed, dynamic and differencing disks, with the replay of the log in memory ([MS-VHDX]).
/// - VMDK: monolithic and split sparse extents, stream-optimized (compressed) extents, flat and zero extents of a
///   descriptor file, and differencing disks with parentFileNameHint (the VMware Virtual Disk Format 1.1 notes).
/// - VDI: fixed, dynamic and differencing disks of VirtualBox (from the public notes of its header).
/// - QCOW and QCOW2: version 1, 2 and 3, with zlib compressed clusters, extended L2 entries and backing files (the
///   QCOW2 format specification of QEMU). zstd clusters and encryption give unsupported.
///
/// A differencing disk opens its parent from the path in the file, relative to its own folder first. A disk opens at
/// most 16 parents.
///
/// The writers make fixed and dynamic VHD files, dynamic VHDX files, monolithic sparse, stream-optimized and flat
/// VMDK files, fixed and dynamic VDI files, and QCOW2 files (version 3, with zlib compressed clusters as an option).
/// All writers leave out blocks of zeros where the format can.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace dc::fs {

class BlockSource;
class DiscImage;

/// The virtual disk formats.
enum class VirtualDiskFormat : u8 {
    unknown,  ///< Not a virtual disk.
    vhd,      ///< Microsoft Virtual PC and Hyper-V (VHD).
    vhdx,     ///< Microsoft Hyper-V (VHDX).
    vmdk,     ///< VMware (VMDK): a descriptor file or a sparse extent.
    vdi,      ///< VirtualBox (VDI).
    qcow,     ///< QEMU copy-on-write, version 1.
    qcow2,    ///< QEMU copy-on-write, version 2 or 3.
};

/// Gives the name of a format, for example "VHDX".
[[nodiscard]] const char* to_string(VirtualDiskFormat format) noexcept;

/// Gives the format of a file from its first bytes (a VHD from its footer). Other files give unknown.
[[nodiscard]] VirtualDiskFormat detect_virtual_disk(const std::filesystem::path& file);

/// The facts of an open virtual disk.
struct VirtualDiskInfo {
    VirtualDiskFormat format{VirtualDiskFormat::unknown};  ///< The format.
    u64 size{0};                                           ///< The bytes of the disk.
    u32 sector_bytes{512};                                 ///< The logical sector size: 512 or 4096.
    u32 block_bytes{0};  ///< The allocation unit: the block, grain or cluster size. 0 for a fixed disk.
    std::string kind;    ///< The kind, for example "dynamic", "differencing" or "streamOptimized".
    std::optional<std::filesystem::path> parent;  ///< The parent of a differencing disk.
};

/// Opens a virtual disk as its sectors (blocks of info.sector_bytes). It fails with not_found for a missing file or
/// parent, with parse for a damaged file, and with unsupported for an encrypted disk or a feature that Dub does not
/// read.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_virtual_disk(const std::filesystem::path& file);

/// Gives the facts of a source of open_virtual_disk(), or nullptr for another source.
[[nodiscard]] const VirtualDiskInfo* virtual_disk_info(const BlockSource& source) noexcept;

/// Opens a virtual disk as a disc image: one Mode 1 track of 2048-byte sectors (four 512-byte sectors each), as a
/// DMG image is opened. A disk that holds an ISO 9660 or UDF volume opens in the image browser like an ISO file.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_virtual_disk_image(const std::filesystem::path& file);

/// The options of write_virtual_disk().
struct VirtualDiskOptions {
    VirtualDiskFormat format{VirtualDiskFormat::vhd};  ///< vhd, vhdx, vmdk, vdi or qcow2.
    bool fixed{false};       ///< VHD and VDI: all blocks in the file. VMDK: a flat extent next to a descriptor.
    bool compressed{false};  ///< VMDK: a stream-optimized extent. QCOW2: zlib clusters.
    u32 block_bytes{0};      ///< The allocation unit; 0 gives the default of the format (VHD and VHDX 2 MiB, VMDK
                             ///< 64 KiB, VDI 1 MiB, QCOW2 64 KiB).
};

/// Writes the sectors of a source as a virtual disk. The disk has the size of the source, rounded up to whole
/// sectors of 512 bytes (VHD rounds up to its CHS geometry). The files are written under temporary names and renamed
/// at the end. The progress gives 0 to 1. It fails with invalid_argument for a format that Dub cannot write or a
/// block size that the format does not permit, with unsupported when the build has no zlib for a compressed disk,
/// with io, and with conflict when cancel becomes true.
[[nodiscard]] Result<void> write_virtual_disk(const std::filesystem::path& file, BlockSource& source,
                                              const VirtualDiskOptions& options,
                                              const std::function<void(f64)>& progress = {},
                                              const std::atomic<bool>* cancel = nullptr);

/// Writes the 2048-byte user data of the first data track of a disc image as a virtual disk. It fails with
/// invalid_argument for an image without a data track, and with the errors of the other write_virtual_disk().
[[nodiscard]] Result<void> write_virtual_disk(const std::filesystem::path& file, DiscImage& image,
                                              const VirtualDiskOptions& options,
                                              const std::function<void(f64)>& progress = {},
                                              const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::fs
