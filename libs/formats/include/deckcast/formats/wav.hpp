// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read and write RIFF WAVE files with uncompressed audio.
///
/// Reading accepts PCM (8, 16, 24 and 32 bits), IEEE float (32 and 64 bits) and
/// WAVE_FORMAT_EXTENSIBLE with a PCM or float sub-format. RF64 and BW64 (files over 4 GiB)
/// and compressed formats give ErrorCode::unsupported.

#include <deckcast/base/result.hpp>
#include <deckcast/formats/pcm.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace dc::formats {

/// Decodes a WAV file that is in memory.
[[nodiscard]] Result<PcmAudio> decode_wav(std::span<const std::byte> bytes);

/// Encodes audio as a WAV file in memory, with the given sample format.
/// It uses WAVE_FORMAT_EXTENSIBLE when there are more than 2 channels or more than 16 bits, as Microsoft
/// recommends. uint8, int16, int24, int32 and float32 are permitted.
[[nodiscard]] Result<std::vector<std::byte>> encode_wav(const PcmAudio& audio, SampleFormat format);

/// Reads and decodes a WAV file.
[[nodiscard]] Result<PcmAudio> read_wav(const std::filesystem::path& file);

/// Encodes and writes a WAV file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_wav(const std::filesystem::path& file, const PcmAudio& audio, SampleFormat format);

}  // namespace dc::formats
