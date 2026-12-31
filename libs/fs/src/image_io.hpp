// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers of the readers and writers of compressed images and virtual disks: a file that reads at byte offsets, and
/// an output file that gets its name only when it is complete. The byte-order helpers of le_bytes.hpp come with this
/// file.

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include "le_bytes.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs::detail {

/// Reads a whole file. It fails with not_found when the file cannot be opened.
[[nodiscard]] Result<std::vector<u8>> read_file_bytes(const std::filesystem::path& file);

/// Tells if all bytes are zero.
[[nodiscard]] bool all_zero(std::span<const u8> bytes) noexcept;

/// A file that is read at byte offsets. One RandomFile must be used by one thread at a time.
class RandomFile {
public:
    /// Opens a file for reading. It fails with not_found when the file cannot be opened.
    [[nodiscard]] static Result<std::unique_ptr<RandomFile>> open(const std::filesystem::path& file);

    /// Gives the size of the file in bytes.
    [[nodiscard]] u64 size() const noexcept { return size_; }
    /// Gives the path of the file.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    /// Reads all of out from a byte offset. A read past the end of the file fails with io.
    Result<void> read(u64 offset, std::span<u8> out);
    /// Reads out from a byte offset, and fills the part after the end of the file with zeros.
    Result<void> read_padded(u64 offset, std::span<u8> out);

private:
    /// Keeps the open stream.
    RandomFile(std::filesystem::path path, std::ifstream stream, u64 size);

    std::filesystem::path path_;
    std::ifstream stream_;
    u64 size_{0};
};

/// An output file that is written under a temporary name (".part" after the name) and gets its name in commit().
/// When the object is destroyed before commit(), the temporary file is removed.
class OutputFile {
public:
    /// Makes the temporary file. It fails with io when the file cannot be made.
    [[nodiscard]] static Result<std::unique_ptr<OutputFile>> create(const std::filesystem::path& file);

    /// Removes the temporary file when commit() was not called.
    ~OutputFile();
    OutputFile(const OutputFile&) = delete;
    OutputFile& operator=(const OutputFile&) = delete;

    /// Writes bytes at the end of the file.
    Result<void> append(std::span<const u8> bytes);
    /// Writes bytes at a byte offset. The file gets larger when the offset is past its end.
    Result<void> write_at(u64 offset, std::span<const u8> bytes);
    /// Makes the file larger, with zeros, until it has size bytes. A smaller size does nothing.
    Result<void> extend(u64 size);
    /// Gives the bytes in the file.
    [[nodiscard]] u64 size() const noexcept { return size_; }
    /// Closes the file and gives it its name. It fails with io when the write or the rename fails.
    Result<void> commit();

private:
    /// Keeps the stream and the names.
    OutputFile(std::filesystem::path file, std::filesystem::path temp, std::fstream stream);

    std::filesystem::path file_;
    std::filesystem::path temp_;
    std::fstream stream_;
    u64 size_{0};
    bool done_{false};
};

/// Gives an error for a cancelled write.
[[nodiscard]] Error cancelled();

using dc::is_cancelled;

/// Calls the progress, when there is one, with done / total.
void report(const std::function<void(f64)>& progress, u64 done, u64 total);

/// Gives the text of a path for a message.
[[nodiscard]] std::string name_of(const std::filesystem::path& file);

}  // namespace dc::fs::detail
