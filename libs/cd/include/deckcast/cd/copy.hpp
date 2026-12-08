// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Copies of audio CDs: the layout of a disc from its TOC and Q sub-channel (pregaps, index marks,
/// ISRCs and the catalogue number), a secure rip of the whole audio stream, and a copy from one drive
/// to another through an image file.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/subchannel.hpp>
#include <deckcast/cd/toc.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace dc::cd {

/// Reads the Q sub-channel of one sector. A failure stops the scan.
using QSource = std::function<Result<QSubchannel>(std::int32_t lba)>;

/// Gives a QSource that reads the formatted Q sub-channel of a drive with READ CD.
[[nodiscard]] QSource drive_q_source(Drive& drive);

/// The settings of a layout scan.
struct ScanOptions {
    std::int32_t max_pregap{75 * 60};  ///< The longest pregap to look for, in sectors (60 s).
    bool find_isrc{true};              ///< Look for the ISRC of each track and the catalogue number.
    std::int32_t code_sectors{300};    ///< The sectors to read at the start of a track for the ISRC (4 s).
    bool find_indexes{false};          ///< Look for index 2 and higher. This reads one sector in each index_step.
    std::int32_t index_step{75};       ///< The distance of the index samples, in sectors (1 s).
    int q_tries{8};                    ///< The next sectors to read when a Q is not a valid position.
};

/// Receives the progress of a scan or a rip, 0 to 1. Return false to cancel.
using CopyProgress = std::function<bool(double)>;

/// Makes the layout of the audio of a disc: the tracks of the first session with their lengths,
/// pregaps (from the Q sub-channel), ISRCs, flags from the TOC, and with options the index marks and
/// the catalogue number. The pregap of a track is the index 0 before it. Q data that is not a valid
/// position (other ADR, bad CRC) is skipped, so a position can be up to q_tries sectors late. It
/// fails with unsupported for a disc that has no audio track or that has audio before track 1 (a
/// hidden track), with conflict when progress cancels, and with the failure of the Q source.
[[nodiscard]] Result<DiscLayout> scan_layout(const Toc& toc, const QSource& q, const ScanOptions& options = {},
                                             const CopyProgress& progress = {});

/// The result of a rip of the whole audio stream.
struct DiscRip {
    std::vector<TrackRip> tracks;  ///< The result of each audio track, in order.

    /// Tells if all sectors gave min_reads equal reads.
    [[nodiscard]] bool ok() const noexcept;
};

/// Rips the audio stream of a disc securely, from LBA 0 to the end of the audio: the audio tracks in
/// order, each with the pregap of the next track at its end. This is the stream that write_disc()
/// needs for the layout of scan_layout(). It fails like rip_track(), and with unsupported for a disc
/// whose first audio track does not start at LBA 0.
[[nodiscard]] Result<DiscRip> rip_disc(SectorReader& reader, const Toc& toc, const RipOptions& options,
                                       const AudioSink& sink, const CopyProgress& progress = {});

/// The settings of a disc copy.
struct CopyOptions {
    RipOptions rip;           ///< The rip settings of the source drive (its read offset).
    BurnOptions burn;         ///< The write settings of the target drive (its write offset).
    ScanOptions scan;         ///< The layout scan settings.
    bool copy_cd_text{true};  ///< Copy the CD-TEXT of the source, when it has one.
};

/// The result of a disc copy.
struct CopyReport {
    DiscLayout layout;  ///< The layout that was written.
    DiscRip rip;        ///< The rip of the source.
};

/// Copies an audio CD from one drive to another: the TOC and CD-TEXT, the layout scan, a secure rip
/// into the image file (raw 16-bit little-endian stereo; the file stays), and the write. Progress
/// goes from 0 to 0.5 for the scan and the rip, and from 0.5 to 1 for the write. A rip with
/// suspicious sectors is still written; see the report. It fails with the failure of a step, and
/// with io when the image file cannot be written or read.
[[nodiscard]] Result<CopyReport> copy_disc(Drive& source, Drive& target, const std::filesystem::path& image,
                                           const CopyOptions& options = {}, const CopyProgress& progress = {});

}  // namespace dc::cd
