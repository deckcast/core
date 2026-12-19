// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/file_drive.hpp>

#include <system_error>
#include <utility>

namespace dc::fs {

/// Keeps the open file.
FileDrive::FileDrive(std::fstream file, u64 size, u32 sector_size, DriveAccess access) noexcept
    : file_(std::move(file)), size_(size), sector_size_(sector_size), access_(access) {}

/// Checks the size, then opens the file for reads, or for reads and writes.
Result<std::unique_ptr<FileDrive>> FileDrive::open(const std::filesystem::path& file, DriveAccess access,
                                                   u32 sector_size) {
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error) {
        return fail(error == std::errc::no_such_file_or_directory ? ErrorCode::not_found : ErrorCode::io,
                    "Cannot open the image: " + error.message());
    }
    if (sector_size == 0 || size == 0 || size % sector_size != 0) {
        return fail(ErrorCode::invalid_argument,
                    "The image is not a whole number of " + std::to_string(sector_size) + "-byte sectors");
    }
    const auto mode = access == DriveAccess::read_write ? std::ios::binary | std::ios::in | std::ios::out
                                                        : std::ios::binary | std::ios::in;
    std::fstream stream(file, mode);
    if (!stream) {
        return fail(ErrorCode::io,
                    "Cannot open the image for " + std::string(access == DriveAccess::read_write ? "writes" : "reads"));
    }
    return std::unique_ptr<FileDrive>(new FileDrive(std::move(stream), size, sector_size, access));
}

/// Makes the file with its size, then opens it.
Result<std::unique_ptr<FileDrive>> FileDrive::create(const std::filesystem::path& file, u64 size, u32 sector_size) {
    if (sector_size == 0 || size < sector_size) {
        return fail(ErrorCode::invalid_argument, "The image has one sector at least");
    }
    {
        std::ofstream make(file, std::ios::binary | std::ios::trunc);
        if (!make) {
            return fail(ErrorCode::io, "Cannot make the image");
        }
    }
    std::error_code error;
    std::filesystem::resize_file(file, size / sector_size * sector_size, error);
    if (error) {
        return fail(ErrorCode::io, "Cannot make the image: " + error.message());
    }
    return open(file, DriveAccess::read_write, sector_size);
}

/// Seeks and writes.
Result<void> FileDrive::write(u64 offset, std::span<const u8> data) {
    if (access_ == DriveAccess::read_only) {
        return fail(ErrorCode::unsupported, "The image is open for reads only");
    }
    if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
        return checked;
    }
    file_.clear();
    file_.seekp(static_cast<std::streamoff>(offset));
    file_.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return file_ ? Result<void>{} : fail(ErrorCode::io, "Cannot write the image");
}

/// Seeks and reads.
Result<void> FileDrive::read(u64 offset, std::span<u8> data) {
    if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
        return checked;
    }
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(offset));
    file_.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return file_ ? Result<void>{} : fail(ErrorCode::io, "Cannot read the image");
}

/// Flushes the stream.
Result<void> FileDrive::flush() {
    file_.flush();
    return file_ ? Result<void>{} : fail(ErrorCode::io, "Cannot write the image");
}

}  // namespace dc::fs
