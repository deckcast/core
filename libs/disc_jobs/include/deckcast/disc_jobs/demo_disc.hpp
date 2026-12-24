// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A demo disc with made-up audio: the window program shows it with --demo, so that people can try
/// the program and make screenshots without a CD drive. The UI tests use it too.

#include <deckcast/base/types.hpp>
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/disc_jobs/album.hpp>
#include <deckcast/disc_jobs/disc.hpp>

#include <atomic>
#include <cstdint>

namespace dc::disc_jobs {

/// Gives the facts of the demo disc: eight tracks of about 20 seconds with pregaps of 0 to 2
/// seconds, an ISRC on each track, and CD+G graphics in the sub-channel.
[[nodiscard]] DiscInfo demo_disc_info();

/// Gives the album data of the demo disc.
[[nodiscard]] AlbumMetadata demo_album();

/// The index of the demo track with HDCD codes: track 6, "Neon".
inline constexpr usize kDemoHdcdTrack = 5;

/// Reads the demo disc: a quiet tone with a different pitch on each track. Track 6 (kDemoHdcdTrack)
/// is HDCD audio, made from the same tone with the HDCD encoder of core. Each read takes
/// delay_us microseconds, so that a demo rip shows the progress. Raw reads give the same audio and
/// the CD+G packs of the demo, interleaved as on a disc.
class DemoDiscReader final : public cd::DiscReader {
public:
    /// Makes a reader with a delay for each read command.
    explicit DemoDiscReader(int delay_us = 0) : delay_us_(delay_us) {}

    /// Fills the sectors with the tone of their track.
    [[nodiscard]] Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) override;

    /// Tells that the demo disc gives C2 pointers (always zero).
    [[nodiscard]] bool has_c2() const noexcept override { return true; }

    /// Fills the sectors with the tone, and the sub-channel with the interleaved CD+G packs (raw
    /// reads) or the packs (rw reads).
    [[nodiscard]] Result<void> read_raw(s32 lba, u32 count, cd::SubchannelMode subchannel, std::span<u8> out) override;

private:
    int delay_us_;
};

}  // namespace dc::disc_jobs
