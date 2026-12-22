// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The render of the audio of an SACD area (Dub milestone 8, step 5): the clips one after the other, as DSD64. A cut
/// of a DSD file on SACD frames keeps the DSD bits. A DST file is decoded to plain DSD. A PCM file goes through PCM to
/// DSD. The gain and the fades of a clip change only their frames, through DXD (`deckcast/dsp/dsd_edit.hpp`). See
/// docs/specs/hi-res-mastering.md, section 3.1.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/sacd/check.hpp>
#include <deckcast/sacd/project.hpp>

#include <atomic>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace dc::sacd {

/// The bytes of one channel in one SACD frame of DSD64: 4704.
inline constexpr u64 kFrameBytes = kSacdDsdRate / kFramesPerSecond / 8;

/// A block of PCM audio: interleaved float samples (1.0 is full scale) at a rate.
struct PcmBlock {
    u32 sample_rate{0};        ///< The rate: 1, 2, 4 or 8 times 44100.
    u32 channels{0};           ///< The number of channels.
    std::vector<f32> samples;  ///< The interleaved samples.
};

/// Reads a part of a PCM file: frames SACD frames from first_frame. The rate of the block must be 1, 2, 4 or 8 times
/// 44100 (the program resamples other rates). A shorter block is filled with silence.
using PcmReadFn = std::function<Result<PcmBlock>(const std::string& file, u64 first_frame, u64 frames)>;

/// Reads the DSD64 of a clip before its gain and fades: the bytes of each channel (first sample in bit 7),
/// clip.length × 4704 bytes each.
using ClipReadFn = std::function<Result<std::vector<std::vector<u8>>>(const Clip& clip, u32 channels)>;

/// Reads a clip from its file. DSF and DSDIFF files with plain DSD64 keep their bits; DSDIFF files with DST are
/// decoded; other files go to pcm (when it is set) and through PCM to DSD. The DSD file is read whole into memory.
/// It fails with unsupported for a DSD rate other than DSD64, with invalid_argument for another channel count or a
/// clip after the end of the file, and with io when the file cannot be read.
[[nodiscard]] Result<std::vector<std::vector<u8>>> read_clip(const Clip& clip, u32 channels, const PcmReadFn& pcm = {});

/// Probes an audio file for the rules check: DSF and DSDIFF files from their headers, other files through pcm_probe
/// (when it is set).
[[nodiscard]] std::optional<AudioProbe> probe_audio(const std::string& file, const AudioProbeFn& pcm_probe = {});

/// Receives the DSD of an area, one clip at a time: the bytes of each channel.
using DsdSinkFn = std::function<Result<void>(std::span<const std::vector<u8>> channels)>;

/// Tells how far a render is: the frames done and the frames of the area.
using RenderProgressFn = std::function<void(u64 done, u64 total)>;

/// What a render did.
struct RenderReport {
    u64 frames{0};            ///< The frames of the area.
    u64 clips{0};             ///< The clips.
    u64 kept_clips{0};        ///< The clips with no gain and no fades. A DSD file keeps its bits in them.
    u64 edits{0};             ///< The gains and fades done in DXD.
    u64 modulator_resets{0};  ///< The times that a modulator was unstable. It is 0 for normal audio.
    f64 join_error{0.0};      ///< The largest error below 20 kHz that a join of an edit added (1.0 is full scale).
};

/// Renders the audio of an area clip by clip: reads each clip, applies its gain and its fades, and gives it to sink.
/// The cut between two clips is on a frame edge, with no change of the bits. It fails with conflict when cancel
/// becomes true, and with the error of the reader or the sink.
[[nodiscard]] Result<RenderReport> render_area(const Area& area, const ClipReadFn& read, const DsdSinkFn& sink,
                                               const RenderProgressFn& progress = {},
                                               const std::atomic<bool>* cancel = nullptr);

/// Renders the audio of an area into memory, as DSD64 with the channel count of the area.
[[nodiscard]] Result<formats::DsdAudio> render_area_audio(const Area& area, const ClipReadFn& read,
                                                          RenderReport* report = nullptr);

}  // namespace dc::sacd
