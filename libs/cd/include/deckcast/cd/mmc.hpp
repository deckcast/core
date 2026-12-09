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
    rw,    ///< 96 bytes: the R to W sub-channels, de-interleaved and corrected by the drive (selection 100b).
           ///< Not all drives support it. Bits 7 and 6 of each byte are 0.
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

/// Makes READ CD (BEh) for sectors of all types (audio, Mode 1, Mode 2 and CD-i): the 2352 bytes of
/// each sector as on the disc (for a data sector: sync, header, sub-header, user data, EDC and ECC),
/// then the sub-channel data. Disc images (BIN files) use this form.
[[nodiscard]] Cdb read_cd_raw_cdb(std::int32_t lba, std::uint32_t count,
                                  SubchannelMode subchannel = SubchannelMode::none) noexcept;

/// Makes SET CD SPEED (BBh). Speeds are in kB/s (one "x" is 176 kB/s). 0xFFFF is the maximum speed.
[[nodiscard]] Cdb set_cd_speed_cdb(std::uint16_t read_kbps, std::uint16_t write_kbps = 0xFFFF) noexcept;

/// Makes START STOP UNIT (1Bh) to open (eject) or close the tray.
[[nodiscard]] Cdb eject_cdb(bool open) noexcept;

/// Makes MODE SENSE (10) (5Ah) for the current values of a mode page.
[[nodiscard]] Cdb mode_sense10_cdb(std::uint8_t page, std::uint16_t allocation) noexcept;

/// Makes MODE SELECT (10) (55h) with the PF bit, for a parameter list of a length.
[[nodiscard]] Cdb mode_select10_cdb(std::uint16_t length) noexcept;

/// Makes SEND CUE SHEET (5Dh) for a cue sheet of a length in bytes (24 bits).
[[nodiscard]] Cdb send_cue_sheet_cdb(std::uint32_t length) noexcept;

/// Makes WRITE (10) (2Ah) of count sectors from an LBA. The LBA can be negative (the lead-in).
[[nodiscard]] Cdb write10_cdb(std::int32_t lba, std::uint16_t count) noexcept;

/// Makes SYNCHRONIZE CACHE (35h). With immediate, the drive returns before the cache is written.
[[nodiscard]] Cdb synchronize_cache_cdb(bool immediate) noexcept;

/// Makes READ DISC INFORMATION (51h).
[[nodiscard]] Cdb read_disc_information_cdb(std::uint16_t allocation = 34) noexcept;

/// The blanking types of BLANK.
enum class BlankType : std::uint8_t {
    full = 0x0,     ///< Erase the whole disc. This takes as long as a write of the whole disc.
    minimal = 0x1,  ///< Erase the PMA, the lead-in and the pregap of the first track. This takes about a minute.
};

/// Makes BLANK (A1h) for a CD-RW. With immediate, the drive returns at once and erases in the background.
[[nodiscard]] Cdb blank_cdb(BlankType type, bool immediate) noexcept;

/// The track number of READ TRACK INFORMATION for the invisible track: the next track to write.
inline constexpr std::uint32_t invisible_track = 0xFF;

/// Makes READ TRACK INFORMATION (52h) with address type 01b (a track number in bytes 2 to 5).
[[nodiscard]] Cdb read_track_information_cdb(std::uint32_t track, std::uint16_t allocation = 36) noexcept;

/// The close functions of CLOSE TRACK/SESSION.
enum class CloseFunction : std::uint8_t {
    track = 0x1,    ///< Close a track.
    session = 0x2,  ///< Close the session: the drive writes the lead-in and the lead-out.
};

/// Makes CLOSE TRACK/SESSION (5Bh). With immediate, the drive returns at once and closes in the background.
[[nodiscard]] Cdb close_track_session_cdb(CloseFunction function, std::uint16_t track, bool immediate) noexcept;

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

/// Converts minutes, seconds and frames from the ATIP or READ DISC INFORMATION to an LBA. Minutes from
/// 90 to 99 are before LBA 0, in the lead-in area of the disc.
[[nodiscard]] constexpr std::int32_t atip_msf_to_lba(int minutes, int seconds, int frames) noexcept {
    const std::int32_t raw = (minutes * 60 + seconds) * sectors_per_second + frames;
    return minutes >= 90 ? raw - 450150 : raw - 150;
}

/// The status of a disc, from READ DISC INFORMATION.
enum class DiscStatus {
    empty,       ///< A blank disc.
    incomplete,  ///< A disc that has an open session: more data can be added.
    complete,    ///< A closed disc.
    other,       ///< A disc that cannot be written, or an unknown status.
};

/// The result of READ DISC INFORMATION for a CD.
struct DiscInformation {
    DiscStatus status{DiscStatus::other};  ///< The status of the disc.
    bool erasable{false};                  ///< True for a CD-RW.
    std::int32_t lead_in_start{0};         ///< The first LBA of the lead-in of the next session (a negative LBA).
    std::int32_t last_lead_out{0};         ///< The last LBA where the lead-out can start: the capacity.
};

/// Reads READ DISC INFORMATION data. It fails with parse when the data has less than 24 bytes.
[[nodiscard]] Result<DiscInformation> parse_disc_information(std::span<const std::uint8_t> data);

/// The result of READ TRACK INFORMATION.
struct TrackInformation {
    int track{0};                     ///< The track number (the low byte).
    bool blank{false};                ///< The track has no data.
    bool next_writable_valid{false};  ///< NWA_V: next_writable is valid.
    std::int32_t track_start{0};      ///< The first LBA of the track.
    std::int32_t next_writable{0};    ///< The next writable address (NWA).
    std::int32_t free_blocks{0};      ///< The sectors that can still be written in the track.
};

/// Reads READ TRACK INFORMATION data. It fails with parse when the data has less than 20 bytes.
[[nodiscard]] Result<TrackInformation> parse_track_information(std::span<const std::uint8_t> data);

/// The write types of the Write Parameters mode page.
enum class WriteType : std::uint8_t {
    track_at_once = 0x1,    ///< Track at once (TAO).
    session_at_once = 0x2,  ///< Session at once (SAO), also known as disc at once (DAO).
};

/// The values that a writer sets in the Write Parameters mode page (05h).
struct WriteParameters {
    WriteType write_type{WriteType::session_at_once};  ///< The write type.
    bool test_write{false};                            ///< Simulate: the laser stays at read power.
    bool underrun_protection{true};     ///< BUFE: the drive stops and continues when its buffer is empty.
    bool raw_subchannel_blocks{false};  ///< Data block type 3 (2448 bytes), which the CD-TEXT lead-in needs.
    bool pre_emphasis{false};           ///< Track mode bit 0: the audio has pre-emphasis. For track at once.
    bool copy_permitted{false};         ///< Track mode bit 1: digital copy permitted. For track at once.
    std::string mcn;                    ///< The catalogue number (13 digits), or empty. For track at once.
    std::string isrc;                   ///< The ISRC of the track (12 characters), or empty. For track at once.
};

/// Changes a Write Parameters mode page (05h, from byte 0 of the page) for an audio disc: write type,
/// test write, BUFE, no next session, audio track mode, data block type and session format 00h. For
/// track at once, it also sets the control bits of the track in the track mode, the audio pause
/// length (150 sectors, bytes 14 and 15), the catalogue number (bytes 16 to 31, MCVAL 80h) and the
/// ISRC (bytes 32 to 47, TCVAL 80h). The other bytes stay as the drive gave them. It fails with
/// invalid_argument when the page is not page 05h or has less than 16 bytes (48 bytes for track at once).
[[nodiscard]] Result<void> apply_write_parameters(std::span<std::uint8_t> page, const WriteParameters& parameters);

}  // namespace dc::cd
