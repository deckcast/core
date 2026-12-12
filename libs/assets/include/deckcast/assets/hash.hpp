// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The content hash of asset files: BLAKE3 with a 256-bit result, written "blake3:<64 hex digits>".
/// See section 8.1 of docs/specs/asset-storage.md.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace dc::assets {

/// The prefix of a BLAKE3 content hash, with the separator.
inline constexpr std::string_view blake3_prefix = "blake3:";

/// The length of a BLAKE3 content hash as text: the prefix and 64 hex digits.
inline constexpr usize blake3_text_size = 71;

/// Computes a BLAKE3 hash of data that comes in parts. For one thread at a time.
class Blake3 {
public:
    /// Starts an empty hash.
    Blake3();

    /// Releases the state.
    ~Blake3();

    Blake3(const Blake3&) = delete;
    Blake3& operator=(const Blake3&) = delete;

    /// Moves the state to a new object. The old object then ignores data until reset().
    Blake3(Blake3&& other) noexcept;

    /// Moves the state from a different object. The other object then ignores data until reset().
    Blake3& operator=(Blake3&& other) noexcept;

    /// Adds data to the hash.
    void update(std::span<const std::byte> data) noexcept;

    /// Adds text to the hash, as its bytes.
    void update(std::string_view text) noexcept;

    /// Gives the 32-byte result. More data can come after it: the result is then of all the data.
    [[nodiscard]] std::array<u8, 32> digest() const noexcept;

    /// Gives the result as text: "blake3:" and 64 lower-case hex digits.
    [[nodiscard]] std::string text() const;

    /// Starts again with no data.
    void reset() noexcept;

private:
    /// The state of the BLAKE3 library. Internal to the class.
    struct State;

    std::unique_ptr<State> state_;
};

/// The settings of hash_file().
struct HashOptions {
    usize buffer_bytes{1U << 20U};             ///< The size of one read. The default is 1 MiB.
    const std::atomic<bool>* cancel{nullptr};  ///< When it becomes true, the hash stops with ErrorCode::conflict.
};

/// Reads a file and gives its content hash as text. A file that cannot be read gives ErrorCode::io,
/// and a file that does not exist gives ErrorCode::not_found.
[[nodiscard]] Result<std::string> hash_file(const std::filesystem::path& file, const HashOptions& options = {});

/// Tells if the text is a BLAKE3 content hash: the prefix and 64 lower-case hex digits.
[[nodiscard]] bool is_blake3_text(std::string_view text) noexcept;

}  // namespace dc::assets
