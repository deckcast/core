// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads a USB drive or a memory card into an image file. The image is a file of sectors (IMG) or a virtual disk: VHD
/// (fixed or dynamic), VHDX, VMDK, VDI or QCOW2. To restore an image, write it to the drive with UsbWriteJob
/// (usb_write.hpp), which also writes virtual disks. The drives come from dc::fs::list_removable_drives(). The system
/// drive is never one of them.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace dc::fs_jobs {

/// The kinds of drive image file.
enum class DriveImageFormat {
    raw,          ///< The sectors as they are (.img, .bin, .dd, .raw).
    vhd_fixed,    ///< A fixed VHD: the sectors and a footer.
    vhd_dynamic,  ///< A dynamic VHD: only the blocks that are not zeros.
    vhdx,         ///< A dynamic VHDX.
    vmdk,         ///< A monolithic sparse VMDK.
    vdi,          ///< A dynamic VDI of VirtualBox.
    qcow2,        ///< A QCOW2 file of QEMU (version 3).
};

/// Gives the name of a format, for example "vhd-dynamic".
[[nodiscard]] const char* drive_image_format_name(DriveImageFormat format) noexcept;

/// Reads a format from its name (raw, vhd-fixed, vhd-dynamic, vhdx, vmdk, vdi or qcow2; vhd is vhd-dynamic). It
/// fails with invalid_argument for another name.
[[nodiscard]] Result<DriveImageFormat> parse_drive_image_format(std::string_view name);

/// Gives the format of a file name from its extension: .vhd is vhd_dynamic, .vhdx, .vmdk, .vdi and .qcow2 are those
/// formats, and other names are raw.
[[nodiscard]] DriveImageFormat drive_image_format_of(const std::filesystem::path& file);

/// What a read did.
struct DriveImageResult {
    u64 bytes{0};           ///< The bytes of the drive that were read.
    std::string drive_md5;  ///< The MD5 of the bytes of the drive.
    std::string image_md5;  ///< The MD5 of the same bytes in the image (after verify), else empty.
    bool verified{false};   ///< The verify ran and the two MD5 values are the same.
};

/// The settings of a read of a drive.
struct DriveReadSettings {
    std::filesystem::path output;                    ///< The image file. An existing file is replaced.
    DriveImageFormat format{DriveImageFormat::raw};  ///< The format of the image file.
    bool verify{true};                               ///< Read the image again and compare its MD5 with the drive.
};

/// Reads all sectors of a drive into an image file, in parts of 4 MiB. The steps are "Reading" and "Verifying" (the
/// last fifth). The image gets its name when the read is complete. A cancel during the verification keeps the image.
/// run() fails with invalid_argument for an empty drive, with io for an error of the drive or the file, with conflict
/// after a cancel, and with the errors of dc::fs::write_virtual_disk().
class DriveReadJob final : public Job<DriveImageResult> {
public:
    /// Keeps the drive and the settings. The drive must live longer than the job.
    DriveReadJob(fs::RawDrive& drive, DriveReadSettings settings) : drive_(drive), settings_(std::move(settings)) {}

protected:
    /// Copies the drive to the image, then verifies the image.
    [[nodiscard]] Result<DriveImageResult> execute(const JobControl& control) override;

private:
    fs::RawDrive& drive_;
    DriveReadSettings settings_;
};

}  // namespace dc::fs_jobs
