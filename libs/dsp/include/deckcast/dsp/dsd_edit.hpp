// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// DSD editing on SACD frames. A region of DSD audio goes to DXD (PCM at 8 times the base rate: 352.8 or 384 kHz),
/// a processor changes it, and the modulator makes DSD again. The DSD bits before the region do not change, and the
/// bits after it change only in the two frames of the join. See docs/specs/hi-res-mastering.md, section 3.1.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/fade.hpp>

#include <functional>
#include <span>
#include <vector>

namespace dc::dsp {

/// The number of SACD frames in one second.
inline constexpr u32 kDsdFramesPerSecond = 75;

/// A range of SACD frames (1/75 s each), from the start of the audio.
struct DsdFrameRange {
    u64 first{0};  ///< The first frame.
    u64 count{0};  ///< The number of frames.
};

/// Gives the bytes of one channel in one SACD frame: 4704 for DSD64.
[[nodiscard]] constexpr u64 dsd_frame_bytes(u32 dsd_rate) noexcept {
    return dsd_rate / kDsdFramesPerSecond / 8;
}

/// Changes a block of DXD audio in place. block is interleaved, with channels samples in each frame. offset is the
/// place of the first frame of the block from the start of the region, in DXD samples. rate is the DXD rate.
using DxdProcessor = std::function<void(std::span<f32> block, usize channels, u64 offset, u32 rate)>;

/// What a DSD edit did.
struct DsdEditResult {
    u64 bytes_changed{0};     ///< The bytes of each channel in the range, which the edit wrote.
    u64 join_bits{0};         ///< The changed bits outside the range, in all channels.
    u64 modulator_resets{0};  ///< The times that the modulator was unstable. It is 0 for normal audio.
    f64 join_error{0.0};      ///< The largest difference below 20 kHz that a join adds (1.0 is full scale).
};

/// Converts a range of frames to DXD, gives it to the processor in blocks, and modulates it to DSD again. channels
/// holds the DSD bytes of each channel (first sample in bit 7), all of the same size. The processor sees each DXD
/// sample of the range once, in order.
///
/// The decoder and the modulator also run over two frames before and after the range, where the new bits carry the
/// old audio. Near the ends of the range the DXD keeps its full band, so the new bits stay near the old bits. Further
/// inside, a 50 kHz low-pass removes the ultrasonic noise of the old bits, which can otherwise push the modulator into
/// its clip limit.
///
/// The joins to the old bits add an error below 20 kHz of less than about 3e-5 of full scale (below the step of
/// 16-bit audio), which the result gives. Audio with peaks near SACD 0 dB at the ends of the range can give a larger
/// error, because the full-band DXD there reaches the clip limit of the modulator:
/// - Before the range, the old bits stay up to the range. A very small DC offset in the first settle frame, whose
///   bits the edit does not keep, sets the modulator state at the join. Small impulses at the first DXD frames of
///   the range then cancel the rest of the error. Their sizes are the least-squares solution for the measured effect
///   of each impulse. When they do not converge, the edit tries other offsets near the best one, and then a join
///   in the second frame before the range, as after the range.
/// - After the range, the new bits continue into the second frame after it, up to the bit that gives the least
///   error. Most of that error comes from the difference of the running sums of the two streams, so a very small DC
///   offset in the first frame after the range moves it, and a search finds the best offset. This offset stays in the
///   new bits: less than 0.0001 of full scale for about 8 ms.
///
/// Near the start or the end of the audio, where there is no space for a join, the new bits go to the start or the
/// end. The time is about 0.3 s for each join of a stereo DSD64 edit.
[[nodiscard]] Result<DsdEditResult> process_dsd_region(std::span<std::vector<u8>> channels, u32 dsd_rate,
                                                       DsdFrameRange range, const DxdProcessor& processor,
                                                       PcmToDsdOptions options = {});

/// Changes the level of a range of frames by gain_db.
[[nodiscard]] Result<DsdEditResult> apply_dsd_gain(std::span<std::vector<u8>> channels, u32 dsd_rate,
                                                   DsdFrameRange range, f32 gain_db);

/// Fades a range of frames in (from silence to full level) or out (from full level to silence) with a curve.
[[nodiscard]] Result<DsdEditResult> apply_dsd_fade(std::span<std::vector<u8>> channels, u32 dsd_rate,
                                                   DsdFrameRange range, FadeCurve curve, bool fade_in);

}  // namespace dc::dsp
