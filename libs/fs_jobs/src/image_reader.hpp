// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads the bytes of an image to write to a drive.

#include <deckcast/base/path.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <system_error>
#include <vector>

namespace dc::fs_jobs::detail {

/// The bytes of one part of a drive read or write: 4 MiB.
inline constexpr u64 kDrivePartBytes = u64{4} << 20U;

/// Reads one part of the image file at an offset into the buffer (bytes after the end of the file are zeros).
inline Result<void> read_part(std::ifstream& in, u64 offset, u64 file_bytes, std::span<u8> out) {
    std::fill(out.begin(), out.end(), u8{0});
    const u64 count = std::min<u64>(out.size(), file_bytes > offset ? file_bytes - offset : 0);
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(count));
    if (static_cast<u64>(in.gcount()) != count) {
        return fail(ErrorCode::io, "Cannot read the image file");
    }
    return {};
}

/// The bytes of an image to write as it is: the bytes of the file, or the sectors of a virtual disk.
class ImageReader {
public:
    /// Opens a file. A virtual disk (VHD, VHDX, VMDK, VDI or QCOW2) gives its sectors.
    [[nodiscard]] static Result<ImageReader> open(const std::filesystem::path& image) {
        ImageReader r;
        if (fs::detect_virtual_disk(image) != fs::VirtualDiskFormat::unknown) {
            auto disk = fs::open_virtual_disk(image);
            if (!disk.ok()) {
                return disk.error();
            }
            r.disk_ = std::move(disk.value());
            r.bytes_ = r.disk_->block_count() * r.disk_->block_size();
            return r;
        }
        std::error_code error;
        r.bytes_ = std::filesystem::file_size(image, error);
        if (error) {
            return fail(ErrorCode::not_found, "Cannot find the image " + path_to_utf8(image));
        }
        r.file_ = std::make_unique<std::ifstream>(image, std::ios::binary);
        if (!*r.file_) {
            return fail(ErrorCode::io, "Cannot open the image " + path_to_utf8(image));
        }
        return r;
    }

    /// Gives the bytes of the image.
    [[nodiscard]] u64 bytes() const noexcept { return bytes_; }
    /// Tells if the image is a virtual disk.
    [[nodiscard]] bool virtual_disk() const noexcept { return disk_ != nullptr; }

    /// Ends the image at a smaller size when the bytes after it are zeros (a virtual disk that is a little larger
    /// than the drive it came from: VHD rounds up to its geometry). It gives false when they are not zeros.
    [[nodiscard]] bool trim_to(u64 size) {
        if (size >= bytes_) {
            return true;
        }
        std::vector<u8> part(static_cast<usize>(kDrivePartBytes));
        for (u64 at = size; at < bytes_; at += part.size()) {
            if (!read(at, part).ok() || std::any_of(part.begin(), part.end(),
                                                    /// Tells if a byte is not zero.
                                                    [](u8 b) { return b != 0; })) {
                return false;
            }
        }
        bytes_ = size;
        return true;
    }

    /// Reads bytes from an offset; the bytes after the end of the image are zeros.
    Result<void> read(u64 offset, std::span<u8> out) {
        if (file_) {
            return read_part(*file_, offset, bytes_, out);
        }
        std::fill(out.begin(), out.end(), u8{0});
        const u32 block = disk_->block_size();
        const u64 end = std::min<u64>(offset + out.size(), disk_->block_count() * block);
        if (offset >= end) {
            return {};
        }
        // The offsets of the writes are multiples of the part size, so they start on a block.
        const u64 first = offset / block;
        const auto count = static_cast<u32>((end - first * block + block - 1) / block);
        const usize skip = static_cast<usize>(offset - first * block);
        std::vector<u8> blocks(usize{count} * block);
        if (auto r = disk_->read(first, count, blocks); !r.ok()) {
            return r;
        }
        const usize n = static_cast<usize>(std::min<u64>(out.size(), end - offset));
        std::copy_n(blocks.begin() + static_cast<std::ptrdiff_t>(skip), n, out.begin());
        return {};
    }

private:
    std::unique_ptr<std::ifstream> file_;    ///< The image file, when it is not a virtual disk.
    std::unique_ptr<fs::BlockSource> disk_;  ///< The sectors of a virtual disk.
    u64 bytes_{0};                           ///< The bytes of the image.
};

}  // namespace dc::fs_jobs::detail
