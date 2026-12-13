// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads a whole file into memory. A program uses it to keep a track that plays from a removable drive
/// in memory, so that the track continues to play when the drive is removed. Not for the audio thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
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

}  // namespace dc
