// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_sink.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>

namespace dc::fs {

namespace {

/// Tells if data holds whole blocks.
bool whole_blocks(std::span<const u8> data, u32 block_size) noexcept {
    return block_size != 0 && data.size() % block_size == 0;
}

}  // namespace

/// Makes the buffer large enough and copies the blocks into it.
Result<void> MemorySink::write(u64 first, std::span<const u8> data) {
    if (!whole_blocks(data, block_size_)) {
        return Error{ErrorCode::invalid_argument, "The data is not a whole number of blocks."};
    }
    const u64 start = first * block_size_;
    const u64 end = start + data.size();
    if (end > bytes_.max_size()) {
        return Error{ErrorCode::invalid_argument, "The image is too large for memory."};
    }
    if (bytes_.size() < end) {
        bytes_.resize(static_cast<usize>(end), 0);
    }
    if (!data.empty()) {
        std::memcpy(bytes_.data() + start, data.data(), data.size());
    }
    return {};
}

/// Keeps the open file.
FileSink::FileSink(std::unique_ptr<std::ofstream> file, u32 block_size) noexcept
    : file_(std::move(file)), block_size_(block_size) {}

/// Closes the file.
FileSink::~FileSink() = default;

/// Opens the file for binary writing, and replaces a file that is there.
Result<std::unique_ptr<FileSink>> FileSink::create(const std::filesystem::path& file, u32 block_size) {
    if (block_size == 0) {
        return Error{ErrorCode::invalid_argument, "The block size is 0."};
    }
    auto stream = std::make_unique<std::ofstream>(file, std::ios::binary | std::ios::trunc);
    if (!*stream) {
        return Error{ErrorCode::io, "Cannot write " + file.string() + "."};
    }
    return std::unique_ptr<FileSink>(new FileSink(std::move(stream), block_size));
}

/// Moves to the block and writes the data.
Result<void> FileSink::write(u64 first, std::span<const u8> data) {
    if (!whole_blocks(data, block_size_)) {
        return Error{ErrorCode::invalid_argument, "The data is not a whole number of blocks."};
    }
    file_->seekp(static_cast<std::streamoff>(first * block_size_));
    file_->write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!*file_) {
        return Error{ErrorCode::io, "A write to the image file failed."};
    }
    return {};
}

}  // namespace dc::fs
