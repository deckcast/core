// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// HDCD on rips: finds the HDCD control codes in the CD audio of a track while the rip runs, and
/// writes a decoded 24-bit WAV file of an HDCD track. The rip itself does not change: the track file
/// holds the 16-bit audio of the disc, bit for bit. The decoder is dc::dsp::HdcdDecoder in core.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/hdcd.hpp>

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace dc::disc_jobs {

/// The tag name for HDCD in the track files.
inline constexpr const char* kHdcdTag = "HDCD";
/// The value of the HDCD tag in a track file that holds the 16-bit audio of the disc.
inline constexpr const char* kHdcdTagEncoded = "Yes";
/// The value of the HDCD tag in a decoded 24-bit file.
inline constexpr const char* kHdcdTagDecoded = "Decoded";
/// The folder of the decoded files, next to the track files.
inline constexpr const char* kHdcdFolder = "HDCD 24-bit";

/// Finds HDCD control codes in CD audio (44.1 kHz, 16-bit little-endian stereo). Give it the bytes
/// of one track in order; the blocks can have any size, also a part of a sample frame.
class HdcdScan {
public:
    /// Makes a scan with no audio.
    HdcdScan();

    /// Clears the state, for a new track.
    void reset() noexcept;

    /// Adds audio bytes of the track.
    void add(std::span<const u8> audio);

    /// Gives what the decoder found so far.
    [[nodiscard]] dsp::HdcdReport report() const noexcept { return decoder_.report(); }

private:
    /// Decodes whole sample frames and keeps the samples in no frame for the next call.
    void decode(std::span<const u8> audio);

    dsp::HdcdDecoder decoder_;
    std::array<u8, 4> carry_{};
    usize carried_{0};
    std::vector<s16> input_;
    std::vector<s32> output_;
};

/// Gives a short text of a report for the rip log, for example "peak extension permanent, gain down
/// to -6.0 dB, 812 codes".
[[nodiscard]] std::string hdcd_summary(const dsp::HdcdReport& report);

/// Gives the decoded file of a track file: the same name in the folder kHdcdFolder next to it, with
/// the extension of the format (".flac" or ".wav").
[[nodiscard]] std::filesystem::path hdcd_output_for(const std::filesystem::path& track_file, const char* extension);

/// Decodes the HDCD audio of a CD WAV file (44-byte header, 16-bit stereo) into a 24-bit WAV file.
/// The decoder output is 6 dB below the disc level when no code is active, and peak extension gives
/// back the full level. It writes "<output>.part" and renames it, so a failure leaves no part-written
/// file. It fails with io when a file cannot be read or written.
[[nodiscard]] Result<dsp::HdcdReport> write_hdcd_wav(const std::filesystem::path& cd_wav,
                                                     const std::filesystem::path& output);

}  // namespace dc::disc_jobs
