// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Disc-at-once and track-at-once writing of audio CDs with MMC commands: the disc layout, the cue sheet of SEND CUE
/// SHEET, CD-TEXT in the lead-in, ISRC, the catalogue number (MCN), index marks, pre-emphasis, the
/// write offset, and the erasure of CD-RW discs.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/mmc.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::cd {

/// One audio track of a disc to write.
struct BurnTrack {
    std::int32_t sectors{0};            ///< The length from index 1, in sectors. Red Book needs 300 (4 s) or more.
    std::int32_t pregap{0};             ///< Sectors of index 0 before index 1. Must be 0 for track 1 (see DiscLayout).
    std::vector<std::int32_t> indexes;  ///< Index 2 and up: the sectors from index 1, in increasing order.
    std::string isrc;                   ///< The ISRC: 12 characters (A-Z and 0-9), or empty.
    bool pre_emphasis{false};           ///< The audio has 50/15 µs pre-emphasis.
    bool copy_permitted{false};         ///< Set the "digital copy permitted" flag.
};

/// The layout of an audio disc. Track 1 always starts at LBA 0 after the 2-second pregap, which the
/// writer writes as silence. The audio of the disc is one stream from LBA 0: track 1, then the pregap
/// and the audio of each next track.
struct DiscLayout {
    std::vector<BurnTrack> tracks;  ///< 1 to 99 tracks.
    std::string mcn;                ///< The catalogue number (UPC/EAN): 13 digits, or empty.
    std::optional<CdText> cd_text;  ///< The CD-TEXT to write in the lead-in.
    bool rw_subcode{false};         ///< The program area has R-W sub-channel data, for example CD+G graphics.
};

/// Checks a layout. It fails with invalid_argument and a message that names the problem.
[[nodiscard]] Result<void> validate_layout(const DiscLayout& layout);

/// Gives the number of sectors of the audio stream: from LBA 0 to the lead-out.
[[nodiscard]] std::int32_t layout_sectors(const DiscLayout& layout) noexcept;

/// Gives the LBA of index 1 of each track.
[[nodiscard]] std::vector<std::int32_t> layout_track_starts(const DiscLayout& layout);

/// Makes the cue sheet of SEND CUE SHEET for a valid layout: 8 bytes for each entry. With CD-TEXT,
/// give the first LBA of the lead-in (from READ DISC INFORMATION); the lead-in entry then tells the
/// drive that the program sends the R-W sub-channel of the lead-in.
[[nodiscard]] std::vector<std::uint8_t> make_cue_sheet(const DiscLayout& layout,
                                                       std::optional<std::int32_t> cd_text_lead_in = std::nullopt);

/// The bytes of R-W sub-channel data in each sector.
inline constexpr std::size_t subcode_bytes = 96;

/// Gives the next bytes of the audio stream (16-bit little-endian stereo), in order. The writer asks
/// for the whole stream, layout_sectors() * 2352 bytes, in parts. A failure stops the write.
using BurnSource = std::function<Result<void>(std::span<std::uint8_t>)>;

/// Receives the progress of a write, 0 to 1. Return false to cancel. A cancelled write
/// leaves a CD-R that cannot be used.
using BurnProgress = std::function<bool(double)>;

/// The settings of a write.
struct BurnOptions {
    std::uint16_t write_kbps{0xFFFF};  ///< The write speed in kB/s (176 kB/s is 1x). 0xFFFF is the maximum.
    bool test_write{false};            ///< Simulate the write: the drive does all steps with the laser at read power.
    bool underrun_protection{true};    ///< Let the drive stop and continue when its buffer becomes empty.
    int write_offset{0};               ///< Samples to move the audio on the disc. Positive values move it later.
    std::chrono::milliseconds poll_interval{250};       ///< The wait between two checks of a busy drive.
    std::chrono::milliseconds busy_timeout{120000};     ///< The longest wait for one write while the drive is busy.
    std::chrono::milliseconds finish_timeout{1800000};  ///< The longest wait for the end of a write or an erasure.
};

/// The largest write offset, in samples (10 sectors).
inline constexpr int max_write_offset = 5880;

/// Writes an audio disc at once (session at once): the write parameters, the cue sheet, the CD-TEXT
/// lead-in, the pregap of track 1, the audio stream and the end of the session. It fails with
/// invalid_argument for a bad layout or a disc that is too small, with conflict when the disc is not
/// blank or progress cancels, and with the failure of the drive or of the source.
[[nodiscard]] Result<void> write_disc(Drive& drive, const DiscLayout& layout, const BurnSource& source,
                                      const BurnOptions& options = {}, const BurnProgress& progress = {});

/// Writes an audio disc at once with R-W sub-channel data in the program area (layout.rw_subcode must
/// be true). The subcode source gives 96 bytes for each sector from LBA 0, in the same order as the
/// audio: the packed R-W format of a .cdg file (four 24-byte packs, 6 bits in each byte). The drive
/// interleaves the data and makes the P and Q channels. The write offset moves the audio only.
[[nodiscard]] Result<void> write_disc(Drive& drive, const DiscLayout& layout, const BurnSource& source,
                                      const BurnSource& subcode, const BurnOptions& options = {},
                                      const BurnProgress& progress = {});

/// Checks a layout for track at once: validate_layout(), and also no CD-TEXT, no R-W subcode, no
/// index 2 or higher, and a pregap of 150 sectors for each track after track 1. The drive writes these
/// pregaps as silence, and it makes the Q sub-channel itself.
[[nodiscard]] Result<void> validate_tao_layout(const DiscLayout& layout);

/// Writes an audio disc track at once (TAO): for each track the write parameters (with the ISRC and
/// the catalogue number), READ TRACK INFORMATION for the next writable address, the audio of the track
/// and SYNCHRONIZE CACHE, which ends the track; then CLOSE TRACK/SESSION closes the session. The
/// source gives the same stream as for write_disc(): the pregap sectors of the stream are read but not
/// written. Most drives put a link of some sectors between two tracks, so the tracks on the disc can
/// start later than layout_track_starts() gives: read the TOC for the real positions. It fails like
/// write_disc(), and with parse when the drive gives no valid next writable address.
[[nodiscard]] Result<void> write_disc_tao(Drive& drive, const DiscLayout& layout, const BurnSource& source,
                                          const BurnOptions& options = {}, const BurnProgress& progress = {});

/// Erases a CD-RW and waits until the drive is ready (see finish_timeout and poll_interval). It fails
/// with unsupported when the disc is not erasable.
[[nodiscard]] Result<void> blank_disc(Drive& drive, BlankType type, const BurnOptions& options = {});

}  // namespace dc::cd
