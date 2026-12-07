// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/frame_reader.hpp>

#include <algorithm>
#include <utility>

namespace dc::audio {

/// Takes the audio.
PcmReader::PcmReader(formats::PcmAudio audio) noexcept : audio_(std::move(audio)) {}

/// Gives the sample rate of the audio.
std::uint32_t PcmReader::sample_rate() const noexcept {
    return audio_.sample_rate;
}

/// Gives the channel count of the audio.
std::uint16_t PcmReader::channels() const noexcept {
    return audio_.channels;
}

/// Gives the number of frames of the audio.
std::optional<std::int64_t> PcmReader::length() const noexcept {
    return static_cast<std::int64_t>(audio_.frames());
}

/// Copies the next frames into interleaved.
Result<std::size_t> PcmReader::read(std::span<float> interleaved) {
    if (audio_.channels == 0) {
        return std::size_t{0};
    }
    const std::size_t want = interleaved.size() / audio_.channels;
    const std::size_t count = std::min(want, audio_.frames() - position_);
    const auto first = audio_.samples.begin() + static_cast<std::ptrdiff_t>(position_ * audio_.channels);
    std::copy(first, first + static_cast<std::ptrdiff_t>(count * audio_.channels), interleaved.begin());
    position_ += count;
    return count;
}

/// Moves to a frame. A frame after the end moves to the end.
Result<void> PcmReader::seek(std::int64_t frame) {
    if (frame < 0) {
        return fail(ErrorCode::invalid_argument, "The seek position is negative");
    }
    const auto end = static_cast<std::uint64_t>(audio_.frames());
    position_ = static_cast<std::size_t>(std::min(static_cast<std::uint64_t>(frame), end));
    return {};
}

}  // namespace dc::audio
