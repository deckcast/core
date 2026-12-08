// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// SCSI Multimedia Commands (MMC) for CD drives: command blocks (CDBs) and the decoding of the
/// INQUIRY and sense data. The commands follow the public MMC and SPC specifications of T10.

#include <deckcast/base/result.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace dc::cd {

/// The number of bytes of audio in one CD sector: 588 stereo samples of 16 bits.
inline constexpr std::size_t sector_bytes = 2352;

/// The number of stereo samples in one CD sector.
inline constexpr std::size_t samples_per_sector = 588;

/// The number of sectors in one second of CD audio.
inline constexpr std::int32_t sectors_per_second = 75;

/// A SCSI command block. MMC commands use 6, 10 or 12 bytes; size gives the used length.
struct Cdb {
    std::array<std::uint8_t, 16> bytes{};  ///< The command bytes. Bytes after size are zero.
    std::size_t size{0};                   ///< The length of the command, in bytes.

    /// Gives the used bytes.
    [[nodiscard]] std::span<const std::uint8_t> view() const noexcept { return {bytes.data(), size}; }
};

/// The C2 error information that READ CD adds after each sector.
enum class C2Mode {
    none,                ///< No C2 information.
    pointers,            ///< 294 bytes: one bit for each byte of audio. A set bit marks a byte with an error.
    pointers_and_block,  ///< 296 bytes: a block error byte, a pad byte, then the 294 bytes of pointers.
};

/// The sub-channel data that READ CD adds after each sector (and after the C2 data).
enum class SubchannelMode {
    none,  ///< No sub-channel data.
    raw,   ///< 96 bytes: the raw, interleaved P to W sub-channels.
    q,     ///< 16 bytes: the formatted Q sub-channel (12 bytes) and 4 pad bytes.
};

/// Gives the number of bytes of each sector that READ CD returns with these options.
[[nodiscard]] std::size_t read_cd_sector_size(C2Mode c2, SubchannelMode subchannel) noexcept;

/// Makes TEST UNIT READY (00h): it tells if the drive has a disc and is ready.
[[nodiscard]] Cdb test_unit_ready_cdb() noexcept;

/// Makes INQUIRY (12h) for the standard data, with an allocation length of up to 255 bytes.
[[nodiscard]] Cdb inquiry_cdb(std::uint8_t allocation = 96) noexcept;

/// Makes REQUEST SENSE (03h).
[[nodiscard]] Cdb request_sense_cdb(std::uint8_t allocation = 18) noexcept;

/// The response formats of READ TOC/PMA/ATIP.
enum class TocFormat : std::uint8_t {
    toc = 0x0,       ///< The track descriptors of all sessions (formatted TOC).
    session = 0x1,   ///< The first track of the last session.
    full_toc = 0x2,  ///< The raw TOC entries (Q sub-channel of the lead-in) of all sessions.
    cd_text = 0x5,   ///< The CD-TEXT packs of the lead-in.
};

/// Makes READ TOC/PMA/ATIP (43h). With msf, addresses are minutes, seconds and frames; otherwise LBA.
/// The track is the first track (or session, for full_toc) of the response.
[[nodiscard]] Cdb read_toc_cdb(TocFormat format, bool msf, std::uint8_t track, std::uint16_t allocation) noexcept;

/// Makes READ CD (BEh) for CD-DA sectors: the audio, then the C2 data, then the sub-channel data.
[[nodiscard]] Cdb read_cd_cdb(std::int32_t lba, std::uint32_t count, C2Mode c2 = C2Mode::none,
                              SubchannelMode subchannel = SubchannelMode::none) noexcept;

/// Makes SET CD SPEED (BBh). Speeds are in kB/s (one "x" is 176 kB/s). 0xFFFF is the maximum speed.
[[nodiscard]] Cdb set_cd_speed_cdb(std::uint16_t read_kbps, std::uint16_t write_kbps = 0xFFFF) noexcept;

/// Makes START STOP UNIT (1Bh) to open (eject) or close the tray.
[[nodiscard]] Cdb eject_cdb(bool open) noexcept;

/// The identity of a drive from INQUIRY.
struct DriveIdentity {
    int device_type{0};    ///< The peripheral device type. 5 is a CD or DVD drive.
    std::string vendor;    ///< The vendor, for example "PLEXTOR". Spaces at the end are removed.
    std::string product;   ///< The product, for example "DVDR   PX-716A". Spaces at the end are removed.
    std::string revision;  ///< The firmware revision.
};

/// Reads the standard INQUIRY data. It fails with parse when the data has less than 36 bytes.
[[nodiscard]] Result<DriveIdentity> parse_inquiry(std::span<const std::uint8_t> data);

/// The sense data of a failed command.
struct Sense {
    int key{0};   ///< The sense key, 0 to 15. 0 is no sense; 3 is a medium error; 5 is an illegal request.
    int asc{0};   ///< The additional sense code.
    int ascq{0};  ///< The additional sense code qualifier.

    /// Tells if the sense data reports an error. Keys 0 (no sense) and 1 (recovered error) are not errors.
    [[nodiscard]] bool is_error() const noexcept { return key > 1; }
};

/// Reads fixed (70h, 71h) or descriptor (72h, 73h) sense data. It fails with parse for other data.
[[nodiscard]] Result<Sense> parse_sense(std::span<const std::uint8_t> data);

/// Gives the English name of a sense key, for logs.
[[nodiscard]] const char* sense_key_name(int key) noexcept;

/// Converts minutes, seconds and frames to an LBA. MSF 00:02:00 is LBA 0.
[[nodiscard]] constexpr std::int32_t msf_to_lba(int minutes, int seconds, int frames) noexcept {
    return (minutes * 60 + seconds) * sectors_per_second + frames - 150;
}

}  // namespace dc::cd
