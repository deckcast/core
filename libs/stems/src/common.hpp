// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Functions that the Demucs and the MDX-Net separators share: input checks and conversion
/// between interleaved and planar audio.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/stems/stems.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace dc::stems::detail {

/// Checks the input of Separator::separate and gives its frame count.
inline Result<usize> check_input(std::span<const f32> interleaved, u16 channels, u32 sample_rate) {
    if (sample_rate != model_sample_rate) {
        return fail(ErrorCode::invalid_argument, "Stem separation needs audio at 44100 Hz, not " +
                                                     std::to_string(sample_rate) + " Hz. Resample the audio first");
    }
    if (channels != 1 && channels != 2) {
        return fail(ErrorCode::invalid_argument,
                    "Stem separation needs 1 or 2 channels, not " + std::to_string(channels));
    }
    return interleaved.size() / channels;
}

/// Converts interleaved audio with 1 or 2 channels into planar stereo (2 × frames values).
inline std::vector<f32> to_planar_stereo(std::span<const f32> interleaved, u16 channels, usize frames) {
    std::vector<f32> planar(2 * frames);
    for (usize f = 0; f < frames; ++f) {
        const f32 left = interleaved[f * channels];
        planar[f] = left;
        planar[frames + f] = channels == 2 ? interleaved[f * channels + 1] : left;
    }
    return planar;
}

/// Converts planar stereo (2 × frames values) into interleaved stereo.
inline std::vector<f32> to_interleaved(std::span<const f32> planar, usize frames) {
    std::vector<f32> interleaved(2 * frames);
    for (usize f = 0; f < frames; ++f) {
        interleaved[2 * f] = planar[f];
        interleaved[2 * f + 1] = planar[frames + f];
    }
    return interleaved;
}

/// Tells if a stem is wanted. An empty list wants all stems.
inline bool is_wanted(std::span<const Stem> wanted, Stem stem) noexcept {
    return wanted.empty() || std::find(wanted.begin(), wanted.end(), stem) != wanted.end();
}

/// Gives the error of a cancelled separation.
inline Error cancelled() {
    return fail(ErrorCode::conflict, "The stem separation was cancelled");
}

}  // namespace dc::stems::detail
