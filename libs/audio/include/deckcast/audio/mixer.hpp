// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Adds the audio of some sources together. render() is real-time safe.

#include <deckcast/audio/source.hpp>

#include <deckcast/base/types.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dc::audio {

/// Adds the audio of up to max_sources sources. Call add() and remove() on one control thread.
/// Call render() on the audio thread.
class Mixer final : public AudioSource {
public:
    /// The largest number of sources.
    static constexpr usize max_sources = 16;

    /// Makes a mixer. scratch_samples sets the size of the work buffer. A larger render() call is
    /// done in parts. This allocates.
    explicit Mixer(usize scratch_samples = 8192);

    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    /// Adds a source. Gives false when the mixer has max_sources sources or already has this source.
    /// The source must exist until remove() returns.
    bool add(AudioSource& source) noexcept;

    /// Removes a source. When remove() returns, the audio thread does not use the source.
    /// Gives false when the mixer does not have the source.
    bool remove(AudioSource& source) noexcept;

    /// Gives the number of sources.
    [[nodiscard]] usize size() const noexcept;

    /// Writes the sum of all sources to interleaved. Real-time safe.
    void render(std::span<f32> interleaved, usize channels) noexcept override;

private:
    std::array<std::atomic<AudioSource*>, max_sources> slots_{};
    std::atomic<u64> renders_{0};  // Odd while the audio thread is in render().
    std::vector<f32> scratch_;
};

}  // namespace dc::audio
