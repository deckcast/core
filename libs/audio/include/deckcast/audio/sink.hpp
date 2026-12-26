// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The interface for all objects that take audio from an input device.

#include <deckcast/base/types.hpp>

#include <span>

namespace dc::audio {

/// An object that takes audio on the audio thread of an input. capture() must not allocate, lock, wait or do I/O.
class AudioSink {
public:
    /// Destroys the sink.
    virtual ~AudioSink() = default;

    /// Takes the next frames of audio.
    /// @param interleaved  The samples. The size is a multiple of channels.
    /// @param channels     The channel count.
    virtual void capture(std::span<const f32> interleaved, usize channels) noexcept = 0;

protected:
    /// Makes the sink.
    AudioSink() = default;
    /// Copies the sink.
    AudioSink(const AudioSink&) = default;
    /// Copies the sink.
    AudioSink& operator=(const AudioSink&) = default;
};

}  // namespace dc::audio
