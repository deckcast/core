// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_source.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <system_error>

namespace dc::fs {

namespace {

/// Gives the error for a range that is not in the source.
Error range_error(u64 first, u32 count, u64 total) {
    return {ErrorCode::invalid_argument, "Blocks " + std::to_string(first) + " to " + std::to_string(first + count) +
                                             " are not in a source of " + std::to_string(total) + " blocks."};
}

/// Tells if count blocks from first are in a source of total blocks, and out holds them.
bool in_range(u64 first, u32 count, u64 total, usize out_size, u32 block_size) noexcept {
    return first <= total && count <= total - first &&
           out_size >= static_cast<u64>(count) * static_cast<u64>(block_size);
}

}  // namespace

/// Reads the blocks that hold the bytes, one block at a time at the edges and in one read in the middle.
Result<void> BlockSource::read_bytes(u64 offset, std::span<u8> out) {
    const u32 size = block_size();
    if (size == 0) {
        return Error{ErrorCode::invalid_argument, "The source has a block size of 0."};
    }
    std::vector<u8> block(size);
    usize done = 0;
    while (done < out.size()) {
        const u64 at = offset + done;
        const u64 index = at / size;
        const auto skip = static_cast<usize>(at % size);
        const usize left = out.size() - done;
        if (skip == 0 && left >= size) {
            // Whole blocks go straight into the output.
            const auto whole = static_cast<u32>(std::min<u64>(left / size, 1024));
            if (auto ok = read(index, whole, out.subspan(done, static_cast<usize>(whole) * size)); !ok.ok()) {
                return ok;
            }
            done += static_cast<usize>(whole) * size;
            continue;
        }
        if (auto ok = read(index, 1, block); !ok.ok()) {
            return ok;
        }
        const usize n = std::min<usize>(left, size - skip);
        std::memcpy(out.data() + done, block.data() + skip, n);
        done += n;
    }
    return {};
}

/// Keeps the bytes and fills the last block with zeros.
MemorySource::MemorySource(std::vector<u8> bytes, u32 block_size)
    : bytes_(std::move(bytes)), block_size_(block_size == 0 ? 1 : block_size) {
    const usize tail = bytes_.size() % block_size_;
    if (tail != 0) {
        bytes_.resize(bytes_.size() + (block_size_ - tail), 0);
    }
}

/// Copies the blocks from the buffer.
Result<void> MemorySource::read(u64 first, u32 count, std::span<u8> out) {
    if (!in_range(first, count, block_count(), out.size(), block_size_)) {
        return range_error(first, count, block_count());
    }
    const usize n = static_cast<usize>(count) * block_size_;
    if (n != 0) {
        std::memcpy(out.data(), bytes_.data() + static_cast<usize>(first) * block_size_, n);
    }
    return {};
}

/// Opens the file and finds its size.
Result<std::unique_ptr<FileSource>> FileSource::open(const std::filesystem::path& file, u32 block_size) {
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
FileSource::FileSource(std::unique_ptr<std::ifstream> file, u32 block_size, u64 block_count) noexcept
    : file_(std::move(file)), block_size_(block_size), block_count_(block_count) {}

/// Closes the stream.
FileSource::~FileSource() = default;

/// Seeks to the first block and reads the blocks.
Result<void> FileSource::read(u64 first, u32 count, std::span<u8> out) {
    if (!in_range(first, count, block_count_, out.size(), block_size_)) {
        return range_error(first, count, block_count_);
    }
    const auto bytes = static_cast<std::streamsize>(static_cast<u64>(count) * block_size_);
    file_->clear();
    file_->seekg(static_cast<std::streamoff>(first * block_size_));
    file_->read(reinterpret_cast<char*>(out.data()), bytes);
    if (file_->gcount() != bytes) {
        return Error{ErrorCode::io, "The image file ended or failed at block " + std::to_string(first) + "."};
    }
    return {};
}

/// Cuts the range at the end of the parent.
RangeSource::RangeSource(BlockSource& parent, u64 first, u64 count) noexcept
    : parent_(parent),
      first_(std::min(first, parent.block_count())),
      count_(std::min(count, parent.block_count() - std::min(first, parent.block_count()))) {}

/// Moves the block numbers by the start of the range.
Result<void> RangeSource::read(u64 first, u32 count, std::span<u8> out) {
    if (!in_range(first, count, count_, out.size(), block_size())) {
        return range_error(first, count, count_);
    }
    return parent_.read(first_ + first, count, out);
}

}  // namespace dc::fs
