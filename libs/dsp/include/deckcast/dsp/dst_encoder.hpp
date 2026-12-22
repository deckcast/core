// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The DST encoder: the lossless coding of DSD for SACD and DSDIFF (MPEG-4 Audio, ISO/IEC 14496-3 subpart 10). It
/// makes frames that DstDecoder decodes to the same bits. Each frame is 1/75 s and has no link to other frames.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/dst.hpp>

#include <array>
#include <span>
#include <vector>

namespace dc::dsp {

/// The choices of a DstEncoder.
struct DstEncoderOptions {
    u32 order{64};      ///< The order of the prediction filter of each channel: 1 to 128.
    bool verify{true};  ///< Decode each coded frame and keep the plain frame when the bits are not the same.
};

/// The facts of the last frame that a DstEncoder encoded.
struct DstEncodeInfo {
    bool coded{false};          ///< True when the frame is DST-coded, false when it stores plain DSD.
    bool verify_failed{false};  ///< True when the check decode gave other bits, so the frame stores plain DSD.
    u32 header_bits{0};         ///< The bits before the arithmetic code of a coded frame.
    usize bytes{0};             ///< The bytes of the frame.
};

/// Encodes DSD frames as DST frames. A frame gets one prediction filter and one probability table for each channel,
/// made from the frame itself. When the coded frame is not smaller than the plain frame, the encoder stores the plain
/// DSD (a first byte of 0, then the bytes). It allocates its buffers once, in the constructor.
class DstEncoder {
public:
    /// Makes an encoder for 1 to 6 channels. frame_bytes is the bytes of one channel in a frame: 4704 for DSD64, 9408
    /// for DSD128, 18816 for DSD256. Other values give an encoder whose encode() fails with invalid_argument.
    explicit DstEncoder(u32 channels, u32 frame_bytes = kDstFrameBytesDsd64, DstEncoderOptions options = {});

    /// Gives the bytes of one plain frame: channels × frame_bytes.
    [[nodiscard]] usize input_bytes() const noexcept { return static_cast<usize>(channels_) * frame_bytes_; }

    /// Encodes one frame of input_bytes() bytes, byte-interleaved by channel with the earliest sample in the most
    /// significant bit (the DSDIFF and SACD layout). The result is at most input_bytes() + 1 bytes.
    [[nodiscard]] Result<std::vector<u8>> encode(std::span<const u8> frame);

    /// Gives the facts of the last frame.
    [[nodiscard]] const DstEncodeInfo& last_frame() const noexcept { return info_; }

private:
    /// Makes the filter of channel c from the autocorrelation of its bits.
    void make_filter(std::span<const u8> frame, u32 c);
    /// Predicts each bit of each channel, keeps the symbol and the table index of each bit, and makes the tables.
    void model(std::span<const u8> frame);
    /// Writes the header and the arithmetic code into out.
    void write_frame(std::vector<u8>& out);

    u32 channels_;
    u32 frame_bytes_;
    DstEncoderOptions options_;
    bool valid_;
    DstEncodeInfo info_;
    DstDecoder checker_;                                                ///< Decodes each frame for the check.
    std::vector<std::array<s32, DstDecoder::kMaxOrder>> coefficients_;  ///< The filter of each channel.
    std::vector<std::vector<u8>> tables_;                               ///< The table of each channel.
    std::vector<s16> lookup_;                                           ///< The lookup of each filter.
    std::vector<u8> symbols_;  ///< For each bit (time first, then channel): the index of the table entry (bits 0 to 5)
                               ///< and the coded symbol (bit 7).
    std::vector<u8> check_;    ///< The output of the check decode.
};

}  // namespace dc::dsp
