// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Secure ripping of audio tracks: each sector is read until enough reads agree, with C2 error
/// pointers and cache defeat, and the read offset of the drive is corrected.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/toc.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace dc::cd {

/// The number of bytes of C2 error pointers for one sector: one bit for each audio byte.
inline constexpr std::size_t c2_bytes = 294;

/// Reads audio sectors. A Drive gives one through DriveSectorReader; tests use an emulated disc.
class SectorReader {
public:
    /// Releases the reader.
    virtual ~SectorReader() = default;

    /// Reads count sectors from lba: 2352 bytes each into audio. When c2 is not empty, it also gives
    /// 294 bytes of C2 pointers for each sector. It fails with io for a read error.
    [[nodiscard]] virtual Result<void> read(std::int32_t lba, std::uint32_t count, std::span<std::uint8_t> audio,
                                            std::span<std::uint8_t> c2) = 0;

    /// Tells if the reader gives C2 pointers.
    [[nodiscard]] virtual bool has_c2() const noexcept = 0;

    /// Makes the next read of lba come from the disc and not from the cache of the drive. The default does nothing.
    virtual void defeat_cache(std::int32_t lba, std::int32_t disc_end) { (void)lba, (void)disc_end; }
};

/// Reads sectors from a drive with READ CD.
class DriveSectorReader final : public SectorReader {
public:
    /// Makes a reader for a drive. With c2, it asks the drive for C2 error pointers.
    DriveSectorReader(Drive& drive, bool c2) : drive_(drive), c2_(c2) {}

    /// Reads sectors with READ CD.
    [[nodiscard]] Result<void> read(std::int32_t lba, std::uint32_t count, std::span<std::uint8_t> audio,
                                    std::span<std::uint8_t> c2) override;

    /// Tells if the reader asks for C2 pointers.
    [[nodiscard]] bool has_c2() const noexcept override { return c2_; }

    /// Reads one sector far from lba, so that the drive must read lba from the disc again. Drives
    /// keep about 1 to 4 MB of cache, so the far sector is at least 2000 sectors (4.7 MB) away.
    void defeat_cache(std::int32_t lba, std::int32_t disc_end) override;

private:
    Drive& drive_;
    bool c2_;
    std::vector<std::uint8_t> buffer_;
};

/// The settings of a secure rip.
struct RipOptions {
    /// The read offset correction of the drive in samples, as in the AccurateRip drive offset list.
    /// A positive value means the drive gives the audio too early, so the rip starts that many samples later.
    int read_offset{0};
    int batch_sectors{16};    ///< The sectors of one READ CD command.
    int min_reads{2};         ///< The number of reads of a sector that must give the same bytes.
    int max_reads{16};        ///< The most reads of a sector. Then the most frequent result is used.
    bool defeat_cache{true};  ///< Defeat the cache of the drive before each repeated read.
    bool use_c2{true};        ///< Do not count reads with C2 errors, when the reader gives C2 pointers.
};

/// The result of ripping one track.
struct TrackRip {
    int number{0};                         ///< The track number.
    std::int32_t first_lba{0};             ///< The first sector of the track.
    std::int32_t sectors{0};               ///< The number of sectors of the track.
    std::uint64_t samples{0};              ///< The number of stereo samples given to the sink.
    std::uint32_t crc32{0};                ///< The CRC-32 of the audio (the "copy CRC").
    std::uint32_t crc32_skip_zero{0};      ///< The CRC-32 without the samples that are zero.
    std::uint32_t accuraterip_v1{0};       ///< The AccurateRip v1 checksum.
    std::uint32_t accuraterip_v2{0};       ///< The AccurateRip v2 checksum.
    double peak{0.0};                      ///< The largest sample magnitude, 0 to 1.
    std::int64_t extra_reads{0};           ///< The sector reads after the first min_reads reads.
    std::vector<std::int32_t> suspicious;  ///< The sectors where no min_reads reads agreed. Empty is a good rip.
};

/// Receives the corrected audio of a track, in order. A failure stops the rip.
using AudioSink = std::function<Result<void>(std::span<const std::uint8_t>)>;

/// Receives the progress of a rip, 0 to 1. Return false to cancel the rip.
using RipProgress = std::function<bool(double)>;

/// Rips one track (an index into toc.tracks) securely and corrects the read offset. Audio before
/// LBA 0 or after the audio lead-out, which the offset can need, is silence. It fails with
/// invalid_argument for a data track, with conflict when progress cancels, and with the failure
/// of the sink.
[[nodiscard]] Result<TrackRip> rip_track(SectorReader& reader, const Toc& toc, std::size_t track_index,
                                         const RipOptions& options, const AudioSink& sink,
                                         const RipProgress& progress = {});

}  // namespace dc::cd
