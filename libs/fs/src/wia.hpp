// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The reader of WIA and RVZ files (GameCube and Wii discs), and the padding generator of RVZ. They follow the format
/// description docs/WiaAndRvz.md of the Dolphin project. No source code of Dolphin or wit was read.

#include "packed_internal.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <memory>
#include <span>

namespace dc::fs::detail {

/// Makes the padding bytes of GameCube and Wii discs: a lagged Fibonacci generator with 521 words and the lag 32.
class PaddingGenerator {
public:
    /// The bytes of a seed.
    static constexpr usize kSeedBytes = 68;

    /// Starts from a seed of 17 big-endian words.
    explicit PaddingGenerator(std::span<const u8, kSeedBytes> seed) noexcept;
    /// Skips bytes of the output.
    void skip(usize bytes) noexcept;
    /// Writes the next bytes.
    void fill(std::span<u8> out) noexcept;

private:
    static constexpr usize kWords = 521;
    static constexpr usize kLag = 32;
    /// Makes the next 521 words from the present words.
    void advance() noexcept;

    std::array<u32, kWords> words_{};
    usize at_{0};  ///< The next byte of the words.
};

/// Expands the RVZ packing: runs of stored bytes and runs of padding.
/// @param in The packed bytes.
/// @param offset The offset of the first output byte on the disc. The padding starts again at each 32 KiB.
/// @param out The output, which the runs must fill.
[[nodiscard]] Result<void> unpack_rvz(std::span<const u8> in, u64 offset, std::span<u8> out);

/// Opens a WIA or RVZ file. The file keeps the partitions of a Wii disc without their hashes and their encryption, and
/// it has the title key of each partition. The reader makes the hashes and the encryption again, so that the source has
/// the same bytes as the disc. This fails with unsupported in a build without OpenSSL.
[[nodiscard]] Result<std::unique_ptr<PackedByteSource>> open_wia(std::unique_ptr<RandomFile> file, PackedFormat format);

}  // namespace dc::fs::detail
