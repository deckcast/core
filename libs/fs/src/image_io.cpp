// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "image_io.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cstring>
#include <vector>

namespace dc::fs::detail {

/// Reads the file through one buffer of its size.
Result<std::vector<u8>> read_file_bytes(const std::filesystem::path& file) {
    auto in = RandomFile::open(file);
    if (!in.ok()) {
        return in.error();
    }
    std::vector<u8> bytes(static_cast<usize>(in.value()->size()));
    if (auto r = in.value()->read(0, bytes); !r.ok()) {
        return r.error();
    }
    return bytes;
}

/// Compares the bytes with zero, eight at a time where it can.
bool all_zero(std::span<const u8> bytes) noexcept {
    usize i = 0;
    for (; i + 8 <= bytes.size(); i += 8) {
        u64 word = 0;
        std::memcpy(&word, bytes.data() + i, 8);
        if (word != 0) {
            return false;
        }
    }
    for (; i < bytes.size(); ++i) {
        if (bytes[i] != 0) {
            return false;
        }
    }
    return true;
}

/// Keeps the open stream.
RandomFile::RandomFile(std::filesystem::path path, std::ifstream stream, u64 size)
    : path_(std::move(path)), stream_(std::move(stream)), size_(size) {}

/// Opens the stream and finds the size.
Result<std::unique_ptr<RandomFile>> RandomFile::open(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        return fail(ErrorCode::not_found, "Cannot open " + name_of(file));
    }
    stream.seekg(0, std::ios::end);
    const auto end = stream.tellg();
    if (end < 0) {
        return fail(ErrorCode::io, "Cannot read " + name_of(file));
    }
    stream.seekg(0);
    return std::unique_ptr<RandomFile>(new RandomFile(file, std::move(stream), static_cast<u64>(end)));
}

/// Seeks and reads; a short read is an error.
Result<void> RandomFile::read(u64 offset, std::span<u8> out) {
    if (out.empty()) {
        return {};
    }
    if (offset > size_ || out.size() > size_ - offset) {
        return fail(ErrorCode::io,
                    "Cannot read " + name_of(path_) + " at byte " + std::to_string(offset) + ": the file ends before");
    }
    stream_.clear();
    stream_.seekg(static_cast<std::streamoff>(offset));
    stream_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (static_cast<usize>(stream_.gcount()) != out.size()) {
        return fail(ErrorCode::io, "Cannot read " + name_of(path_) + " at byte " + std::to_string(offset));
    }
    return {};
}

/// Reads the part in the file and puts zeros after it.
Result<void> RandomFile::read_padded(u64 offset, std::span<u8> out) {
    const u64 have = offset >= size_ ? 0 : std::min<u64>(out.size(), size_ - offset);
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(have), out.end(), u8{0});
    return read(offset, out.first(static_cast<usize>(have)));
}

/// Keeps the stream and the names.
OutputFile::OutputFile(std::filesystem::path file, std::filesystem::path temp, std::fstream stream)
    : file_(std::move(file)), temp_(std::move(temp)), stream_(std::move(stream)) {}

/// Makes an empty temporary file next to the output.
Result<std::unique_ptr<OutputFile>> OutputFile::create(const std::filesystem::path& file) {
    auto temp = file;
    temp += ".part";
    std::fstream stream(temp, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!stream) {
        return fail(ErrorCode::io, "Cannot write " + name_of(file));
    }
    return std::unique_ptr<OutputFile>(new OutputFile(file, std::move(temp), std::move(stream)));
}

/// Removes the temporary file of an output that is not complete.
OutputFile::~OutputFile() {
    if (!done_) {
        stream_.close();
        std::error_code ignored;
        std::filesystem::remove(temp_, ignored);
    }
}

/// Seeks to the end and writes.
Result<void> OutputFile::append(std::span<const u8> bytes) {
    return write_at(size_, bytes);
}

/// Fills a gap with zeros, then writes at the offset.
Result<void> OutputFile::write_at(u64 offset, std::span<const u8> bytes) {
    if (offset > size_) {
        if (auto r = extend(offset); !r.ok()) {
            return r;
        }
    }
    stream_.seekp(static_cast<std::streamoff>(offset));
    stream_.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!stream_) {
        return fail(ErrorCode::io, "Cannot write " + name_of(file_));
    }
    size_ = std::max(size_, offset + bytes.size());
    return {};
}

/// Writes zeros in parts of 1 MiB.
Result<void> OutputFile::extend(u64 size) {
    static const std::vector<u8> kZeros(usize{1} << 20U);
    stream_.seekp(static_cast<std::streamoff>(size_));
    while (size_ < size) {
        const u64 n = std::min<u64>(kZeros.size(), size - size_);
        stream_.write(reinterpret_cast<const char*>(kZeros.data()), static_cast<std::streamsize>(n));
        if (!stream_) {
            return fail(ErrorCode::io, "Cannot write " + name_of(file_));
        }
        size_ += n;
    }
    return {};
}

/// Flushes, closes and renames.
Result<void> OutputFile::commit() {
    stream_.flush();
    const bool good = static_cast<bool>(stream_);
    stream_.close();
    if (!good) {
        return fail(ErrorCode::io, "Cannot write " + name_of(file_));
    }
    std::error_code error;
    std::filesystem::rename(temp_, file_, error);
    if (error) {
        return fail(ErrorCode::io, "Cannot rename " + name_of(temp_) + ": " + error.message());
    }
    done_ = true;
    return {};
}

/// The error of a write that the caller stopped.
Error cancelled() {
    return fail(ErrorCode::conflict, "The write was cancelled");
}

/// Gives the fraction to the progress callback.
void report(const std::function<void(f64)>& progress, u64 done, u64 total) {
    if (progress) {
        progress(total == 0 ? 1.0 : static_cast<f64>(done) / static_cast<f64>(total));
    }
}

/// The UTF-8 text of the path.
std::string name_of(const std::filesystem::path& file) {
    return path_to_utf8(file);
}

}  // namespace dc::fs::detail
