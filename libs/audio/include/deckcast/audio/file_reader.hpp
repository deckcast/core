// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A FrameReader for audio files, with dc_media (FFmpeg). This header is only in builds with
/// DC_WITH_FFMPEG=ON. Such builds define DC_AUDIO_WITH_MEDIA.

#include <deckcast/audio/frame_reader.hpp>
#include <deckcast/base/result.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>

namespace dc::audio {

/// Opens an audio file as a FrameReader. FFmpeg converts the audio to the given sample rate and
/// channel count. A value of 0 keeps the value of the file.
[[nodiscard]] Result<std::unique_ptr<FrameReader>> open_file_reader(const std::filesystem::path& file,
                                                                    std::uint32_t sample_rate = 0,
                                                                    std::uint16_t channels = 0);

}  // namespace dc::audio
