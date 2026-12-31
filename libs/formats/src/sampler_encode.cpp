// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "sampler_encode.hpp"

namespace dc::formats::detail {

/// The longest sample that the writers take: the sizes in the headers have 32 bits.
constexpr usize kMaxFrames = usize{1} << 28U;

/// Checks one fact after the other.
Result<void> check_sampler_audio(const PcmAudio& audio, const SampleInfo& info) {
    if (audio.channels != 1) {
        return fail(ErrorCode::invalid_argument, "A sampler sample must be mono");
    }
    if (audio.frames() == 0 || audio.sample_rate == 0) {
        return fail(ErrorCode::invalid_argument, "The sample has no audio");
    }
    if (audio.frames() > kMaxFrames) {
        return fail(ErrorCode::invalid_argument, "The sample is too long for a sampler");
    }
    if (info.root_key > 127) {
        return fail(ErrorCode::invalid_argument, "The root key is not a MIDI key");
    }
    if (info.loop && (info.loop_start > info.loop_end || info.loop_end >= audio.frames())) {
        return fail(ErrorCode::invalid_argument, "The loop is outside the sample");
    }
    return {};
}

}  // namespace dc::formats::detail
