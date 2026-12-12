// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read-back verification of a written audio disc: the audio on the disc is read again and compared
/// with the audio stream that was written. The verification finds the offset between the two
/// streams itself, so a wrong write offset or read offset shows as a shift and not as bad audio.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/ripper.hpp>

#include <cstdint>
#include <functional>
#include <vector>

namespace dc::cd {

/// The settings of a verification.
struct VerifyOptions {
    int read_offset{0};               ///< The read offset correction of the drive, as in RipOptions.
    int max_shift{max_write_offset};  ///< The largest shift to find between the disc and the source, in samples.
    int probe_samples{44100};         ///< The samples of source audio that find the shift (1 s).
    int batch_sectors{16};            ///< The sectors of one read command.
    int max_reads{3};                 ///< The reads of a sector that does not agree, before it counts as different.
    bool defeat_cache{true};          ///< Defeat the cache of the drive before each repeated read.
};

/// The result of the verification of one track.
struct TrackVerify {
    int number{0};                       ///< The track number.
    s32 first_lba{0};                    ///< The first sector: index 1 of the track (LBA 0 for track 1).
    s32 sectors{0};                      ///< The sectors to the next track, or to the lead-out.
    u32 source_crc32{0};                 ///< The CRC-32 of the source audio of the track.
    u32 disc_crc32{0};                   ///< The CRC-32 of the audio read from the disc, with the shift removed.
    s64 different_samples{0};            ///< The stereo samples that are not the same.
    std::vector<s32> different_sectors;  ///< The sectors (LBA) with different samples.

    /// Tells if the disc audio of the track is the same as the source.
    [[nodiscard]] bool ok() const noexcept { return different_samples == 0; }
};

/// The result of the verification of a disc.
struct VerifyReport {
    /// The shift in samples: the disc audio starts this many samples after the source audio. 0 means
    /// that the write offset and the read offset are correct together.
    int shift{0};
    bool shift_found{false};          ///< False when no shift up to max_shift makes the probe the same.
    std::vector<TrackVerify> tracks;  ///< One entry for each track of the layout.
    s64 read_retries{0};              ///< The repeated reads of sectors that did not agree.

    /// Tells if all tracks are the same as the source.
    [[nodiscard]] bool ok() const noexcept;
};

/// Receives the progress of a verification, 0 to 1. Return false to cancel.
using VerifyProgress = std::function<bool(f64)>;

/// Verifies a written disc. The source gives the same audio stream as the write: layout_sectors() *
/// 2352 bytes from LBA 0. The disc is read with the read offset correction and compared with the
/// source, after the shift is removed. Samples that the shift moves before LBA 0 or after the
/// lead-out are not compared. It fails with invalid_argument for a bad layout or bad options, with
/// conflict when progress cancels, and with the failure of the reader or the source.
[[nodiscard]] Result<VerifyReport> verify_disc(SectorReader& reader, const DiscLayout& layout, const BurnSource& source,
                                               const VerifyOptions& options = {}, const VerifyProgress& progress = {});

}  // namespace dc::cd
