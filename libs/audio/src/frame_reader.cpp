// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/frame_reader.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <utility>

namespace dc::audio {

/// Takes the audio.
PcmReader::PcmReader(formats::PcmAudio audio) noexcept : audio_(std::move(audio)) {}

/// Gives the sample rate of the audio.
u32 PcmReader::sample_rate() const noexcept {
    return audio_.sample_rate;
}

/// Gives the channel count of the audio.
u16 PcmReader::channels() const noexcept {
    return audio_.channels;
}

/// Gives the number of frames of the audio.
std::optional<s64> PcmReader::length() const noexcept {
    return static_cast<s64>(audio_.frames());
}

/// Copies the next frames into interleaved.
Result<usize> PcmReader::read(std::span<f32> interleaved) {
    if (audio_.channels == 0) {
        return usize{0};
    }
    const usize want = interleaved.size() / audio_.channels;
    const usize count = std::min(want, audio_.frames() - position_);
    const auto first = audio_.samples.begin() + static_cast<ssize>(position_ * audio_.channels);
    std::copy(first, first + static_cast<ssize>(count * audio_.channels), interleaved.begin());
    position_ += count;
    return count;
}

/// Moves to a frame. A frame after the end moves to the end.
Result<void> PcmReader::seek(s64 frame) {
    if (frame < 0) {
        return fail(ErrorCode::invalid_argument, "The seek position is negative");
    }
    const auto end = static_cast<u64>(audio_.frames());
    position_ = static_cast<usize>(std::min(static_cast<u64>(frame), end));
    return {};
}

}  // namespace dc::audio
