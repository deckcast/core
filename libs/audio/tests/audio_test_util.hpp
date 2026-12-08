// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_audio tests.

#include <deckcast/audio/frame_reader.hpp>
#include <deckcast/audio/player.hpp>
#include <deckcast/audio/source.hpp>
#include <deckcast/formats/pcm.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace dc::audio::test {

/// Makes audio where each sample tells its frame: channel c of frame f has the value f + c / 4.
/// The values are exact in float for less than 2^22 frames.
inline formats::PcmAudio make_counter(std::uint32_t sample_rate, std::uint16_t channels, std::size_t frames) {
    formats::PcmAudio audio;
    audio.sample_rate = sample_rate;
    audio.channels = channels;
    audio.source_format = formats::SampleFormat::float32;
    audio.samples.resize(frames * channels);
    for (std::size_t f = 0; f < frames; ++f) {
        for (std::size_t c = 0; c < channels; ++c) {
            audio.samples[f * channels + c] = static_cast<float>(f) + static_cast<float>(c) / 4.0F;
        }
    }
    return audio;
}

/// Makes a PcmReader with counter audio.
inline std::unique_ptr<FrameReader> counter_reader(std::uint32_t sample_rate, std::uint16_t channels,
                                                   std::size_t frames) {
    return std::make_unique<PcmReader>(make_counter(sample_rate, channels, frames));
}

/// Calls render() with no frames until the buffer of the player is ready, as the audio thread of a
/// device does after a seek. Gives false after 5 seconds.
inline bool settle(Player& player) {
    for (int i = 0; i < 5000; ++i) {
        player.render(std::span<float>{}, player.config().channels);
        if (player.wait_until_buffered(std::chrono::milliseconds(1))) {
            return true;
        }
    }
    return false;
}

/// A source that writes one constant value and counts its render() calls.
class ConstantSource final : public AudioSource {
public:
    /// Makes a source that writes value.
    explicit ConstantSource(float value) noexcept : value_(value) {}

    /// Writes the value to all samples.
    void render(std::span<float> interleaved, std::size_t /*channels*/) noexcept override {
        std::fill(interleaved.begin(), interleaved.end(), value_);
        calls_.fetch_add(1, std::memory_order_relaxed);
    }

    /// Gives the number of render() calls.
    [[nodiscard]] std::uint64_t calls() const noexcept { return calls_.load(std::memory_order_relaxed); }

private:
    float value_;
    std::atomic<std::uint64_t> calls_{0};
};

}  // namespace dc::audio::test
