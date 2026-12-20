// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads a whole file into memory, and writes a whole file safely. A program uses read_file_bytes() to keep a track
/// that plays from a removable drive in memory, so that the track continues to play when the drive is removed. The
/// libraries use read_whole_file(), read_text_file() and write_file_atomic() for their project, settings and data
/// files: a library must not make its own copy of these functions. Not for the audio thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// The bytes of a file in memory. Many readers can share one copy.
using SharedBytes = std::shared_ptr<const std::vector<u8>>;

/// The settings of read_file_bytes().
struct ReadFileOptions {
    u64 max_bytes{u64{1} << 31};               ///< A larger file gives ErrorCode::unsupported. Default 2 GiB.
    usize chunk_bytes{usize{1} << 20};         ///< The size of one read. Default 1 MiB.
    const std::atomic<bool>* cancel{nullptr};  ///< When it becomes true, the read stops with ErrorCode::conflict.
    std::function<void(u64 done, u64 total)> progress;  ///< Called after each chunk, when set.
};

/// Reads all the bytes of a file. A missing file gives ErrorCode::not_found. A read that fails, or a
/// file that changes its size during the read, gives ErrorCode::io.
[[nodiscard]] Result<SharedBytes> read_file_bytes(const std::filesystem::path& file,
                                                  const ReadFileOptions& options = {});

/// Reads all the bytes of a file with one read. A missing file gives ErrorCode::not_found, and a file that cannot be
/// opened or read gives ErrorCode::io.
[[nodiscard]] Result<std::vector<u8>> read_whole_file(const std::filesystem::path& file);

/// Reads all the bytes of a file as text, with one read. The errors are those of read_whole_file().
[[nodiscard]] Result<std::string> read_text_file(const std::filesystem::path& file);

/// Writes bytes to a file through a temporary file (the name of the file with ".tmp" added) and a rename, so that a
/// failed write does not destroy the old file. With create_folders, the folder of the file is made first when it does
/// not exist. A failure gives ErrorCode::io and removes the temporary file.
[[nodiscard]] Result<void> write_file_atomic(const std::filesystem::path& file, std::span<const u8> bytes,
                                             bool create_folders = false);

/// Writes text to a file through a temporary file and a rename, as the form with bytes.
[[nodiscard]] Result<void> write_file_atomic(const std::filesystem::path& file, std::string_view text,
                                             bool create_folders = false);

}  // namespace dc
