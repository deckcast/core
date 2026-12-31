// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The sound of a capture, one video frame at a time: the analogue sound that the decoder of the capture made, and the
/// digital sound of a LaserDisc. The length of the sound always agrees with the length of the video, also after a
/// damaged place, so the two stay together to the end.

#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/efm.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::analog {

/// The sound of a range of frames, in order. The base class keeps the length: it adds silence or drops samples when a
/// source is too far from the video.
class SoundSource {
public:
    /// Closes the source.
    virtual ~SoundSource() = default;
    SoundSource(const SoundSource&) = delete;
    SoundSource& operator=(const SoundSource&) = delete;

    /// Gives the samples in a second.
    [[nodiscard]] u32 rate() const noexcept { return rate_; }
    /// Gives the number of channels.
    [[nodiscard]] u16 channels() const noexcept { return channels_; }
    /// Gives the bits of a sample in the source.
    [[nodiscard]] u16 bits() const noexcept { return bits_; }
    /// Gives a name for the track, for example "Digital sound".
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /// Reads the sound of the next video frame.
    /// @param out  Gets the interleaved samples, from -1 to 1.
    [[nodiscard]] Result<void> read_frame(std::vector<f32>& out);

protected:
    /// Makes the base of a source.
    /// @param capture  The capture. It must live longer than the source.
    /// @param first    The first video frame.
    SoundSource(const Capture& capture, u64 first, u32 rate, u16 channels, u16 bits, std::string name);

    /// Adds the sound of a video frame at the end of queue_. Frames come in order. A frame after the end of the
    /// capture adds nothing.
    [[nodiscard]] virtual Result<void> load(u64 frame) = 0;

    const Capture& capture_;
    std::vector<f32> queue_;  ///< The interleaved samples that wait.

private:
    /// Gives the sample frames from the start of the range to a video frame of the range.
    [[nodiscard]] u64 position_of(u64 frame) const noexcept;

    u32 rate_;
    u16 channels_;
    u16 bits_;
    std::string name_;
    u64 first_;
    u64 next_{0};    // The next frame to give, from the start of the range.
    u64 loaded_{0};  // The frames that load() added.
    u64 added_{0};   // The sample frames that were ever in the queue.
};

/// What the digital track of a LaserDisc has.
struct DigitalTrackInfo {
    bool present{false};       ///< The track has a signal that the decoder can read.
    bool data{false};          ///< The part that was examined has data (a LaserDisc game or an LV-ROM) and not sound.
    EfmStatistics statistics;  ///< The numbers of the part that was examined.
    std::vector<DigitalTocEntry> toc;  ///< The table of contents, when the capture has the lead-in.
};

/// Examines short parts of the digital track at the start, in the middle and near the end of the capture.
[[nodiscard]] Result<DigitalTrackInfo> examine_digital_track(const Capture& capture);

/// Reads the T-values of the digital track of a capture by video frame.
class DigitalTrackReader {
public:
    /// Opens the file. It fails with not_found when the capture has no digital track.
    [[nodiscard]] Result<void> open(const Capture& capture);

    /// Reads the T-values of a frame. The span is valid until the next call. The values of a damaged index that are not
    /// in the file are not given.
    [[nodiscard]] Result<std::span<const u8>> read(const Capture& capture, u64 frame);

private:
    std::ifstream file_;
    u64 size_{0};
    std::vector<u8> bytes_;
};

/// Opens an analogue sound file.
/// @param capture  The capture. It must live longer than the source.
/// @param index    The index in capture.files().sound.
/// @param first    The first video frame.
[[nodiscard]] Result<std::unique_ptr<SoundSource>> open_analogue_sound(const Capture& capture, usize index, u64 first);

/// Opens the digital sound. Short errors that the error correction could not repair are smoothed.
/// @param capture  The capture. It must live longer than the source.
/// @param first    The first video frame.
[[nodiscard]] Result<std::unique_ptr<SoundSource>> open_digital_sound(const Capture& capture, u64 first);

}  // namespace dc::analog
