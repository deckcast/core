// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The DST decoder: Direct Stream Transfer, the lossless coding of DSD on SACD and in DSDIFF files
/// (MPEG-4 Audio, ISO/IEC 14496-3 subpart 10). Each frame is 1/75 s and has no link to other frames.
/// Written from a clean-room description of the format (see docs/modules/dsp.md).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <span>
#include <vector>

namespace dc::dsp {

/// The bytes of one channel in a DST frame at DSD64 (588 × 64 bits).
inline constexpr u32 kDstFrameBytesDsd64 = 4704;

/// The facts of the last frame that a DstDecoder decoded.
struct DstFrameInfo {
    bool coded{false};   ///< True for a DST-coded frame, false for a frame that stores plain DSD.
    u32 filters{0};      ///< The prediction filters of a coded frame.
    u32 tables{0};       ///< The probability tables of a coded frame.
    u32 header_bits{0};  ///< The bits before the arithmetic code of a coded frame.
};

/// Decodes DST frames to plain DSD. One decoder can decode the frames of one stream in any order,
/// because the frames are independent. It allocates its tables once, in the constructor.
class DstDecoder {
public:
    /// The largest number of channels.
    static constexpr u32 kMaxChannels = 6;
    /// The largest prediction order.
    static constexpr u32 kMaxOrder = 128;

    /// Makes a decoder for 1 to 6 channels. frame_bytes is the bytes of one channel in a frame:
    /// 4704 for DSD64, 9408 for DSD128, 18816 for DSD256. Other values give a decoder whose decode()
    /// fails with invalid_argument.
    explicit DstDecoder(u32 channels, u32 frame_bytes = kDstFrameBytesDsd64);

    /// Gives the bytes of one decoded frame: channels × frame_bytes.
    [[nodiscard]] usize output_bytes() const noexcept { return static_cast<usize>(channels_) * frame_bytes_; }

    /// Decodes one frame into out, which must have output_bytes() bytes. The output is byte-interleaved by
    /// channel with the earliest sample in the most significant bit (the DSDIFF and SACD layout). A frame that
    /// stores plain DSD is copied; a short one is filled with DSD silence (0x69). It fails with parse for a frame
    /// that breaks a rule of the format; out is then filled with 0x69.
    [[nodiscard]] Result<void> decode(std::span<const u8> frame, std::span<u8> out);

    /// Gives the facts of the last frame.
    [[nodiscard]] const DstFrameInfo& last_frame() const noexcept { return info_; }

private:
    /// Decodes a coded frame. The caller fills out with zeros first.
    [[nodiscard]] Result<void> decode_coded(std::span<const u8> frame, std::span<u8> out);

    u32 channels_;
    u32 frame_bytes_;
    bool valid_;
    DstFrameInfo info_;
    std::vector<std::array<s32, kMaxOrder>> coefficients_;  ///< The coefficients of each filter.
    std::vector<u32> orders_;                               ///< The order of each filter.
    std::vector<std::array<u8, 64>> tables_;                ///< The entries of each probability table.
    std::vector<u32> table_lengths_;                        ///< The length of each probability table.
    std::vector<s16> lookup_;  ///< For each filter, 16 tables of 256 partial sums (section 12.8).
};

}  // namespace dc::dsp
