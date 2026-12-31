// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// SCSI Multimedia Commands (MMC) for CD drives: command blocks (CDBs) and the decoding of the
/// INQUIRY and sense data. The commands follow the public MMC and SPC specifications of T10.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace dc::cd {

/// The number of bytes of audio in one CD sector: 588 stereo samples of 16 bits.
inline constexpr usize sector_bytes = 2352;

/// The bytes of one 2048-byte data sector of a DVD, a BD or a data CD.
inline constexpr usize data_sector_bytes = 2048;

/// The number of stereo samples in one CD sector.
inline constexpr usize samples_per_sector = 588;

/// The number of sectors in one second of CD audio.
inline constexpr s32 sectors_per_second = 75;

/// A SCSI command block. MMC commands use 6, 10 or 12 bytes; size gives the used length.
struct Cdb {
    std::array<u8, 16> bytes{};  ///< The command bytes. Bytes after size are zero.
    usize size{0};               ///< The length of the command, in bytes.

    /// Gives the used bytes.
    [[nodiscard]] std::span<const u8> view() const noexcept { return {bytes.data(), size}; }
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
[[nodiscard]] usize read_cd_sector_size(C2Mode c2, SubchannelMode subchannel) noexcept;

/// Makes TEST UNIT READY (00h): it tells if the drive has a disc and is ready.
[[nodiscard]] Cdb test_unit_ready_cdb() noexcept;

/// Makes INQUIRY (12h) for the standard data, with an allocation length of up to 255 bytes.
[[nodiscard]] Cdb inquiry_cdb(u8 allocation = 96) noexcept;

/// Makes REQUEST SENSE (03h).
[[nodiscard]] Cdb request_sense_cdb(u8 allocation = 18) noexcept;

/// The response formats of READ TOC/PMA/ATIP.
enum class TocFormat : u8 {
    toc = 0x0,       ///< The track descriptors of all sessions (formatted TOC).
    session = 0x1,   ///< The first track of the last session.
    full_toc = 0x2,  ///< The raw TOC entries (Q sub-channel of the lead-in) of all sessions.
    cd_text = 0x5,   ///< The CD-TEXT packs of the lead-in.
};

/// Makes READ TOC/PMA/ATIP (43h). With msf, addresses are minutes, seconds and frames; otherwise LBA.
/// The track is the first track (or session, for full_toc) of the response.
[[nodiscard]] Cdb read_toc_cdb(TocFormat format, bool msf, u8 track, u16 allocation) noexcept;

/// Makes READ CD (BEh) for CD-DA sectors: the audio, then the C2 data, then the sub-channel data.
[[nodiscard]] Cdb read_cd_cdb(s32 lba, u32 count, C2Mode c2 = C2Mode::none,
                              SubchannelMode subchannel = SubchannelMode::none) noexcept;

/// Makes READ CD (BEh) for sectors of all types (audio, Mode 1, Mode 2 and CD-i): the 2352 bytes of
/// each sector as on the disc (for a data sector: sync, header, sub-header, user data, EDC and ECC),
/// then the sub-channel data. Disc images (BIN files) use this form.
[[nodiscard]] Cdb read_cd_raw_cdb(s32 lba, u32 count, SubchannelMode subchannel = SubchannelMode::none) noexcept;

/// How the disc turns: at a constant linear velocity (the data rate is the same at all radii) or at a constant
/// angular velocity (the disc turns at the same speed at all radii).
enum class Rotation : u8 {
    clv,  ///< Constant linear velocity (the default of the drive).
    cav,  ///< Constant angular velocity.
};

/// Makes SET CD SPEED (BBh). Speeds are in kB/s (one "x" is 176 kB/s). 0xFFFF is the maximum speed. The rotation
/// control is in bits 0 and 1 of byte 1 (MMC-3); a drive that does not know it keeps its own rotation.
[[nodiscard]] Cdb set_cd_speed_cdb(u16 read_kbps, u16 write_kbps = 0xFFFF, Rotation rotation = Rotation::clv) noexcept;

/// Makes START STOP UNIT (1Bh) to open (eject) or close the tray.
[[nodiscard]] Cdb eject_cdb(bool open) noexcept;

/// Makes MODE SENSE (10) (5Ah) for the current values of a mode page.
[[nodiscard]] Cdb mode_sense10_cdb(u8 page, u16 allocation) noexcept;

/// Makes MODE SELECT (10) (55h) with the PF bit, for a parameter list of a length.
[[nodiscard]] Cdb mode_select10_cdb(u16 length) noexcept;

/// Makes SEND CUE SHEET (5Dh) for a cue sheet of a length in bytes (24 bits).
[[nodiscard]] Cdb send_cue_sheet_cdb(u32 length) noexcept;

/// Makes WRITE (10) (2Ah) of count sectors from an LBA. The LBA can be negative (the lead-in).
[[nodiscard]] Cdb write10_cdb(s32 lba, u16 count) noexcept;

/// Makes READ (10) (28h) of count data sectors (2048 bytes each) from an LBA.
[[nodiscard]] Cdb read10_cdb(s32 lba, u16 count) noexcept;

/// Makes READ CAPACITY (25h). The answer has 8 bytes: the last LBA and the size of a sector.
[[nodiscard]] Cdb read_capacity_cdb() noexcept;

/// Makes SYNCHRONIZE CACHE (35h). With immediate, the drive returns before the cache is written.
[[nodiscard]] Cdb synchronize_cache_cdb(bool immediate) noexcept;

/// Makes READ DISC INFORMATION (51h).
[[nodiscard]] Cdb read_disc_information_cdb(u16 allocation = 34) noexcept;

/// The blanking types of BLANK.
enum class BlankType : u8 {
    full = 0x0,     ///< Erase the whole disc. This takes as long as a write of the whole disc.
    minimal = 0x1,  ///< Erase the PMA, the lead-in and the pregap of the first track. This takes about a minute.
};

/// Makes BLANK (A1h) for a CD-RW. With immediate, the drive returns at once and erases in the background.
[[nodiscard]] Cdb blank_cdb(BlankType type, bool immediate) noexcept;

/// The track number of READ TRACK INFORMATION for the invisible track: the next track to write.
inline constexpr u32 invisible_track = 0xFF;

/// Makes READ TRACK INFORMATION (52h) with address type 01b (a track number in bytes 2 to 5).
[[nodiscard]] Cdb read_track_information_cdb(u32 track, u16 allocation = 36) noexcept;

/// The close functions of CLOSE TRACK/SESSION.
enum class CloseFunction : u8 {
    track = 0x1,             ///< Close a track.
    session = 0x2,           ///< Close the session: the drive writes the lead-in and the lead-out.
    finalize_minimal = 0x5,  ///< DVD+R: close the session and finalize the disc with the minimal radius.
    finalize = 0x6,          ///< BD-R: close the session and finalize the disc.
};

/// Makes CLOSE TRACK/SESSION (5Bh). With immediate, the drive returns at once and closes in the background.
[[nodiscard]] Cdb close_track_session_cdb(CloseFunction function, u16 track, bool immediate) noexcept;

/// The identity of a drive from INQUIRY.
struct DriveIdentity {
    int device_type{0};    ///< The peripheral device type. 5 is a CD or DVD drive.
    std::string vendor;    ///< The vendor, for example "PLEXTOR". Spaces at the end are removed.
    std::string product;   ///< The product, for example "DVDR   PX-716A". Spaces at the end are removed.
    std::string revision;  ///< The firmware revision.
};

/// Reads the standard INQUIRY data. It fails with parse when the data has less than 36 bytes.
[[nodiscard]] Result<DriveIdentity> parse_inquiry(std::span<const u8> data);

/// The sense data of a failed command.
struct Sense {
    int key{0};   ///< The sense key, 0 to 15. 0 is no sense; 3 is a medium error; 5 is an illegal request.
    int asc{0};   ///< The additional sense code.
    int ascq{0};  ///< The additional sense code qualifier.

    /// Tells if the sense data reports an error. Keys 0 (no sense) and 1 (recovered error) are not errors.
    [[nodiscard]] bool is_error() const noexcept { return key > 1; }
};

/// Reads fixed (70h, 71h) or descriptor (72h, 73h) sense data. It fails with parse for other data.
[[nodiscard]] Result<Sense> parse_sense(std::span<const u8> data);

/// Gives the English name of a sense key, for logs.
[[nodiscard]] const char* sense_key_name(int key) noexcept;

/// Converts minutes, seconds and frames to an LBA. MSF 00:02:00 is LBA 0.
[[nodiscard]] constexpr s32 msf_to_lba(int minutes, int seconds, int frames) noexcept {
    return (minutes * 60 + seconds) * sectors_per_second + frames - 150;
}

/// Converts minutes, seconds and frames from the ATIP or READ DISC INFORMATION to an LBA. Minutes from
/// 90 to 99 are before LBA 0, in the lead-in area of the disc.
[[nodiscard]] constexpr s32 atip_msf_to_lba(int minutes, int seconds, int frames) noexcept {
    const s32 raw = (minutes * 60 + seconds) * sectors_per_second + frames;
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
    DiscStatus status{DiscStatus::other};        ///< The status of the disc.
    bool erasable{false};                        ///< True for a CD-RW.
    s32 lead_in_start{0};                        ///< The first LBA of the lead-in of the next session (a negative LBA).
    s32 last_lead_out{0};                        ///< The last LBA where the lead-out can start: the capacity.
    DiscStatus last_session{DiscStatus::other};  ///< The state of the last session: empty, incomplete or complete.
    int sessions{0};                             ///< The number of sessions, with an open or empty last session.
    int first_track{0};                          ///< The number of the first track on the disc.
    int last_session_first_track{0};             ///< The number of the first track in the last session.
    int last_session_last_track{0};              ///< The number of the last track in the last session.
    int background_format{0};  ///< BG format status: 0 not formatted, 1 stopped, 2 in progress, 3 done (DVD+RW).
};

/// Reads READ DISC INFORMATION data. It fails with parse when the data has less than 24 bytes.
[[nodiscard]] Result<DiscInformation> parse_disc_information(std::span<const u8> data);

/// The result of READ TRACK INFORMATION.
struct TrackInformation {
    int track{0};                     ///< The track number (the low byte).
    bool blank{false};                ///< The track has no data.
    bool next_writable_valid{false};  ///< NWA_V: next_writable is valid.
    s32 track_start{0};               ///< The first LBA of the track.
    s32 next_writable{0};             ///< The next writable address (NWA).
    s32 free_blocks{0};               ///< The sectors that can still be written in the track.
    s32 track_size{0};                ///< The size of the track in sectors (28 bytes or more), or 0.
};

/// Reads READ TRACK INFORMATION data. It fails with parse when the data has less than 20 bytes.
[[nodiscard]] Result<TrackInformation> parse_track_information(std::span<const u8> data);

/// The write types of the Write Parameters mode page.
enum class WriteType : u8 {
    incremental = 0x0,      ///< Packet or incremental writing (DVD-R and DVD-RW sequential).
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
[[nodiscard]] Result<void> apply_write_parameters(std::span<u8> page, const WriteParameters& parameters);

/// The values that a data writer sets in the Write Parameters mode page (05h).
struct DataWriteParameters {
    WriteType write_type{WriteType::track_at_once};  ///< The write type.
    bool test_write{false};                          ///< Simulate: the laser stays at read power.
    bool underrun_protection{true};                  ///< BUFE: the drive stops and continues when its buffer is empty.
    bool multisession{false};   ///< Multi-session 11b: the disc stays appendable. 00b: the disc is closed.
    u8 track_mode{4};           ///< The track mode: 4 for a CD data track, 5 for DVD-R and DVD-RW.
    bool fixed_packets{false};  ///< Incremental DVD: LS_V with a link size of 16, FP, and packets of 16 sectors.
};

/// Changes a Write Parameters mode page (05h, from byte 0 of the page) for a data track: write type,
/// test write, BUFE, multi-session, track mode, data block type 8 (Mode 1, 2048 bytes), session
/// format 00h, and for fixed packets the link size (byte 5) and the packet size (bytes 10 to 13). The
/// other bytes stay as the drive gave them. It fails with invalid_argument when the page is not page
/// 05h or has less than 16 bytes.
[[nodiscard]] Result<void> apply_data_write_parameters(std::span<u8> page, const DataWriteParameters& parameters);

/// The media profiles of GET CONFIGURATION that Dub knows (MMC-6, Table 92).
namespace profile {
inline constexpr u16 none = 0x0000;               ///< No disc.
inline constexpr u16 cd_rom = 0x0008;             ///< CD-ROM.
inline constexpr u16 cd_r = 0x0009;               ///< CD-R.
inline constexpr u16 cd_rw = 0x000A;              ///< CD-RW.
inline constexpr u16 dvd_rom = 0x0010;            ///< DVD-ROM.
inline constexpr u16 dvd_r = 0x0011;              ///< DVD-R sequential recording.
inline constexpr u16 dvd_ram = 0x0012;            ///< DVD-RAM.
inline constexpr u16 dvd_rw_overwrite = 0x0013;   ///< DVD-RW restricted overwrite.
inline constexpr u16 dvd_rw_sequential = 0x0014;  ///< DVD-RW sequential recording.
inline constexpr u16 dvd_r_dl = 0x0015;           ///< DVD-R dual layer sequential recording.
inline constexpr u16 dvd_r_dl_jump = 0x0016;      ///< DVD-R dual layer jump recording.
inline constexpr u16 dvd_plus_rw = 0x001A;        ///< DVD+RW.
inline constexpr u16 dvd_plus_r = 0x001B;         ///< DVD+R.
inline constexpr u16 dvd_plus_rw_dl = 0x002A;     ///< DVD+RW dual layer.
inline constexpr u16 dvd_plus_r_dl = 0x002B;      ///< DVD+R dual layer.
inline constexpr u16 bd_rom = 0x0040;             ///< BD-ROM.
inline constexpr u16 bd_r_sequential = 0x0041;    ///< BD-R sequential recording mode (SRM).
inline constexpr u16 bd_r_random = 0x0042;        ///< BD-R random recording mode (RRM).
inline constexpr u16 bd_re = 0x0043;              ///< BD-RE.
}  // namespace profile

/// The kinds of media.
enum class MediaFamily {
    none,  ///< No disc, or a profile that Dub does not know.
    cd,    ///< CD-ROM, CD-R and CD-RW.
    dvd,   ///< All DVD profiles.
    bd,    ///< All BD profiles.
};

/// Gives the kind of the media of a profile.
[[nodiscard]] MediaFamily media_family(u16 value) noexcept;

/// Gives the name of a profile for logs and the window, for example "DVD+R DL". An unknown profile
/// gives "Unknown media".
[[nodiscard]] const char* profile_name(u16 value) noexcept;

/// Makes GET CONFIGURATION (46h) with RT 10b: the feature header and the one feature of the number.
/// The header gives the current profile.
[[nodiscard]] Cdb get_configuration_cdb(u16 feature, u16 allocation) noexcept;

/// Reads the current profile from the feature header of GET CONFIGURATION (bytes 6 and 7). It fails
/// with parse when the data has less than 8 bytes.
[[nodiscard]] Result<u16> parse_current_profile(std::span<const u8> data);

/// Makes RESERVE TRACK (53h) with RMZ 0 and ARSV 0: the size of the next track in sectors.
[[nodiscard]] Cdb reserve_track_cdb(u32 sectors) noexcept;

/// Makes FORMAT UNIT (04h) with FmtData: a parameter list of 12 bytes follows (see format_unit_list()).
[[nodiscard]] Cdb format_unit_cdb() noexcept;

/// Makes the parameter list of FORMAT UNIT: the format list header (with IMMED) and one format
/// descriptor with the number of blocks and the format type (for example 26h, the background format
/// of a DVD+RW, with 0xFFFFFFFF blocks).
[[nodiscard]] std::vector<u8> format_unit_list(u8 format_type, u32 blocks, bool immediate);

/// The format codes of READ DISC STRUCTURE and SEND DISC STRUCTURE for DVD media (media type 0).
namespace disc_structure {
inline constexpr u8 physical_format = 0x00;  ///< The physical format of one layer (ECMA-267 lead-in data).
inline constexpr u8 layer_boundary = 0x20;   ///< The layer boundary of a DVD-R DL or DVD+R DL: the L0 capacity.
}  // namespace disc_structure

/// Makes READ DISC STRUCTURE (ADh) for DVD media: a format code, the layer, and an allocation length.
[[nodiscard]] Cdb read_disc_structure_cdb(u8 format, u8 layer, u16 allocation) noexcept;

/// Makes SEND DISC STRUCTURE (BFh) for DVD media: a format code and the length of the parameter list.
[[nodiscard]] Cdb send_disc_structure_cdb(u8 format, u16 length) noexcept;

/// The physical format of a DVD layer, from READ DISC STRUCTURE format 00h.
struct PhysicalFormat {
    int book_type{0};            ///< The book type: 0 DVD-ROM, 1 DVD-RAM, 2 DVD-R, 3 DVD-RW, 9 DVD+RW, 10 DVD+R,
                                 ///< 13 DVD+RW DL, 14 DVD+R DL.
    int layers{1};               ///< The number of layers: 1 or 2.
    bool opposite_track{false};  ///< True for opposite track path (OTP), false for parallel track path (PTP).
    u32 start_psn{0};            ///< The first physical sector number of the data area (30000h on most discs).
    u32 end_psn{0};              ///< The last physical sector number of the data area.
    u32 end_psn_layer0{0};       ///< The last physical sector number of layer 0 (dual-layer discs only).

    /// Gives the number of sectors of layer 0: the layer break of a dual-layer OTP disc, or 0.
    [[nodiscard]] s32 layer0_sectors() const noexcept {
        if (layers < 2 || !opposite_track || end_psn_layer0 < start_psn) {
            return 0;
        }
        return static_cast<s32>(end_psn_layer0 - start_psn + 1);
    }
};

/// Reads READ DISC STRUCTURE format 00h data (4-byte header, then the physical format). It fails with
/// parse when the data has less than 20 bytes.
[[nodiscard]] Result<PhysicalFormat> parse_physical_format(std::span<const u8> data);

/// The layer boundary of a recordable dual-layer DVD, from READ DISC STRUCTURE format 20h.
struct LayerBoundary {
    bool init_status{false};  ///< The INIT STATUS bit (byte 4, bit 7) as the drive gives it.
    u32 l0_capacity{0};       ///< The L0 data area capacity in sectors: the layer break.
};

/// Reads READ DISC STRUCTURE format 20h data. It fails with parse when the data has less than 12 bytes.
[[nodiscard]] Result<LayerBoundary> parse_layer_boundary(std::span<const u8> data);

/// Makes the parameter list of SEND DISC STRUCTURE format 20h: 12 bytes with the L0 data area
/// capacity in bytes 8 to 11.
[[nodiscard]] std::vector<u8> layer_boundary_list(u32 l0_capacity);

/// Tells if a profile is a recordable dual-layer DVD that takes a layer break (DVD-R DL and DVD+R DL).
[[nodiscard]] bool takes_layer_break(u16 value) noexcept;

}  // namespace dc::cd
