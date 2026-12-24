// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The one interface for the sectors of a disc: audio with C2 error pointers, raw sectors of any type with the
/// sub-channel, and 2048-byte data sectors. A drive and an emulated disc are readers. A task takes a DiscReader, so it
/// does not know where the sectors come from.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/dpm.hpp>
#include <deckcast/cd/mmc.hpp>

#include <span>
#include <vector>

namespace dc::cd {

class Drive;

/// The number of bytes of C2 error pointers for one sector: one bit for each audio byte.
inline constexpr usize c2_bytes = 294;

/// The bytes of the sub-channel of one sector, when a raw read asks for them.
inline constexpr usize subchannel_bytes = 96;

/// Gives the bytes of one sector in a raw read: 2352, and 96 more with the sub-channel.
/// @param subchannel  The sub-channel of the read.
[[nodiscard]] constexpr usize raw_read_size(SubchannelMode subchannel) noexcept {
    return sector_bytes + (subchannel == SubchannelMode::none ? 0 : subchannel_bytes);
}

/// Reads the sectors of a disc. A subclass overrides the reads that it can do. The other reads fail with unsupported.
class DiscReader {
public:
    /// Releases the reader.
    virtual ~DiscReader() = default;

    /// Reads audio sectors.
    /// @param lba    The first sector.
    /// @param count  The number of sectors.
    /// @param audio  Receives 2352 bytes for each sector.
    /// @param c2     Receives 294 bytes of C2 pointers for each sector. Empty when they are not necessary.
    /// It fails with io for a read error.
    [[nodiscard]] virtual Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2);

    /// Reads raw sectors of any type: audio, mode 1, mode 2 or CD-i.
    /// @param lba         The first sector.
    /// @param count       The number of sectors.
    /// @param subchannel  none, raw (96 bytes of P to W in symbol form) or rw (96 bytes of R to W that the drive
    ///                    de-interleaved).
    /// @param out         Receives raw_read_size(subchannel) bytes for each sector.
    /// It fails with io for a read error.
    [[nodiscard]] virtual Result<void> read_raw(s32 lba, u32 count, SubchannelMode subchannel, std::span<u8> out);

    /// Reads data sectors.
    /// @param lba    The first sector.
    /// @param count  The number of sectors.
    /// @param out    Receives 2048 bytes for each sector.
    /// It fails with io for a read error.
    [[nodiscard]] virtual Result<void> read_data(s32 lba, u32 count, std::span<u8> out);

    /// Tells if read() gives C2 pointers. The default is false.
    [[nodiscard]] virtual bool has_c2() const noexcept { return false; }

    /// Makes the next read() of a sector come from the disc and not from the cache of the drive. The default does
    /// nothing.
    /// @param lba       The sector of the next read.
    /// @param disc_end  The sector after the last sector that can be read.
    virtual void defeat_cache(s32 lba, s32 disc_end) { (void)lba, (void)disc_end; }

    /// Does the same as defeat_cache() for the next read_raw(). The default does nothing.
    /// @param lba       The sector of the next read.
    /// @param disc_end  The sector after the last sector that can be read.
    virtual void defeat_raw_cache(s32 lba, s32 disc_end) { (void)lba, (void)disc_end; }

    /// Sets the drive to a constant angular velocity for a DPM measure, or back to its own speed. The default does
    /// nothing.
    /// @param on  True for the measure.
    virtual void set_dpm_speed(bool on) { (void)on; }

    /// Gives the time in seconds for a DPM measure. The default is the steady clock.
    [[nodiscard]] virtual f64 clock() const;
};

/// Reads the sectors of the disc in a drive: READ CD for audio and raw sectors, and READ (10) for data sectors.
class DriveReader final : public DiscReader {
public:
    /// Makes a reader for a drive.
    /// @param drive  The drive. It must stay open while the reader is used.
    /// @param c2     Ask the drive for C2 error pointers in read().
    explicit DriveReader(Drive& drive, bool c2 = false) : drive_(drive), c2_(c2) {}

    /// Reads audio sectors with READ CD.
    [[nodiscard]] Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) override;

    /// Reads raw sectors with READ CD (expected sector type 0, all fields).
    [[nodiscard]] Result<void> read_raw(s32 lba, u32 count, SubchannelMode subchannel, std::span<u8> out) override;

    /// Reads data sectors with READ (10), in parts of 32 sectors.
    [[nodiscard]] Result<void> read_data(s32 lba, u32 count, std::span<u8> out) override;

    /// Tells if the reader asks for C2 pointers.
    [[nodiscard]] bool has_c2() const noexcept override { return c2_; }

    /// Reads one audio sector far from lba, so that the drive must read lba from the disc again. Drives keep about 1
    /// to 4 MB of cache, so the far sector is at least 2000 sectors (4.7 MB) away.
    void defeat_cache(s32 lba, s32 disc_end) override;

    /// Does the same as defeat_cache() with a raw sector, for a disc that is not all audio.
    void defeat_raw_cache(s32 lba, s32 disc_end) override;

    /// Sends SET CD SPEED: 10x at a constant angular velocity for on, the maximum speed at a constant linear velocity
    /// for off.
    void set_dpm_speed(bool on) override;

private:
    Drive& drive_;
    bool c2_;
    std::vector<u8> buffer_;
};

/// The old names of the two classes. They keep the programs that use them in work until they change.
using SectorReader = DiscReader;
using DriveSectorReader = DriveReader;

/// Reads one raw sector of a DiscReader for a DPM measure (see measure_dpm()), and stamps the end of the read with
/// DiscReader::clock().
class ReaderDpmProbe final : public DpmProbe {
public:
    /// Makes a probe of a reader.
    /// @param reader  The reader. It must live longer than the probe.
    explicit ReaderDpmProbe(DiscReader& reader) : reader_(reader), sector_(sector_bytes) {}

    /// Reads the sector without the sub-channel and gives the time of the clock after the read.
    [[nodiscard]] Result<f64> timed_read(s32 lba) override;

private:
    DiscReader& reader_;
    std::vector<u8> sector_;
};

}  // namespace dc::cd
