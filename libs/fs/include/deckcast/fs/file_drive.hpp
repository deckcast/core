// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A RawDrive on an image file of a whole drive (a raw .img or .dd file), so that the partition and format tools
/// work on an image as on a USB drive.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <filesystem>
#include <fstream>
#include <memory>

namespace dc::fs {

/// A drive in an image file. Reads and writes use whole sectors, as on a real drive.
class FileDrive final : public RawDrive {
public:
    /// Opens an image file. Its size must be a whole number of sectors. With DriveAccess::read_only the drive refuses
    /// writes. It fails with not_found for a missing file, with invalid_argument for a size that is not whole
    /// sectors, and with io when the file cannot be opened.
    [[nodiscard]] static Result<std::unique_ptr<FileDrive>> open(const std::filesystem::path& file,
                                                                 DriveAccess access = DriveAccess::read_write,
                                                                 u32 sector_size = 512);

    /// Makes a new image file of size bytes (rounded down to whole sectors), filled with zeros, and opens it. An
    /// existing file is replaced. It fails with io when the file cannot be made.
    [[nodiscard]] static Result<std::unique_ptr<FileDrive>> create(const std::filesystem::path& file, u64 size,
                                                                   u32 sector_size = 512);

    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }
    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return sector_size_; }
    /// Writes whole sectors. A drive open for reads only refuses with unsupported.
    Result<void> write(u64 offset, std::span<const u8> data) override;
    /// Reads whole sectors.
    Result<void> read(u64 offset, std::span<u8> data) override;
    /// Writes the buffers of the file.
    Result<void> flush() override;

private:
    /// Keeps the open file.
    FileDrive(std::fstream file, u64 size, u32 sector_size, DriveAccess access) noexcept;

    std::fstream file_;
    u64 size_;
    u32 sector_size_;
    DriveAccess access_;
};

}  // namespace dc::fs
