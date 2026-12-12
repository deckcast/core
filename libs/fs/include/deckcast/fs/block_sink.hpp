// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Targets of fixed-size blocks: an image file or a buffer in memory. The builders of dc_fs write
/// all data through this interface, so that one builder writes an ISO file, a disc through dc_cd,
/// or a USB drive.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <iosfwd>
#include <memory>
#include <span>
#include <vector>

namespace dc::fs {

/// A target of blocks of one size. One sink must be used by one thread at a time.
class BlockSink {
public:
    /// Closes the sink.
    virtual ~BlockSink() = default;

    /// Gives the size of one block in bytes.
    [[nodiscard]] virtual u32 block_size() const noexcept = 0;

    /// Writes whole blocks from block first. data.size() must be a multiple of block_size().
    virtual Result<void> write(u64 first, std::span<const u8> data) = 0;
};

/// A sink that keeps all blocks in memory. The tests and small images use it.
class MemorySink final : public BlockSink {
public:
    /// Makes an empty sink.
    explicit MemorySink(u32 block_size) noexcept : block_size_(block_size) {}

    /// Gives the size of one block.
    [[nodiscard]] u32 block_size() const noexcept override { return block_size_; }
    /// Copies the blocks, and makes the buffer larger when a block is past its end.
    Result<void> write(u64 first, std::span<const u8> data) override;

    /// Gives the bytes that the sink holds.
    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return bytes_; }
    /// Moves the bytes out of the sink.
    [[nodiscard]] std::vector<u8> take() noexcept { return std::move(bytes_); }

private:
    std::vector<u8> bytes_;
    u32 block_size_;
};

/// A sink that writes an image file, such as an ISO file.
class FileSink final : public BlockSink {
public:
    /// Makes or replaces a file for writing.
    [[nodiscard]] static Result<std::unique_ptr<FileSink>> create(const std::filesystem::path& file, u32 block_size);

    /// Closes the file.
    ~FileSink() override;
    FileSink(const FileSink&) = delete;
    FileSink& operator=(const FileSink&) = delete;

    /// Gives the size of one block.
    [[nodiscard]] u32 block_size() const noexcept override { return block_size_; }
    /// Writes the blocks into the file.
    Result<void> write(u64 first, std::span<const u8> data) override;

private:
    /// Keeps the open file.
    FileSink(std::unique_ptr<std::ofstream> file, u32 block_size) noexcept;

    std::unique_ptr<std::ofstream> file_;
    u32 block_size_;
};

}  // namespace dc::fs
