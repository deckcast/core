// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The interface for all objects that make audio for an output device.

#include <deckcast/base/types.hpp>

#include <cstddef>
#include <span>

namespace dc::audio {

/// An object that makes audio on the audio thread. Player and Mixer are sources.
/// render() runs on the audio thread. It must not allocate, lock, wait or do I/O.
class AudioSource {
public:
    /// Destroys the source.
    virtual ~AudioSource() = default;

    /// Fills interleaved with the next frames of audio. interleaved.size() is a multiple of channels.
    /// When the source has no audio, it must write silence (zeros).
    virtual void render(std::span<f32> interleaved, usize channels) noexcept = 0;

protected:
    /// Makes the source.
    AudioSource() = default;
    /// Copies the source.
    AudioSource(const AudioSource&) = default;
    /// Copies the source.
    AudioSource& operator=(const AudioSource&) = default;
};

}  // namespace dc::audio
