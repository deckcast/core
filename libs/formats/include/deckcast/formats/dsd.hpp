// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read and write DSD audio (Direct Stream Digital, the 1-bit audio of SACD) in DSF and DSDIFF files.
///
/// DsdAudio keeps each channel as bytes with the first sample in the high bit (bit 7), as DSDIFF
/// does. The DSF functions change the bit order. DSDIFF files with DST compression give their DST
/// frames, without a decode. See docs/specs/dsd.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace dc::formats {

/// The DSD64 sample rate: 64 times 44.1 kHz.
inline constexpr u32 kDsd64Rate = 2'822'400;

/// The byte of DSD silence: the pattern 01101001, which has a mean of zero.
inline constexpr u8 kDsdSilence = 0x69;

/// DSD audio in memory: one byte vector for each channel.
struct DsdAudio {
    u32 sample_rate{kDsd64Rate};            ///< The rate in samples each second, for example 2822400 for DSD64.
    u64 samples{0};                         ///< The number of 1-bit samples in each channel.
    std::vector<std::vector<u8>> channels;  ///< The bytes of each channel, (samples + 7) / 8 each. Bit 7 is first.
    std::vector<std::string> channel_ids;   ///< The DSDIFF channel IDs, for example "SLFT". Empty for DSF.

    /// Gives the number of channels.
    [[nodiscard]] usize channel_count() const noexcept { return channels.size(); }
};

/// The compression of a DSD file.
enum class DsdCompression {
    none,  ///< Plain DSD.
    dst,   ///< DST, the lossless compression of SACD.
};

/// The facts of a DSD file, from its header.
struct DsdInfo {
    bool dsdiff{false};                                ///< True for DSDIFF, false for DSF.
    DsdCompression compression{DsdCompression::none};  ///< The compression.
    u32 sample_rate{0};                                ///< The rate in samples each second.
    u32 channels{0};                                   ///< The number of channels.
    u64 samples{0};                                    ///< The number of samples in each channel. 0 when DST hides it.
    u32 dsf_channel_type{0};               ///< The DSF channel type: 1 mono, 2 stereo, 6 five channels, 7 5.1.
    bool dsf_msb_first{false};             ///< True when a DSF file puts the first sample in bit 7.
    std::vector<std::string> channel_ids;  ///< The DSDIFF channel IDs.
    u64 data_offset{0};                    ///< The offset of the audio data in the file.
    u64 data_bytes{0};                     ///< The size of the audio data.
    u64 metadata_offset{0};                ///< The offset of the DSF ID3v2 tag, or 0.
    u32 dst_frames{0};                     ///< The number of DST frames, from the DSDIFF FRTE chunk.
};

/// Reads the header of a DSF or DSDIFF file that is in memory, or the start of one. The bytes must
/// hold the header up to the audio data.
[[nodiscard]] Result<DsdInfo> probe_dsd(std::span<const std::byte> bytes);

/// Decodes a DSF file that is in memory.
[[nodiscard]] Result<DsdAudio> decode_dsf(std::span<const std::byte> bytes);

/// Encodes DSD audio as a DSF file in memory, without a tag. 1 to 6 channels.
[[nodiscard]] Result<std::vector<std::byte>> encode_dsf(const DsdAudio& audio);

/// Decodes a DSDIFF file with plain DSD that is in memory. A DST file gives ErrorCode::unsupported:
/// use read_dst_frames.
[[nodiscard]] Result<DsdAudio> decode_dsdiff(std::span<const std::byte> bytes);

/// Encodes DSD audio as a DSDIFF file in memory with plain DSD. The channel IDs come from
/// audio.channel_ids, or from the standard IDs for the channel count.
[[nodiscard]] Result<std::vector<std::byte>> encode_dsdiff(const DsdAudio& audio);

/// Gives the DST frames of a DSDIFF file with DST compression, in order, without a decode.
[[nodiscard]] Result<std::vector<std::vector<std::byte>>> read_dst_frames(std::span<const std::byte> bytes);

/// Reads and decodes a DSF or DSDIFF file. The format comes from the first four bytes.
[[nodiscard]] Result<DsdAudio> read_dsd(const std::filesystem::path& file);

/// Encodes and writes a DSF file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_dsf(const std::filesystem::path& file, const DsdAudio& audio);

/// Encodes and writes a DSDIFF file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_dsdiff(const std::filesystem::path& file, const DsdAudio& audio);

/// Gives the DSF channel type for a channel count: 1 mono, 2 stereo, 3 three channels, 4 quad, 5 four channels,
/// 6 five channels. Gives 0 for other counts. A 5.1 file (type 7) also has 6 channels.
[[nodiscard]] u32 dsf_channel_type(usize channels) noexcept;

/// Reverses the order of the bits of a byte: DSF puts the first sample in bit 0, DSDIFF in bit 7.
[[nodiscard]] constexpr u8 reverse_bits(u8 b) noexcept {
    b = static_cast<u8>(((b & 0xF0U) >> 4U) | ((b & 0x0FU) << 4U));
    b = static_cast<u8>(((b & 0xCCU) >> 2U) | ((b & 0x33U) << 2U));
    return static_cast<u8>(((b & 0xAAU) >> 1U) | ((b & 0x55U) << 1U));
}

}  // namespace dc::formats
