// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/hash.hpp>
#include <deckcast/base/output_files.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/virtual_disk.hpp>
#include <deckcast/fs_jobs/drive_image.hpp>

#include "image_reader.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <span>
#include <system_error>
#include <vector>

namespace dc::fs_jobs {

namespace {

using detail::kDrivePartBytes;

/// The names of the formats, in the order of DriveImageFormat.
constexpr std::array<const char*, 7> kNames{"raw", "vhd-fixed", "vhd-dynamic", "vhdx", "vmdk", "vdi", "qcow2"};

/// The sectors of a drive as a block source. It adds the bytes to an MD5 while the reads come in order.
class DriveSource final : public fs::BlockSource {
public:
    /// Keeps the drive, and the control that gets the progress of the reads.
    DriveSource(fs::RawDrive& drive, JobControl control) : drive_(drive), control_(std::move(control)) {}

    /// Gives the sector size of the drive.
    [[nodiscard]] u32 block_size() const noexcept override { return drive_.sector_size(); }
    /// Gives the sectors of the drive.
    [[nodiscard]] u64 block_count() const noexcept override { return drive_.size() / drive_.sector_size(); }

    /// Reads sectors of the drive and hashes them when they follow the last read.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        if (auto go = control_.check(); !go.ok()) {
            return go;
        }
        const u64 offset = first * block_size();
        const auto bytes = out.first(usize{count} * block_size());
        if (auto r = drive_.read(offset, bytes); !r.ok()) {
            return r;
        }
        if (offset == next_) {
            md5_.update(bytes);
            next_ += bytes.size();
        } else if (offset + bytes.size() > next_) {
            in_order_ = false;
        }
        control_.report(next_, drive_.size());
        return {};
    }

    /// Gives the MD5 of the drive, or an empty text when the reads were not in order or did not reach the end.
    [[nodiscard]] std::string md5() { return in_order_ && next_ == drive_.size() ? md5_.finish_hex() : std::string(); }

private:
    fs::RawDrive& drive_;
    JobControl control_;
    Md5 md5_;              // The MD5 of the bytes in order.
    u64 next_{0};          // The offset of the next byte in order.
    bool in_order_{true};  // False when a read did not follow the one before.
};

/// Gives the MD5 of the first bytes of a source, in parts of 4 MiB.
Result<std::string> source_md5(fs::BlockSource& source, u64 bytes, const JobControl& control) {
    const u32 block = source.block_size();
    if (bytes > source.block_count() * block) {
        return fail(ErrorCode::parse, "The image is shorter than the drive");
    }
    Md5 md5;
    std::vector<u8> part(static_cast<usize>(kDrivePartBytes / block * block));
    for (u64 done = 0; done < bytes;) {
        if (auto go = control.check(); !go.ok()) {
            return go.error();
        }
        const u64 n = std::min<u64>(part.size(), bytes - done);
        if (auto r = source.read(done / block, static_cast<u32>((n + block - 1) / block), part); !r.ok()) {
            return r.error();
        }
        md5.update(std::span<const u8>(part).first(static_cast<usize>(n)));
        done += n;
        control.report(done, bytes);
    }
    return md5.finish_hex();
}

/// Copies the sectors of a source to a file in parts of 4 MiB. The file gets its name when it is complete.
Result<void> write_raw(DriveSource& source, const std::filesystem::path& file) {
    OutputFiles outputs;
    const auto part_file = outputs.add(file, true);
    if (!part_file.ok()) {
        return part_file.error();
    }
    std::ofstream out(part_file.value(), std::ios::binary | std::ios::trunc);
    const u32 sector = source.block_size();
    const u64 total = source.block_count();
    const auto run = static_cast<u32>(kDrivePartBytes / sector);
    std::vector<u8> part(usize{run} * sector);
    for (u64 first = 0; out && first < total; first += run) {
        const auto count = static_cast<u32>(std::min<u64>(run, total - first));
        if (auto r = source.read(first, count, part); !r.ok()) {
            out.close();
            return r;
        }
        out.write(reinterpret_cast<const char*>(part.data()), static_cast<std::streamsize>(usize{count} * sector));
    }
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return outputs.commit();
}

/// Gives the virtual disk options of a format.
fs::VirtualDiskOptions virtual_options(DriveImageFormat format) {
    fs::VirtualDiskOptions o;
    switch (format) {
        case DriveImageFormat::vhd_fixed:
            o.format = fs::VirtualDiskFormat::vhd;
            o.fixed = true;
            break;
        case DriveImageFormat::vhdx: o.format = fs::VirtualDiskFormat::vhdx; break;
        case DriveImageFormat::vmdk: o.format = fs::VirtualDiskFormat::vmdk; break;
        case DriveImageFormat::vdi: o.format = fs::VirtualDiskFormat::vdi; break;
        case DriveImageFormat::qcow2: o.format = fs::VirtualDiskFormat::qcow2; break;
        default: o.format = fs::VirtualDiskFormat::vhd; break;
    }
    return o;
}

/// Opens an image file as its sectors: a virtual disk, or the bytes of the file (blocks of 1 byte).
Result<std::unique_ptr<fs::BlockSource>> open_image(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::not_found, "The image " + path_to_utf8(file) + " does not exist");
    }
    if (fs::detect_virtual_disk(file) != fs::VirtualDiskFormat::unknown) {
        return fs::open_virtual_disk(file);
    }
    auto raw = fs::FileSource::open(file, 1);
    if (!raw.ok()) {
        return raw.error();
    }
    return std::unique_ptr<fs::BlockSource>(std::move(raw.value()));
}

}  // namespace

/// Looks the name up in the table.
const char* drive_image_format_name(DriveImageFormat format) noexcept {
    return kNames[static_cast<usize>(format)];
}

/// Compares the name with each name of the table (case ignored).
Result<DriveImageFormat> parse_drive_image_format(std::string_view name) {
    std::string lower = text::ascii_lower(name);
    if (lower == "vhd") {
        return DriveImageFormat::vhd_dynamic;
    }
    for (usize i = 0; i < kNames.size(); ++i) {
        if (lower == kNames[i]) {
            return static_cast<DriveImageFormat>(i);
        }
    }
    return fail(ErrorCode::invalid_argument, "Unknown drive image format " + std::string(name) +
                                                 " (use raw, vhd-fixed, vhd-dynamic, vhdx, vmdk, vdi or qcow2)");
}

/// Reads the extension.
DriveImageFormat drive_image_format_of(const std::filesystem::path& file) {
    std::string ext = lower_extension(file);
    return ext == ".vhd"     ? DriveImageFormat::vhd_dynamic
           : ext == ".vhdx"  ? DriveImageFormat::vhdx
           : ext == ".vmdk"  ? DriveImageFormat::vmdk
           : ext == ".vdi"   ? DriveImageFormat::vdi
           : ext == ".qcow2" ? DriveImageFormat::qcow2
                             : DriveImageFormat::raw;
}

/// Writes the image from a source that hashes the drive, then hashes the image.
Result<DriveImageResult> DriveReadJob::execute(const JobControl& control) {
    if (drive_.size() == 0 || drive_.sector_size() == 0) {
        return fail(ErrorCode::invalid_argument, "The drive is empty");
    }
    constexpr f64 kVerifyStart = 0.8;
    DriveSource source(drive_, control.part(0.0, settings_.verify ? kVerifyStart : 1.0, "Reading"));
    const auto written = settings_.format == DriveImageFormat::raw
                             ? write_raw(source, settings_.output)
                             : fs::write_virtual_disk(settings_.output, source, virtual_options(settings_.format), {},
                                                      control.cancel_flag());
    if (!written.ok()) {
        return written.error();
    }
    DriveImageResult result;
    result.bytes = drive_.size();
    result.drive_md5 = source.md5();
    if (result.drive_md5.empty()) {
        // The writer did not read the drive in order: read it again for its MD5.
        const JobControl silent({}, control.cancel_flag());
        DriveSource second(drive_, silent);
        auto again = source_md5(second, drive_.size(), silent);
        if (!again.ok()) {
            return again.error();
        }
        result.drive_md5 = std::move(again).value();
    }
    if (settings_.verify) {
        auto image = open_image(settings_.output);
        if (!image.ok()) {
            return image.error();
        }
        auto sum = source_md5(*image.value(), drive_.size(), control.part(kVerifyStart, 1.0, "Verifying"));
        if (!sum.ok()) {
            return sum.error();
        }
        result.image_md5 = std::move(sum).value();
        result.verified = result.image_md5 == result.drive_md5;
    }
    return result;
}

}  // namespace dc::fs_jobs
