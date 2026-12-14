// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of the compressed image readers and writers that are in more than one source file.

#include "byte_source.hpp"
#include "image_io.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/packed_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>

namespace dc::fs::detail {

/// A source of a compressed image with its facts.
class PackedByteSource : public ByteSource {
public:
    /// Makes a source of size bytes with the facts of the image.
    PackedByteSource(u64 size, PackedInfo info) : ByteSource(size, 512), info_(std::move(info)) { info_.size = size; }
    /// Gives the facts of the image.
    [[nodiscard]] const PackedInfo& info() const noexcept { return info_; }

protected:
    /// Changes the size of the image and of the facts.
    void set_size(u64 size) noexcept {
        set_byte_size(size);
        info_.size = size;
    }
    /// Changes the facts.
    PackedInfo& mutable_info() noexcept { return info_; }

private:
    PackedInfo info_;
};

/// Opens a gzip file: all members, one after the other.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_gzip(std::unique_ptr<RandomFile> file);
/// Opens a bzip2 file: all streams, one after the other.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_bzip2(std::unique_ptr<RandomFile> file);
/// Opens the largest file of a ZIP archive.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_zip(std::unique_ptr<RandomFile> file);

/// Writes a gzip file.
[[nodiscard]] Result<void> write_gzip(OutputFile& out, BlockSource& source, const PackOptions& options,
                                      const std::function<void(f64)>& progress, const std::atomic<bool>* cancel);
/// Writes a bzip2 file.
[[nodiscard]] Result<void> write_bzip2(OutputFile& out, BlockSource& source, const PackOptions& options,
                                       const std::function<void(f64)>& progress, const std::atomic<bool>* cancel);
/// Writes a ZIP archive with one file.
[[nodiscard]] Result<void> write_zip(OutputFile& out, BlockSource& source, const PackOptions& options,
                                     const std::function<void(f64)>& progress, const std::atomic<bool>* cancel);

/// Gives the bytes of a source that hold image data: the blocks, without the zeros after the end of a compressed or
/// virtual image of this library.
[[nodiscard]] u64 source_bytes(const BlockSource& source) noexcept;

}  // namespace dc::fs::detail
