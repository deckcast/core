// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Drive tools: the commands that a user sends to a drive outside of a read or a write. They lock the
/// tray, seek to the start of the disc, close a track, a session or the disc, list the profiles and the
/// capabilities of the drive, read and set the DVD region of an RPC Phase II drive, and format a BD-RE.
/// The commands follow the public MMC and SPC specifications of T10.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/mmc.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::cd {

/// Makes REZERO UNIT (01h): the drive seeks to the start of the disc.
[[nodiscard]] Cdb rezero_unit_cdb() noexcept;

/// Makes PREVENT ALLOW MEDIUM REMOVAL (1Eh). With prevent, the eject button of the drive does not open the tray.
[[nodiscard]] Cdb prevent_allow_medium_removal_cdb(bool prevent) noexcept;

/// Makes GET CONFIGURATION (46h) with RT 00b from a feature: all features from that feature. Feature 0
/// is the profile list.
[[nodiscard]] Cdb get_all_features_cdb(u16 feature, u16 allocation) noexcept;

/// Makes REPORT KEY (A4h) with key class 0 and a key format, with AGID 0.
[[nodiscard]] Cdb report_key_cdb(u8 key_format, u16 allocation) noexcept;

/// Makes SEND KEY (A3h) with key class 0 and a key format, for a parameter list of a length.
[[nodiscard]] Cdb send_key_cdb(u8 key_format, u16 length) noexcept;

/// Makes READ FORMAT CAPACITIES (23h).
[[nodiscard]] Cdb read_format_capacities_cdb(u16 allocation) noexcept;

/// One profile of the profile list of a drive.
struct DriveProfile {
    u16 number{profile::none};  ///< The profile, for example profile::dvd_plus_r.
    bool current{false};        ///< The disc in the drive has this profile.
};

/// Reads the profile list (feature 0000h) from GET CONFIGURATION data: the feature header, then the
/// features. It fails with parse when the data has no feature 0000h or its descriptors are cut.
[[nodiscard]] Result<std::vector<DriveProfile>> parse_profile_list(std::span<const u8> data);

/// The values of the CD/DVD Capabilities and Mechanical Status mode page (2Ah).
struct DriveCapabilities {
    bool read_cd_r{false};          ///< Reads CD-R media.
    bool read_cd_rw{false};         ///< Reads CD-RW media.
    bool read_dvd_rom{false};       ///< Reads DVD-ROM media.
    bool read_dvd_r{false};         ///< Reads DVD-R media.
    bool read_dvd_ram{false};       ///< Reads DVD-RAM media.
    bool write_cd_r{false};         ///< Writes CD-R media.
    bool write_cd_rw{false};        ///< Writes CD-RW media.
    bool test_write{false};         ///< Does test writes.
    bool write_dvd_r{false};        ///< Writes DVD-R media.
    bool write_dvd_ram{false};      ///< Writes DVD-RAM media.
    bool multisession{false};       ///< Reads multisession CDs.
    bool cd_da_commands{false};     ///< Reads CD-DA sectors with READ CD.
    bool accurate_stream{false};    ///< Continues a CD-DA read at the exact sector after a stop.
    bool rw_subchannel{false};      ///< Gives the R-W sub-channel.
    bool rw_deinterleaved{false};   ///< Gives the R-W sub-channel de-interleaved and corrected.
    bool c2_pointers{false};        ///< Gives C2 error pointers.
    bool reads_isrc{false};         ///< Reads the ISRC of a track.
    bool reads_upc{false};          ///< Reads the catalogue number of a disc.
    bool lockable{false};           ///< PREVENT ALLOW MEDIUM REMOVAL can lock the tray.
    bool locked{false};             ///< The tray is locked now.
    bool ejectable{false};          ///< START STOP UNIT can open the tray.
    int loading_mechanism{0};       ///< 0 caddy, 1 tray, 2 pop-up, 4 or 5 changer, 7 unknown.
    u32 buffer_kb{0};               ///< The size of the buffer in kB.
    u32 write_speed_kbps{0};        ///< The write speed that is set now, in kB/s.
    std::vector<u32> write_speeds;  ///< The write speeds of the disc in the drive, in kB/s, as the drive gives them.
};

/// Reads mode page 2Ah from the data of MODE SENSE (10): the 8-byte header, block descriptors, then
/// the page. It fails with parse when the data has no page 2Ah or the page is shorter than 22 bytes.
[[nodiscard]] Result<DriveCapabilities> parse_capabilities(std::span<const u8> data);

/// The region state of a DVD drive (RPC), from REPORT KEY key format 08h.
struct RegionState {
    int type{0};           ///< 0 no region is set, 1 a region is set, 2 the last change, 3 no more changes.
    int vendor_resets{0};  ///< The resets that the vendor can still do.
    int user_changes{0};   ///< The changes that the user can still do.
    u8 region_mask{0xFF};  ///< A clear bit is a region that the drive plays: bit 0 is region 1.
    bool rpc2{false};      ///< The drive uses RPC Phase II (the region is in the drive).

    /// Gives the region (1 to 8) of the mask, or 0 when the mask has no region or more than one.
    [[nodiscard]] int region() const noexcept;
};

/// Reads REPORT KEY key format 08h data. It fails with parse when the data has less than 8 bytes.
[[nodiscard]] Result<RegionState> parse_region_state(std::span<const u8> data);

/// Makes the parameter list of SEND KEY key format 06h for a region from 1 to 8: the preferred drive
/// region code, a mask in which only the bit of the region is clear.
[[nodiscard]] std::vector<u8> region_list(int region);

/// One capacity of READ FORMAT CAPACITIES.
struct FormatCapacity {
    u32 blocks{0};      ///< The number of blocks.
    u8 format_type{0};  ///< The format type: for example 26h DVD+RW, 30h BD-RE with spare areas, 31h without.
    u32 parameter{0};   ///< The type-dependent parameter (24 bits): the block length or the spare area size.
};

/// The result of READ FORMAT CAPACITIES.
struct FormatCapacities {
    u32 current_blocks{0};                ///< The blocks of the current or the largest capacity.
    int descriptor_type{0};               ///< 1 not formatted, 2 formatted, 3 no disc.
    std::vector<FormatCapacity> formats;  ///< The formats that FORMAT UNIT can use.
};

/// Reads READ FORMAT CAPACITIES data. It fails with parse when the data has less than 12 bytes.
[[nodiscard]] Result<FormatCapacities> parse_format_capacities(std::span<const u8> data);

/// The close of a track, a session or the disc.
enum class CloseTarget {
    track,    ///< CLOSE TRACK of a track.
    session,  ///< CLOSE SESSION: the drive writes the lead-in and the lead-out. More sessions can follow.
    disc,     ///< Close the session and finalize the disc: DVD+R and BD-R get a finalization, others a closed session.
};

/// Seeks to the start of the disc with REZERO UNIT.
[[nodiscard]] Result<void> rezero(Drive& drive);

/// Locks or unlocks the tray with PREVENT ALLOW MEDIUM REMOVAL.
[[nodiscard]] Result<void> lock_tray(Drive& drive, bool lock);

/// Writes the cache of the drive to the disc with SYNCHRONIZE CACHE and waits until the drive is ready.
[[nodiscard]] Result<void> synchronize_cache(Drive& drive, const BurnOptions& options = {});

/// Closes a track (the number), the session or the disc with CLOSE TRACK/SESSION (IMMED) and waits until
/// the drive is ready. For the disc, the current profile gives the close function: 101b on DVD+R and
/// DVD+R DL, 110b on BD-R, else 010b with the Multi-session field already at 00b. It fails with the
/// refusal of the drive, for example for a disc that is already closed.
[[nodiscard]] Result<void> close_disc(Drive& drive, CloseTarget target, u16 track = 0, const BurnOptions& options = {});

/// Reads the profile list of the drive (GET CONFIGURATION, feature 0000h): each kind of media that it knows.
[[nodiscard]] Result<std::vector<DriveProfile>> read_profiles(Drive& drive);

/// Reads the capabilities of the drive (MODE SENSE (10) page 2Ah).
[[nodiscard]] Result<DriveCapabilities> read_capabilities(Drive& drive);

/// Reads the region state of a DVD drive (REPORT KEY key format 08h). Drives without regions refuse it.
[[nodiscard]] Result<RegionState> read_region(Drive& drive);

/// Sets the region of an RPC Phase II DVD drive (SEND KEY key format 06h). Each change uses one of the
/// few changes of the drive; after the last one, the region stays for ever. It fails with
/// invalid_argument for a region that is not 1 to 8, with conflict when the drive has no changes
/// left, and with the refusal of the drive. A disc of the new region must be in some drives.
[[nodiscard]] Result<void> set_region(Drive& drive, int region);

/// Reads the formats of the disc in the drive (READ FORMAT CAPACITIES).
[[nodiscard]] Result<FormatCapacities> read_format_capacities(Drive& drive);

/// The formats of a BD-RE.
enum class BdFormat {
    spare,     ///< Format type 30h with the default spare areas of the drive: the drive replaces bad sectors.
    no_spare,  ///< Format type 31h: no spare areas, the largest capacity, no replacement of bad sectors.
};

/// Formats a BD-RE with FORMAT UNIT (IMMED) and waits until the drive is done. The blocks and the
/// parameter come from the first descriptor of READ FORMAT CAPACITIES with the format type. A disc that
/// is formatted gets subtype 00b (quick reformat), a new disc subtype 11b (quick certification). It
/// fails with unsupported when the disc is not a BD-RE or the drive does not offer the format, and with
/// the refusal of the drive.
[[nodiscard]] Result<void> format_bd_re(Drive& drive, BdFormat format, const BurnOptions& options = {});

/// Gives the name of a loading mechanism of page 2Ah, for example "Tray".
[[nodiscard]] const char* loading_mechanism_name(int mechanism) noexcept;

}  // namespace dc::cd
