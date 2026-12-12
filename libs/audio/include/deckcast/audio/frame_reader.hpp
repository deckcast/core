// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The interface that the Player uses to get audio from a file or from memory.
/// A FrameReader runs on the loader thread of the Player, not on the audio thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace dc::audio {

/// Gives interleaved float audio, one block at a time. It can move to a frame.
class FrameReader {
public:
    /// Destroys the reader.
    virtual ~FrameReader() = default;

    /// Gives the sample rate of the audio that read() gives.
    [[nodiscard]] virtual u32 sample_rate() const noexcept = 0;

    /// Gives the channel count of the audio that read() gives.
    [[nodiscard]] virtual u16 channels() const noexcept = 0;

    /// Gives the length in frames, when it is known.
    [[nodiscard]] virtual std::optional<s64> length() const noexcept = 0;

    /// Reads whole frames into interleaved. Gives the number of frames. 0 frames means the end.
    [[nodiscard]] virtual Result<usize> read(std::span<f32> interleaved) = 0;

    /// Moves to a frame. The next read() starts at that frame.
    [[nodiscard]] virtual Result<void> seek(s64 frame) = 0;

protected:
    /// Makes the reader.
    FrameReader() = default;
    /// Copies the reader.
    FrameReader(const FrameReader&) = default;
    /// Copies the reader.
    FrameReader& operator=(const FrameReader&) = default;
};

/// A FrameReader for audio that is in memory.
class PcmReader final : public FrameReader {
public:
    /// Takes the audio. The reader keeps it.
    explicit PcmReader(formats::PcmAudio audio) noexcept;

    /// Gives the sample rate of the audio.
    [[nodiscard]] u32 sample_rate() const noexcept override;

    /// Gives the channel count of the audio.
    [[nodiscard]] u16 channels() const noexcept override;

    /// Gives the number of frames of the audio.
    [[nodiscard]] std::optional<s64> length() const noexcept override;

    /// Copies the next frames into interleaved.
    [[nodiscard]] Result<usize> read(std::span<f32> interleaved) override;

    /// Moves to a frame. A frame after the end moves to the end. A negative frame is an error.
    [[nodiscard]] Result<void> seek(s64 frame) override;

private:
    formats::PcmAudio audio_;
    usize position_{0};
};

}  // namespace dc::audio
