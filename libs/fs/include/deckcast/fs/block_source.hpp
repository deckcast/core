// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Sources of fixed-size blocks: an image file, a buffer in memory, or a range of another source.
/// The file system readers of dc_fs read all data through this interface, so that one reader works
/// for an image file, a disc in a drive or a track of a disc image.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <memory>
#include <span>
#include <vector>

namespace dc::fs {

/// A source of blocks of one size. A source is read only. One source must be used by one thread at a time.
class BlockSource {
public:
    /// Closes the source.
    virtual ~BlockSource() = default;

    /// Gives the size of one block in bytes, for example 2048 for a CD or a DVD.
    [[nodiscard]] virtual u32 block_size() const noexcept = 0;

    /// Gives the number of blocks.
    [[nodiscard]] virtual u64 block_count() const noexcept = 0;

    /// Reads count blocks from block first into out. out must hold count * block_size() bytes.
    /// A range past the end gives ErrorCode::invalid_argument; a failed read gives ErrorCode::io.
    virtual Result<void> read(u64 first, u32 count, std::span<u8> out) = 0;

    /// Reads bytes from a byte offset. The read can start and end inside a block.
    Result<void> read_bytes(u64 offset, std::span<u8> out);
};

/// A source that holds all its blocks in memory. The tests and small images use it.
class MemorySource final : public BlockSource {
public:
    /// Makes a source from bytes. The last block is filled with zeros when the size is not a multiple of block_size.
    MemorySource(std::vector<u8> bytes, u32 block_size);

    /// Gives the size of one block.
    [[nodiscard]] u32 block_size() const noexcept override { return block_size_; }
    /// Gives the number of blocks.
    [[nodiscard]] u64 block_count() const noexcept override { return bytes_.size() / block_size_; }
    /// Copies the blocks.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

private:
    std::vector<u8> bytes_;
    u32 block_size_;
};

/// A source that reads an image file, such as an ISO file. The blocks past the end of the file are not part of the
/// source.
class FileSource final : public BlockSource {
public:
    /// Opens a file for reading.
    [[nodiscard]] static Result<std::unique_ptr<FileSource>> open(const std::filesystem::path& file, u32 block_size);

    /// Closes the file.
    ~FileSource() override;
    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;

    /// Gives the size of one block.
    [[nodiscard]] u32 block_size() const noexcept override { return block_size_; }
    /// Gives the number of whole blocks in the file.
    [[nodiscard]] u64 block_count() const noexcept override { return block_count_; }
    /// Reads the blocks from the file.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

private:
    /// Keeps the open file.
    FileSource(std::unique_ptr<std::ifstream> file, u32 block_size, u64 block_count) noexcept;

    std::unique_ptr<std::ifstream> file_;
    u32 block_size_;
    u64 block_count_;
};

/// A range of the blocks of another source, for example one session of a disc or one partition of a disk.
/// Block 0 of the range is block first of the parent. The parent must live longer than the range.
class RangeSource final : public BlockSource {
public:
    /// Makes the range. A range past the end of the parent is cut at the end of the parent.
    RangeSource(BlockSource& parent, u64 first, u64 count) noexcept;

    /// Gives the block size of the parent.
    [[nodiscard]] u32 block_size() const noexcept override { return parent_.block_size(); }
    /// Gives the number of blocks in the range.
    [[nodiscard]] u64 block_count() const noexcept override { return count_; }
    /// Reads the blocks from the parent.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

private:
    BlockSource& parent_;
    u64 first_;
    u64 count_;
};

}  // namespace dc::fs
