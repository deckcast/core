// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The track files of a rip while it runs: the audio of the disc goes to the files of the plan, and a repair reads and
/// changes that audio again. Only the sources of this library use it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/disc_jobs/hdcd_scan.hpp>
#include <deckcast/disc_jobs/rip_session.hpp>
#include <deckcast/disc_jobs/wav_writer.hpp>

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace dc::disc_jobs {

/// The bytes of one audio sector, for positions in the disc stream.
inline constexpr s64 kSectorBytes = static_cast<s64>(cd::sector_bytes);

/// The output file of one track while the rip runs.
struct FileState {
    TrackResult result;               ///< The result of the track so far.
    usize audio_index{0};             ///< The position of the track in the audio tracks.
    std::optional<WavWriter> writer;  ///< The open WAV file.
    cd::Crc32 crc;                    ///< The CRC of the audio in the file.
    cd::Crc32SkipZero crc_skip_zero;  ///< The CRC without the zero samples.
    HdcdScan hdcd;                    ///< The search for HDCD codes in the file.
    bool finished{false};             ///< True when the WAV file is complete.

    /// Gives the position of the first byte of the file in the disc stream.
    [[nodiscard]] s64 first_byte() const noexcept { return s64{result.plan.first} * kSectorBytes; }

    /// Gives the position after the last byte of the file in the disc stream.
    [[nodiscard]] s64 end_byte() const noexcept { return s64{result.plan.end} * kSectorBytes; }

    /// Adds bytes to the WAV file and to its CRCs. The first bytes open the file.
    /// @param data  The audio.
    [[nodiscard]] Result<void> append(std::span<const u8> data);

    /// Closes the WAV file and keeps its CRCs. A file with no audio is made empty. A second call does nothing.
    [[nodiscard]] Result<void> finish();

    /// Keeps the HDCD report in the result when the decoder found HDCD.
    void keep_hdcd();

private:
    /// Opens the WAV file when it is not open.
    [[nodiscard]] Result<void> open();
};

/// Sends the audio of the disc stream to the files of the plan, and drops audio that is in no file.
class AudioRouter {
public:
    /// The audio that is in no file, from its first byte. Kept only when keep_dropped is true.
    using Dropped = std::vector<std::pair<s64, std::vector<u8>>>;

    /// Makes a router.
    /// @param files         The files, in disc order.
    /// @param keep_dropped  Keep the audio that is in no file.
    explicit AudioRouter(std::vector<FileState>& files, bool keep_dropped = false)
        : files_(files), keep_dropped_(keep_dropped) {}

    /// Gives the audio that is in no file.
    [[nodiscard]] Dropped& dropped() noexcept { return dropped_; }

    /// Sets the stream position to the start of a sector.
    void seek(s32 lba) { position_ = s64{lba} * kSectorBytes; }

    /// Writes the bytes at the stream position to the files that hold them, and finishes each file whose end the
    /// position reaches.
    /// @param data  The audio.
    [[nodiscard]] Result<void> write(std::span<const u8> data);

private:
    /// Keeps audio that is in no file, after the audio before it when there is no space between them.
    void drop(std::span<const u8> part);

    std::vector<FileState>& files_;
    bool keep_dropped_;
    Dropped dropped_;
    s64 position_{0};
};

/// The audio of the disc after the rip, from the WAV files and the audio that is in no file. The positions are bytes
/// from the start of LBA 0, with the read offset corrected.
class DiscAudio {
public:
    /// Takes the files and the audio that is in no file.
    DiscAudio(std::vector<FileState>& files, AudioRouter::Dropped& dropped) : files_(files), dropped_(dropped) {}

    /// Reads bytes at a position. Bytes that are in no file and were not kept are 0.
    /// @param position  The first byte.
    /// @param out       Receives the bytes.
    [[nodiscard]] Result<void> read(s64 position, std::span<u8> out);

    /// Adds (XOR) a 16-bit little-endian value to the word at a position.
    /// @param position  The first byte of the word.
    /// @param value     The value.
    [[nodiscard]] Result<void> add_word(s64 position, u16 value);

private:
    std::vector<FileState>& files_;
    AudioRouter::Dropped& dropped_;
};

}  // namespace dc::disc_jobs
