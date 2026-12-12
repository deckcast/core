// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read and write AIFF and AIFF-C files with uncompressed audio.
///
/// Reading accepts AIFF (big-endian integers of 1 to 32 bits) and AIFF-C with the compression types
/// NONE, twos, sowt, fl32 and fl64. Other compression types give ErrorCode::unsupported.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace dc::formats {

/// Decodes an AIFF or AIFF-C file that is in memory.
[[nodiscard]] Result<PcmAudio> decode_aiff(std::span<const std::byte> bytes);

/// Encodes audio as an AIFF file in memory. int8, int16, int24 and int32 give AIFF.
/// float32 gives AIFF-C with the compression type fl32.
[[nodiscard]] Result<std::vector<std::byte>> encode_aiff(const PcmAudio& audio, SampleFormat format);

/// Reads and decodes an AIFF or AIFF-C file.
[[nodiscard]] Result<PcmAudio> read_aiff(const std::filesystem::path& file);

/// Encodes and writes an AIFF or AIFF-C file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_aiff(const std::filesystem::path& file, const PcmAudio& audio, SampleFormat format);

/// Converts the 80-bit IEEE extended value (10 bytes, big-endian) that AIFF uses for the sample rate.
[[nodiscard]] f64 extended_to_double(std::span<const std::byte, 10> bytes) noexcept;

/// Converts a value to the 80-bit IEEE extended format (10 bytes, big-endian).
[[nodiscard]] std::array<std::byte, 10> double_to_extended(f64 value) noexcept;

}  // namespace dc::formats
