// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_source.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <system_error>

namespace dc::fs {

namespace {

/// Gives the error for a range that is not in the source.
Error range_error(std::uint64_t first, std::uint32_t count, std::uint64_t total) {
    return {ErrorCode::invalid_argument, "Blocks " + std::to_string(first) + " to " + std::to_string(first + count) +
                                             " are not in a source of " + std::to_string(total) + " blocks."};
}

/// Tells if count blocks from first are in a source of total blocks, and out holds them.
bool in_range(std::uint64_t first, std::uint32_t count, std::uint64_t total, std::size_t out_size,
              std::uint32_t block_size) noexcept {
    return first <= total && count <= total - first &&
           out_size >= static_cast<std::uint64_t>(count) * static_cast<std::uint64_t>(block_size);
}

}  // namespace

/// Reads the blocks that hold the bytes, one block at a time at the edges and in one read in the middle.
Result<void> BlockSource::read_bytes(std::uint64_t offset, std::span<std::uint8_t> out) {
    const std::uint32_t size = block_size();
    if (size == 0) {
        return Error{ErrorCode::invalid_argument, "The source has a block size of 0."};
    }
    std::vector<std::uint8_t> block(size);
    std::size_t done = 0;
    while (done < out.size()) {
        const std::uint64_t at = offset + done;
        const std::uint64_t index = at / size;
        const auto skip = static_cast<std::size_t>(at % size);
        const std::size_t left = out.size() - done;
        if (skip == 0 && left >= size) {
            // Whole blocks go straight into the output.
            const auto whole = static_cast<std::uint32_t>(std::min<std::uint64_t>(left / size, 1024));
            if (auto ok = read(index, whole, out.subspan(done, static_cast<std::size_t>(whole) * size)); !ok.ok()) {
                return ok;
            }
            done += static_cast<std::size_t>(whole) * size;
            continue;
        }
        if (auto ok = read(index, 1, block); !ok.ok()) {
            return ok;
        }
        const std::size_t n = std::min<std::size_t>(left, size - skip);
        std::memcpy(out.data() + done, block.data() + skip, n);
        done += n;
    }
    return {};
}

/// Keeps the bytes and fills the last block with zeros.
MemorySource::MemorySource(std::vector<std::uint8_t> bytes, std::uint32_t block_size)
    : bytes_(std::move(bytes)), block_size_(block_size == 0 ? 1 : block_size) {
    const std::size_t tail = bytes_.size() % block_size_;
    if (tail != 0) {
        bytes_.resize(bytes_.size() + (block_size_ - tail), 0);
    }
}

/// Copies the blocks from the buffer.
Result<void> MemorySource::read(std::uint64_t first, std::uint32_t count, std::span<std::uint8_t> out) {
    if (!in_range(first, count, block_count(), out.size(), block_size_)) {
        return range_error(first, count, block_count());
    }
    const std::size_t n = static_cast<std::size_t>(count) * block_size_;
    if (n != 0) {
        std::memcpy(out.data(), bytes_.data() + static_cast<std::size_t>(first) * block_size_, n);
    }
    return {};
}

/// Opens the file and finds its size.
Result<std::unique_ptr<FileSource>> FileSource::open(const std::filesystem::path& file, std::uint32_t block_size) {
    if (block_size == 0) {
        return Error{ErrorCode::invalid_argument, "The block size must not be 0."};
    }
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(file, ec);
    if (ec) {
        return Error{ErrorCode::not_found, "Cannot read the size of the image file: " + ec.message()};
    }
    auto stream = std::make_unique<std::ifstream>(file, std::ios::binary);
    if (!*stream) {
        return Error{ErrorCode::io, "Cannot open the image file."};
    }
    return std::unique_ptr<FileSource>(new FileSource(std::move(stream), block_size, bytes / block_size));
}

/// Keeps the stream.
FileSource::FileSource(std::unique_ptr<std::ifstream> file, std::uint32_t block_size,
                       std::uint64_t block_count) noexcept
    : file_(std::move(file)), block_size_(block_size), block_count_(block_count) {}

/// Closes the stream.
FileSource::~FileSource() = default;

/// Seeks to the first block and reads the blocks.
Result<void> FileSource::read(std::uint64_t first, std::uint32_t count, std::span<std::uint8_t> out) {
    if (!in_range(first, count, block_count_, out.size(), block_size_)) {
        return range_error(first, count, block_count_);
    }
    const auto bytes = static_cast<std::streamsize>(static_cast<std::uint64_t>(count) * block_size_);
    file_->clear();
    file_->seekg(static_cast<std::streamoff>(first * block_size_));
    file_->read(reinterpret_cast<char*>(out.data()), bytes);
    if (file_->gcount() != bytes) {
        return Error{ErrorCode::io, "The image file ended or failed at block " + std::to_string(first) + "."};
    }
    return {};
}

/// Cuts the range at the end of the parent.
RangeSource::RangeSource(BlockSource& parent, std::uint64_t first, std::uint64_t count) noexcept
    : parent_(parent),
      first_(std::min(first, parent.block_count())),
      count_(std::min(count, parent.block_count() - std::min(first, parent.block_count()))) {}

/// Moves the block numbers by the start of the range.
Result<void> RangeSource::read(std::uint64_t first, std::uint32_t count, std::span<std::uint8_t> out) {
    if (!in_range(first, count, count_, out.size(), block_size())) {
        return range_error(first, count, count_);
    }
    return parent_.read(first_ + first, count, out);
}

}  // namespace dc::fs
