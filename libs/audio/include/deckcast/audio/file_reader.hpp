// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A FrameReader for audio files, with dc_media (FFmpeg). This header is only in builds with
/// DC_WITH_FFMPEG=ON. Such builds define DC_AUDIO_WITH_MEDIA.

#include <deckcast/audio/frame_reader.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

namespace dc::audio {

/// Opens an audio file as a FrameReader. FFmpeg converts the audio to the given sample rate and
/// channel count. A value of 0 keeps the value of the file.
[[nodiscard]] Result<std::unique_ptr<FrameReader>> open_file_reader(const std::filesystem::path& file,
                                                                    u32 sample_rate = 0, u16 channels = 0);

/// Opens the bytes of an audio file in memory as a FrameReader. The reader does no file I/O. name is
/// the file name, for the messages and to help FFmpeg find the format.
[[nodiscard]] Result<std::unique_ptr<FrameReader>> open_memory_reader(SharedBytes bytes, std::string_view name,
                                                                      u32 sample_rate = 0, u16 channels = 0);

/// Reads a whole audio file into memory, then opens it as a FrameReader. Use it to load a track on a
/// deck: the track then continues to play, seek and loop when its drive is removed, while it plays and
/// while it waits to play. The read takes the time of one copy of the file (for example 0.3 s for a
/// 10 MB file on a USB 2 drive), so call it on a worker thread, not on the UI thread.
[[nodiscard]] Result<std::unique_ptr<FrameReader>> open_file_reader_in_memory(const std::filesystem::path& file,
                                                                              u32 sample_rate = 0, u16 channels = 0,
                                                                              const ReadFileOptions& options = {});

}  // namespace dc::audio
