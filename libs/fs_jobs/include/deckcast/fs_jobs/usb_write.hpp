// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Writes an image file to one or more removable drives and verifies each drive. The drives come from
/// dc::fs::list_removable_drives(). The system drive is never one of them. The job erases the drives, so the program
/// must ask the user before it runs the job.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs_jobs {

/// How UsbWriteJob puts an image on a drive.
enum class UsbWriteMode {
    as_is,  ///< Write the image as it is, from the first sector. For hybrid ISOs and drive images.
    uefi,   ///< Make an MBR with one FAT32 partition and copy the files of the ISO to it. UEFI boots from
            ///< \EFI\BOOT. For ISOs that are not hybrid. A Windows install.wim of 4 GiB or more is split into
            ///< .swm parts. An ISO with another file of 4 GiB or more also gets an NTFS partition with all the files.
};

/// Gives the name of a mode for the command line: "as-is" or "uefi".
[[nodiscard]] const char* usb_write_mode_name(UsbWriteMode mode) noexcept;

/// Reads a mode name of usb_write_mode_name(). It fails with invalid_argument for another name.
[[nodiscard]] Result<UsbWriteMode> parse_usb_write_mode(std::string_view name);

/// The settings of a write to USB drives.
struct UsbWriteSettings {
    bool verify{true};                       ///< Read each drive again after the write and compare it with the image.
    UsbWriteMode mode{UsbWriteMode::as_is};  ///< How the image goes on the drives.
    bool ntfs{false};  ///< uefi mode: also make the NTFS partition with all the files when no file is 4 GiB or more.
    bool split_wim{false};  ///< uefi mode: split sources/install.wim into .swm parts when it is less than 4 GiB too.
    u64 wim_part_bytes{u64{3800} << 20U};  ///< uefi mode: the largest part of a split install.wim.
};

/// The facts of an image for a USB drive.
struct UsbImageFacts {
    u64 bytes{0};                          ///< The size of the image file.
    bool volume{false};                    ///< The image has an ISO 9660 or UDF volume with files to copy.
    bool hybrid{false};                    ///< The image has an MBR partition table (a hybrid ISO or a drive image).
    bool udf{false};                       ///< The image has a UDF volume.
    bool from_udf{false};                  ///< The files and the label come from UDF, not from ISO 9660.
    std::string label;                     ///< The volume label.
    usize files{0};                        ///< The files of the volume.
    u64 file_bytes{0};                     ///< The bytes of the files.
    std::string efi_loader;                ///< The UEFI boot file, for example "EFI/BOOT/BOOTX64.EFI", or empty.
    bool bios_loader{false};               ///< The root folder has bootmgr, so a uefi drive also boots with BIOS.
    std::vector<std::string> large_files;  ///< The files of 4 GiB or more.
    usize wim_parts{0};  ///< The .swm parts of sources/install.wim in uefi mode, or 0 when the large files go to NTFS.
    std::string virtual_disk;  ///< The format of a virtual disk image (for example "VHD"), else empty. bytes is
                               ///< then the size of the disk, and the image is written as it is (its sectors).

    /// Gives the mode that fits the image: as_is for a hybrid image or an image without a volume of files, and uefi
    /// for an ISO with a UEFI boot file and no partition table.
    [[nodiscard]] UsbWriteMode suggested_mode() const noexcept;
};

/// Reads the facts of an image: the partition table, the ISO 9660 and UDF volumes and the files. It fails with
/// not_found and io for the file.
[[nodiscard]] Result<UsbImageFacts> inspect_usb_image(const std::filesystem::path& image);

/// Gives one line for the facts of an image, for example "ISO 9660 \"DEBIAN\", 812 files, 650 MB, hybrid".
[[nodiscard]] std::string describe_usb_image(const UsbImageFacts& facts);

/// One drive to write: its device name (for the result) and the open drive.
struct UsbTarget {
    std::string device;            ///< The device name, for example "/dev/sdb".
    fs::RawDrive* drive{nullptr};  ///< The open drive. It must live longer than the write.
};

/// The result of one drive.
struct UsbDriveResult {
    std::string device;        ///< The device name.
    u64 written{0};            ///< The bytes written, with the zeros to the end of the last sector.
    bool verified{false};      ///< The verification ran to the end.
    std::string drive_md5;     ///< The MD5 of the first image bytes of the drive, after the verification.
    s64 first_difference{-1};  ///< The byte offset of the first byte that differs from the image, or -1.
    std::string error;         ///< Why the write or the verification of this drive stopped. Empty when it worked.

    /// Tells if the drive was written, and verified with no difference when a verification ran.
    [[nodiscard]] bool ok() const noexcept { return error.empty() && first_difference < 0; }
};

/// The result of a write to USB drives.
struct UsbWriteResult {
    std::filesystem::path image;             ///< The image file.
    UsbWriteMode mode{UsbWriteMode::as_is};  ///< The mode of the write.
    bool split{false};                       ///< uefi mode: the drives have a FAT32 boot partition and an NTFS
                                             ///< partition, because the ISO has a file of 4 GiB or more.
    usize wim_parts{0};                      ///< uefi mode: sources/install.wim went to the drives as this many
                                             ///< .swm parts, or 0.
    bool bios_boot{false};                   ///< uefi mode: the drives also boot with BIOS (the ISO has bootmgr).
    u64 image_bytes{0};                      ///< The size of the image.
    std::string image_md5;                   ///< The MD5 of the image.
    std::vector<UsbDriveResult> drives;      ///< The result of each drive, in the order of the targets.

    /// Tells if each drive is good.
    [[nodiscard]] bool ok() const noexcept;
};

/// Writes one image to each drive with the mode of the settings. The job reports steps "Writing" and "Verifying".
///
/// as_is mode writes the image from byte 0, in parts of 4 MiB. Each part goes to each drive in turn, so the image is
/// read one time. The last part gets zeros to a whole sector. A virtual disk (VHD, VHDX, VMDK, VDI or QCOW2, also
/// differencing) is written as its sectors. A virtual disk that is larger than the smallest drive is cut to the drive
/// when the bytes after it are zeros (a VHD rounds up to its geometry).
///
/// uefi mode makes each drive bootable in turn. The drive gets an MBR with one active FAT32 partition (type 0Ch) from
/// 1 MiB to the end, with the files of the UDF volume (when the image has one) or of the ISO 9660 volume.
/// - When the only file of 4 GiB or more is sources/install.wim (or with split_wim), it is split into install.swm,
///   install2.swm and so on (dc::fs::split_wim()), which Windows Setup reads.
/// - When another file has 4 GiB or more, when install.wim cannot be split, or with ntfs, the drive gets two
///   partitions: FAT32 with the files that boot, then NTFS (type 07h) with all the files.
/// - When the root folder has bootmgr, the drive also gets the BIOS boot code of dc_fs.
///
/// With verify, each drive is read again and compared with the image. A drive that fails is noted in its result, and
/// the others continue. run() fails with invalid_argument for no drives, an empty image, a drive that is too small or
/// a uefi image without a volume, with not_found and io for the image file, and with conflict after a cancel. A cancel
/// leaves the drives partly written.
class UsbWriteJob final : public Job<UsbWriteResult> {
public:
    /// Keeps the image, the drives and the settings. The drives must live longer than the job.
    UsbWriteJob(std::filesystem::path image, std::vector<UsbTarget> targets, UsbWriteSettings settings = {})
        : image_(std::move(image)), targets_(std::move(targets)), settings_(std::move(settings)) {}

protected:
    /// Writes the image with the mode of the settings.
    [[nodiscard]] Result<UsbWriteResult> execute(const JobControl& control) override;

private:
    /// Writes the bytes of the image to all drives, then verifies each drive.
    [[nodiscard]] Result<UsbWriteResult> write_as_is(const JobControl& control) const;
    /// Makes each drive bootable with UEFI in turn, and verifies it.
    [[nodiscard]] Result<UsbWriteResult> write_uefi(const JobControl& control) const;

    std::filesystem::path image_;
    std::vector<UsbTarget> targets_;
    UsbWriteSettings settings_;
};

/// Opens each device with dc::fs::open_removable_drive() and runs UsbWriteJob. It fails with the error of the first
/// device that does not open.
[[nodiscard]] Result<UsbWriteResult> write_usb_devices(const std::filesystem::path& image,
                                                       const std::vector<std::string>& devices,
                                                       const UsbWriteSettings& settings = {},
                                                       const JobControl& control = {});

/// Gives one line for a removable drive, for example "/dev/sdb: SanDisk Ultra, USB, 32.0 GB (mounted at /media/x)".
[[nodiscard]] std::string describe_removable_drive(const fs::RemovableDrive& drive);

/// Gives one line for the result of one drive, for example "/dev/sdb: written and verified, MD5 ...".
[[nodiscard]] std::string describe_usb_drive(const UsbDriveResult& drive, bool verify);

}  // namespace dc::fs_jobs
