// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/hash.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/text_format.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs_jobs/usb_write.hpp>

#include "image_reader.hpp"
#include "usb_plan.hpp"

#include <algorithm>
#include <chrono>
#include <span>
#include <system_error>

namespace dc::fs_jobs {

namespace {

/// The start of the first partition: 1 MiB.
constexpr u64 kPartitionStart = 1ULL << 20U;

/// Rounds a number of bytes up to whole sectors.
u64 round_up(u64 bytes, u32 sector) {
    return (bytes + sector - 1) / sector * sector;
}

/// Compares a drive with the bytes that it must have, and keeps the MD5 of the drive.
class DriveCheck {
public:
    /// Keeps the drive and the result that gets the differences.
    DriveCheck(fs::RawDrive& drive, UsbDriveResult& result) : drive_(drive), result_(result) {}

    /// Reads the bytes at an offset of the drive and compares them with want. It gives false, and puts the error in the
    /// result, when the drive cannot be read.
    [[nodiscard]] bool compare(u64 offset, std::span<const u8> want) {
        const auto bytes = static_cast<usize>(round_up(want.size(), drive_.sector_size()));
        back_.resize(std::max(back_.size(), bytes));
        if (auto got = drive_.read(offset, std::span<u8>(back_).first(bytes)); !got.ok()) {
            result_.error = "Verify: " + got.error().message;
            return false;
        }
        md5_.update(std::span<const u8>(back_).first(want.size()));
        if (result_.first_difference < 0) {
            const auto at = std::mismatch(want.begin(), want.end(), back_.begin());
            if (at.first != want.end()) {
                result_.first_difference = static_cast<s64>(offset) + (at.first - want.begin());
            }
        }
        return true;
    }

    /// Notes that all bytes were read, and keeps the MD5 in the result.
    void finish() {
        result_.verified = true;
        result_.drive_md5 = md5_.finish_hex();
    }

private:
    fs::RawDrive& drive_;
    UsbDriveResult& result_;
    std::vector<u8> back_;  // The bytes of the drive.
    Md5 md5_;
};

/// Gives the FAT32 label of an ISO label: up to 11 characters.
std::string fat_label(const std::string& iso_label) {
    std::string label = iso_label.substr(0, std::min<usize>(iso_label.size(), 11));
    while (!label.empty() && label.back() == ' ') {
        label.pop_back();
    }
    return label.empty() ? std::string("DECKCAST") : label;
}

/// The place of one file on a drive, for the verification.
struct FilePlace {
    const fs::FatNode* node{nullptr};  ///< The file of the ISO.
    u64 offset{0};                     ///< The byte offset of the data from the start of the drive.
    u64 size{0};                       ///< The bytes of the file.
};

/// What write_uefi_drive() put on a drive.
struct UefiDrive {
    std::vector<FilePlace> files;  ///< Each file of each partition, in the order of the writes.
    u64 written{0};                ///< The bytes from the start of the drive to the end of the last data.
    bool split{false};             ///< The drive has a FAT32 boot partition and an NTFS partition.
};

/// Gives the size of the FAT32 boot partition for its files: the files, a tenth more and 16 MiB, in whole MiB,
/// and at least 64 MiB.
u64 boot_partition_bytes(const std::vector<fs::FatNode>& nodes) {
    u64 files = 0;
    for (const auto& n : nodes) {
        files += n.folder ? 0 : n.size;
    }
    const u64 bytes = files + files / 10 + (16ULL << 20U);
    return std::max<u64>(64ULL << 20U, (bytes + (1ULL << 20U) - 1) / (1ULL << 20U) * (1ULL << 20U));
}

/// Makes one drive bootable with UEFI: clears the old tables, writes the volumes with the files, then the MBR.
/// Without plan.ntfs, the drive gets one FAT32 partition with plan.files. With plan.ntfs, it gets an active FAT32
/// boot partition (type 0Ch) with the boot files and an NTFS partition (type 07h) with all the files. The
/// control is of this drive.
Result<UefiDrive> write_uefi_drive(fs::RawDrive& drive, const detail::IsoFiles& iso, const detail::UefiPlan& plan,
                                   const std::string& label, const JobControl& control) {
    const u32 ss = drive.sector_size();
    const u64 first = kPartitionStart / ss;
    const u64 sectors = std::min<u64>(drive.size() / ss > first ? drive.size() / ss - first : 0, 0xFFFFFFFFULL);
    if (auto cleared = fs::clear_partition_tables(drive); !cleared.ok()) {
        return cleared.error();
    }
    const u32 id = static_cast<u32>(std::chrono::system_clock::now().time_since_epoch().count());
    UefiDrive out;
    out.split = plan.ntfs;
    std::vector<const fs::FatNode*> sources;
    if (out.split) {
        sources = detail::boot_nodes(iso);
    } else {
        for (const auto& n : plan.files) {
            sources.push_back(&n);
        }
    }
    std::vector<fs::FatNode> fat_files;
    fat_files.reserve(sources.size());
    for (const auto* n : sources) {
        fat_files.push_back(*n);
    }
    const u64 fat_sectors = out.split ? std::min<u64>(boot_partition_bytes(fat_files) / ss, sectors) : sectors;
    u64 fat_bytes = 0;
    for (const auto& n : fat_files) {
        fat_bytes += n.folder ? 0 : n.size;
    }
    const f64 total = static_cast<f64>(fat_bytes + (out.split ? iso.file_bytes : 0));
    const f64 fat_share = total > 0 ? static_cast<f64>(fat_bytes) / total : 1.0;
    fs::Fat32Options options;
    options.label = fat_label(label);
    options.volume_id = id;
    options.hidden_sectors = static_cast<u32>(first);
    options.bios_boot = detail::has_bios_loader(fat_files);
    auto fat = fs::write_fat32(drive, first * ss, fat_sectors * ss, fat_files, options,
                               control.part(0.0, fat_share).progress_function(), control.cancel_flag());
    if (!fat.ok()) {
        return fat.error();
    }
    const u64 fat_start = first * ss;
    usize file = 0;
    for (const auto* n : sources) {
        if (n->folder) {
            continue;
        }
        const auto& place = fat.value().files.at(file++);
        out.files.push_back({n, fat_start + place.offset, place.size});
    }
    out.written = fat_start + fat.value().layout.data_offset() +
                  u64{fat.value().used_clusters} * fat.value().layout.cluster_bytes();
    std::vector<fs::MbrPartition> partitions{
        fs::MbrPartition{0x0C, true, static_cast<u32>(first), static_cast<u32>(fat_sectors)}};
    if (out.split) {
        const u64 ntfs_first = first + fat_sectors;
        const u64 ntfs_sectors = sectors > fat_sectors ? sectors - fat_sectors : 0;
        fs::NtfsOptions ntfs_options;
        ntfs_options.label =
            label.empty() ? std::string("DeckCast") : label.substr(0, std::min<usize>(label.size(), 32));
        ntfs_options.serial = (u64{id} << 32U) | 0x44430000ULL;
        ntfs_options.hidden_sectors = static_cast<u32>(ntfs_first);
        ntfs_options.small_files_in_records = false;
        auto written = fs::write_ntfs(drive, ntfs_first * ss, ntfs_sectors * ss, iso.nodes, ntfs_options,
                                      control.part(fat_share, 1.0).progress_function(), control.cancel_flag());
        if (!written.ok()) {
            return written.error();
        }
        file = 0;
        for (const auto& n : iso.nodes) {
            if (n.folder) {
                continue;
            }
            const auto& place = written.value().files.at(file++);
            if (place.size > 0) {
                out.files.push_back({&n, ntfs_first * ss + place.offset, place.size});
            }
        }
        out.written = ntfs_first * ss + written.value().used_clusters * written.value().layout.cluster_bytes;
        partitions.push_back(
            fs::MbrPartition{0x07, false, static_cast<u32>(ntfs_first), static_cast<u32>(ntfs_sectors)});
    }
    auto mbr = fs::make_mbr(partitions, options.bios_boot ? fs::bios_mbr_code() : fs::no_bios_boot_code(), id);
    if (!mbr.ok()) {
        return mbr.error();
    }
    std::vector<u8> sector(ss, 0);
    std::copy(mbr.value().begin(), mbr.value().end(), sector.begin());
    if (auto w = drive.write(0, sector); !w.ok()) {
        return w.error();
    }
    return out;
}

/// Reads each file from the drive at its place and compares it with the ISO.
/// @param drive      The drive.
/// @param placed     The places of the files.
/// @param result     Gets the MD5 of the files of the drive and the first difference.
/// @param image_md5  Gets the MD5 of the files of the ISO.
/// @param control    The progress and the cancel flag of this step.
Result<void> verify_uefi_drive(fs::RawDrive& drive, const UefiDrive& placed, UsbDriveResult& result,
                               std::string& image_md5, const JobControl& control) {
    DriveCheck check(drive, result);
    Md5 iso_sum;
    std::vector<u8> buffer(static_cast<usize>(detail::kDrivePartBytes));
    u64 total = 0;
    for (const auto& place : placed.files) {
        total += place.size;
    }
    u64 done = 0;
    for (const auto& place : placed.files) {
        for (u64 at = 0; at < place.size; at += buffer.size()) {
            if (auto go = control.check(); !go.ok()) {
                return go;
            }
            const auto want =
                std::span<u8>(buffer).first(static_cast<usize>(std::min<u64>(buffer.size(), place.size - at)));
            if (auto read = place.node->read(at, want); !read.ok()) {
                return read;
            }
            iso_sum.update(want);
            if (!check.compare(place.offset + at, want)) {
                return {};
            }
            done += want.size();
            control.report(done, total);
        }
    }
    check.finish();
    image_md5 = iso_sum.finish_hex();
    return {};
}

/// Writes each part of the image to each drive that has no error, then flushes the drives.
/// @param in       The image.
/// @param targets  The drives.
/// @param buffer   Memory for one part. Its size is a multiple of each sector size.
/// @param result   Gets the written bytes and the errors of the drives, and the MD5 of the image.
/// @param control  The progress and the cancel flag of this step.
Result<void> write_parts(detail::ImageReader& in, const std::vector<UsbTarget>& targets, std::span<u8> buffer,
                         UsbWriteResult& result, const JobControl& control) {
    Md5 image_md5;
    for (u64 offset = 0; offset < in.bytes(); offset += buffer.size()) {
        if (auto go = control.check(); !go.ok()) {
            return go;
        }
        if (auto read = in.read(offset, buffer); !read.ok()) {
            return read;
        }
        const u64 data = std::min<u64>(buffer.size(), in.bytes() - offset);
        image_md5.update(buffer.first(static_cast<usize>(data)));
        for (usize i = 0; i < targets.size(); ++i) {
            auto& r = result.drives[i];
            if (!r.error.empty()) {
                continue;
            }
            const u64 bytes = round_up(data, targets[i].drive->sector_size());
            if (auto w = targets[i].drive->write(offset, buffer.first(static_cast<usize>(bytes))); !w.ok()) {
                r.error = w.error().message;
                continue;
            }
            r.written = offset + bytes;
        }
        control.report(offset + data, in.bytes());
    }
    result.image_md5 = image_md5.finish_hex();
    for (usize i = 0; i < targets.size(); ++i) {
        if (result.drives[i].error.empty()) {
            if (auto flushed = targets[i].drive->flush(); !flushed.ok()) {
                result.drives[i].error = flushed.error().message;
            }
        }
    }
    return {};
}

/// Reads one drive again and compares it with the image, part by part.
Result<void> verify_parts(detail::ImageReader& in, fs::RawDrive& drive, std::span<u8> buffer, UsbDriveResult& result,
                          const JobControl& control) {
    DriveCheck check(drive, result);
    for (u64 offset = 0; offset < in.bytes(); offset += buffer.size()) {
        if (auto go = control.check(); !go.ok()) {
            return go;
        }
        if (auto read = in.read(offset, buffer); !read.ok()) {
            return read;
        }
        const u64 data = std::min<u64>(buffer.size(), in.bytes() - offset);
        if (!check.compare(offset, buffer.first(static_cast<usize>(data)))) {
            return {};
        }
        control.report(offset + data, in.bytes());
    }
    check.finish();
    return {};
}

}  // namespace

/// Tells if each drive is good.
bool UsbWriteResult::ok() const noexcept {
    return !drives.empty() && std::all_of(drives.begin(), drives.end(), [](const UsbDriveResult& d) { return d.ok(); });
}

/// Checks the drives, then selects the mode.
Result<UsbWriteResult> UsbWriteJob::execute(const JobControl& control) {
    if (targets_.empty()) {
        return fail(ErrorCode::invalid_argument, "Select one or more USB drives");
    }
    for (const auto& t : targets_) {
        if (t.drive == nullptr) {
            return fail(ErrorCode::invalid_argument, "No drive for " + t.device);
        }
    }
    return settings_.mode == UsbWriteMode::uefi ? write_uefi(control) : write_as_is(control);
}

/// Checks the sizes, writes the parts, then verifies each drive. The verification is the second half.
Result<UsbWriteResult> UsbWriteJob::write_as_is(const JobControl& control) const {
    auto opened = detail::ImageReader::open(image_);
    if (!opened.ok()) {
        return opened.error();
    }
    auto& in = opened.value();
    if (in.bytes() == 0) {
        return fail(ErrorCode::invalid_argument, "The image is empty");
    }
    u64 smallest = targets_.front().drive->size();
    u32 largest_sector = 0;
    for (const auto& t : targets_) {
        smallest = std::min(smallest, t.drive->size());
        largest_sector = std::max(largest_sector, t.drive->sector_size());
    }
    if (in.virtual_disk()) {
        (void)in.trim_to(smallest);  // The size check that follows refuses a disk that cannot be cut.
    }
    UsbWriteResult result;
    result.image = image_;
    result.image_bytes = in.bytes();
    for (const auto& t : targets_) {
        if (round_up(in.bytes(), t.drive->sector_size()) > t.drive->size()) {
            return fail(ErrorCode::invalid_argument, "The image (" + format_size(in.bytes()) + ") is larger than " +
                                                         t.device + " (" + format_size(t.drive->size()) + ")");
        }
        result.drives.emplace_back().device = t.device;
    }
    std::vector<u8> buffer(static_cast<usize>(round_up(detail::kDrivePartBytes, largest_sector)));
    const auto writing = control.part(0.0, settings_.verify ? 0.5 : 1.0, "Writing");
    if (auto r = write_parts(in, targets_, buffer, result, writing); !r.ok()) {
        return r.error();
    }
    if (!settings_.verify) {
        return result;
    }
    const auto verifying = control.part(0.5, 1.0, "Verifying");
    const f64 share = 1.0 / static_cast<f64>(targets_.size());
    for (usize i = 0; i < targets_.size(); ++i) {
        if (!result.drives[i].error.empty()) {
            continue;
        }
        const f64 from = share * static_cast<f64>(i);
        if (auto r = verify_parts(in, *targets_[i].drive, buffer, result.drives[i], verifying.part(from, from + share));
            !r.ok()) {
            return r.error();
        }
    }
    return result;
}

/// Opens the files of the image and checks the drives, then writes and verifies each drive in turn.
Result<UsbWriteResult> UsbWriteJob::write_uefi(const JobControl& control) const {
    std::error_code error;
    const auto size = std::filesystem::file_size(image_, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot find the image " + path_to_utf8(image_));
    }
    auto opened = detail::open_iso_files(image_);
    if (!opened.ok()) {
        return fail(ErrorCode::invalid_argument, "The image has no ISO 9660 or UDF volume to copy (" +
                                                     opened.error().message + "). Write it as it is");
    }
    const auto& iso = opened.value();
    for (const auto& t : targets_) {
        const u64 bytes = t.drive->size() > kPartitionStart ? t.drive->size() - kPartitionStart : 0;
        if (auto plan = fs::plan_fat32(bytes, t.drive->sector_size()); !plan.ok()) {
            return fail(ErrorCode::invalid_argument, t.device + ": " + plan.error().message);
        }
    }
    const auto plan = detail::plan_uefi(iso, settings_);
    UsbWriteResult result;
    result.image = image_;
    result.mode = UsbWriteMode::uefi;
    result.split = plan.ntfs;
    result.wim_parts = plan.wim_parts;
    result.bios_boot = detail::has_bios_loader(iso.nodes);
    result.image_bytes = size;
    const f64 share = 1.0 / static_cast<f64>(targets_.size());
    const f64 write_share = settings_.verify ? 0.5 : 1.0;
    for (usize i = 0; i < targets_.size(); ++i) {
        auto& drive = *targets_[i].drive;
        auto& r = result.drives.emplace_back();
        r.device = targets_[i].device;
        const auto turn = control.part(share * static_cast<f64>(i), share * static_cast<f64>(i + 1));
        auto placed = write_uefi_drive(drive, iso, plan, iso.label, turn.part(0.0, write_share, "Writing"));
        if (!placed.ok()) {
            if (placed.error().code == ErrorCode::conflict) {
                return placed.error();
            }
            r.error = placed.error().message;
            continue;
        }
        r.written = placed.value().written;
        if (auto flushed = drive.flush(); !flushed.ok()) {
            r.error = flushed.error().message;
            continue;
        }
        if (settings_.verify) {
            const auto verifying = turn.part(0.5, 1.0, "Verifying");
            if (auto v = verify_uefi_drive(drive, placed.value(), r, result.image_md5, verifying); !v.ok()) {
                return v.error();
            }
        }
    }
    return result;
}

/// Opens each device, then writes.
Result<UsbWriteResult> write_usb_devices(const std::filesystem::path& image, const std::vector<std::string>& devices,
                                         const UsbWriteSettings& settings, const JobControl& control) {
    std::vector<std::unique_ptr<fs::RawDrive>> opened;
    std::vector<UsbTarget> targets;
    for (const auto& device : devices) {
        auto drive = fs::open_removable_drive(device);
        if (!drive.ok()) {
            return drive.error();
        }
        opened.push_back(std::move(drive).value());
        targets.push_back({device, opened.back().get()});
    }
    return UsbWriteJob(image, std::move(targets), settings).run(control);
}

}  // namespace dc::fs_jobs
