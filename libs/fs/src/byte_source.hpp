// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A BlockSource over a run of bytes that a reader gives at byte offsets: the base of the compressed image and the
/// virtual disk readers.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>

#include <span>

namespace dc::fs::detail {

/// A source of the bytes of an image. Subclasses give read_at() for offsets inside size(); this class makes the blocks
/// and puts zeros after the end of the image.
class ByteSource : public BlockSource {
public:
    /// Makes a source of size bytes, with blocks of block_size bytes.
    ByteSource(u64 size, u32 block_size) noexcept : size_(size), block_(block_size) {}

    /// Gives the size of one block.
    [[nodiscard]] u32 block_size() const noexcept override { return block_; }
    /// Gives the blocks: the bytes divided by the block size, rounded up.
    [[nodiscard]] u64 block_count() const noexcept override { return (size_ + block_ - 1) / block_; }
    /// Reads whole blocks through read_at().
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

    /// Gives the bytes of the image.
    [[nodiscard]] u64 byte_size() const noexcept { return size_; }
    /// Reads bytes of the image at an offset, with zeros after its end.
    Result<void> read_image(u64 offset, std::span<u8> out);
    /// Selects the block size from the size and the first bytes: 2352 for a raw CD image (the sync pattern at byte 0
    /// and a size that is a multiple of 2352), 2048 for a multiple of 2048, else 512.
    Result<void> pick_block_size();

protected:
    /// Reads bytes at an offset. The range is inside the image.
    virtual Result<void> read_at(u64 offset, std::span<u8> out) = 0;
    /// Changes the size of the image, for a reader that learns it only after it opened the image.
    void set_byte_size(u64 size) noexcept { size_ = size; }
    /// Changes the block size.
    void set_block_size(u32 block_size) noexcept { block_ = block_size; }

private:
    u64 size_;
    u32 block_;
};

}  // namespace dc::fs::detail
