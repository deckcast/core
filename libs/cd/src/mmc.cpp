// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/mmc.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>

namespace dc::cd {

namespace {

/// Gives text from a fixed-size field, without spaces and NULs at the end.
std::string field(std::span<const u8> data, usize offset, usize size) {
    std::string out(reinterpret_cast<const char*>(data.data() + offset), size);
    while (!out.empty() && (out.back() == ' ' || out.back() == '\0')) {
        out.pop_back();
    }
    return out;
}

/// Makes a CDB of a size with its operation code.
Cdb make(u8 opcode, usize size) noexcept {
    Cdb cdb;
    cdb.bytes[0] = opcode;
    cdb.size = size;
    return cdb;
}

/// Gives the sub-channel data selection of READ CD (byte 10, bits 2 to 0).
u8 subchannel_selection(SubchannelMode subchannel) noexcept {
    switch (subchannel) {
        case SubchannelMode::raw: return 0x01;
        case SubchannelMode::q: return 0x02;
        case SubchannelMode::rw: return 0x04;
        case SubchannelMode::none: break;
    }
    return 0x00;
}

}  // namespace

/// Gives the number of bytes of each sector that READ CD returns.
usize read_cd_sector_size(C2Mode c2, SubchannelMode subchannel) noexcept {
    usize size = sector_bytes;
    if (c2 == C2Mode::pointers) {
        size += 294;
    } else if (c2 == C2Mode::pointers_and_block) {
        size += 296;
    }
    if (subchannel == SubchannelMode::raw || subchannel == SubchannelMode::rw) {
        size += 96;
    } else if (subchannel == SubchannelMode::q) {
        size += 16;
    }
    return size;
}

/// Makes TEST UNIT READY.
Cdb test_unit_ready_cdb() noexcept {
    return make(0x00, 6);
}

/// Makes INQUIRY.
Cdb inquiry_cdb(u8 allocation) noexcept {
    Cdb cdb = make(0x12, 6);
    cdb.bytes[4] = allocation;
    return cdb;
}

/// Makes REQUEST SENSE.
Cdb request_sense_cdb(u8 allocation) noexcept {
    Cdb cdb = make(0x03, 6);
    cdb.bytes[4] = allocation;
    return cdb;
}

/// Makes READ TOC/PMA/ATIP.
Cdb read_toc_cdb(TocFormat format, bool msf, u8 track, u16 allocation) noexcept {
    Cdb cdb = make(0x43, 10);
    cdb.bytes[1] = msf ? 0x02 : 0x00;
    cdb.bytes[2] = static_cast<u8>(format) & 0x0FU;
    cdb.bytes[6] = track;
    cdb.bytes[7] = static_cast<u8>(allocation >> 8U);
    cdb.bytes[8] = static_cast<u8>(allocation & 0xFFU);
    return cdb;
}

/// Makes READ CD for CD-DA sectors.
Cdb read_cd_cdb(s32 lba, u32 count, C2Mode c2, SubchannelMode subchannel) noexcept {
    Cdb cdb = make(0xBE, 12);
    cdb.bytes[1] = 0x04;  // Expected sector type: CD-DA.
    const auto address = static_cast<u32>(lba);
    cdb.bytes[2] = static_cast<u8>(address >> 24U);
    cdb.bytes[3] = static_cast<u8>(address >> 16U);
    cdb.bytes[4] = static_cast<u8>(address >> 8U);
    cdb.bytes[5] = static_cast<u8>(address);
    cdb.bytes[6] = static_cast<u8>(count >> 16U);
    cdb.bytes[7] = static_cast<u8>(count >> 8U);
    cdb.bytes[8] = static_cast<u8>(count);
    u8 fields = 0x10;  // User data.
    if (c2 == C2Mode::pointers) {
        fields |= 0x02U;
    } else if (c2 == C2Mode::pointers_and_block) {
        fields |= 0x04U;
    }
    cdb.bytes[9] = fields;
    cdb.bytes[10] = subchannel_selection(subchannel);
    return cdb;
}

/// Makes READ CD with expected sector type 0 (all types) and all fields of the sector: sync, all
/// headers, user data, EDC and ECC (F8h). An audio sector gives its 2352 bytes of audio.
Cdb read_cd_raw_cdb(s32 lba, u32 count, SubchannelMode subchannel) noexcept {
    Cdb cdb = read_cd_cdb(lba, count, C2Mode::none, subchannel);
    cdb.bytes[1] = 0x00;  // Expected sector type: all types.
    cdb.bytes[9] = 0xF8;  // Sync, all headers, user data, EDC and ECC.
    return cdb;
}

/// Makes SET CD SPEED.
Cdb set_cd_speed_cdb(u16 read_kbps, u16 write_kbps, Rotation rotation) noexcept {
    Cdb cdb = make(0xBB, 12);
    cdb.bytes[1] = rotation == Rotation::cav ? 0x01 : 0x00;
    cdb.bytes[2] = static_cast<u8>(read_kbps >> 8U);
    cdb.bytes[3] = static_cast<u8>(read_kbps & 0xFFU);
    cdb.bytes[4] = static_cast<u8>(write_kbps >> 8U);
    cdb.bytes[5] = static_cast<u8>(write_kbps & 0xFFU);
    return cdb;
}

/// Makes START STOP UNIT to open or close the tray.
Cdb eject_cdb(bool open) noexcept {
    Cdb cdb = make(0x1B, 6);
    cdb.bytes[4] = open ? 0x02 : 0x03;  // LoEj with Start 0 opens; LoEj with Start 1 closes.
    return cdb;
}

/// Makes MODE SENSE (10) for the current values of a mode page.
Cdb mode_sense10_cdb(u8 page, u16 allocation) noexcept {
    Cdb cdb = make(0x5A, 10);
    cdb.bytes[2] = static_cast<u8>(page & 0x3FU);  // PC 00b: current values.
    cdb.bytes[7] = static_cast<u8>(allocation >> 8U);
    cdb.bytes[8] = static_cast<u8>(allocation & 0xFFU);
    return cdb;
}

/// Makes MODE SELECT (10) with the PF bit.
Cdb mode_select10_cdb(u16 length) noexcept {
    Cdb cdb = make(0x55, 10);
    cdb.bytes[1] = 0x10;  // PF: the pages have the format of the standard.
    cdb.bytes[7] = static_cast<u8>(length >> 8U);
    cdb.bytes[8] = static_cast<u8>(length & 0xFFU);
    return cdb;
}

/// Makes SEND CUE SHEET.
Cdb send_cue_sheet_cdb(u32 length) noexcept {
    Cdb cdb = make(0x5D, 10);
    cdb.bytes[6] = static_cast<u8>((length >> 16U) & 0xFFU);
    cdb.bytes[7] = static_cast<u8>((length >> 8U) & 0xFFU);
    cdb.bytes[8] = static_cast<u8>(length & 0xFFU);
    return cdb;
}

/// Makes WRITE (10).
Cdb write10_cdb(s32 lba, u16 count) noexcept {
    Cdb cdb = make(0x2A, 10);
    const auto address = static_cast<u32>(lba);  // Two's complement for the lead-in.
    cdb.bytes[2] = static_cast<u8>(address >> 24U);
    cdb.bytes[3] = static_cast<u8>((address >> 16U) & 0xFFU);
    cdb.bytes[4] = static_cast<u8>((address >> 8U) & 0xFFU);
    cdb.bytes[5] = static_cast<u8>(address & 0xFFU);
    cdb.bytes[7] = static_cast<u8>(count >> 8U);
    cdb.bytes[8] = static_cast<u8>(count & 0xFFU);
    return cdb;
}

/// Makes READ (10) of data sectors.
Cdb read10_cdb(s32 lba, u16 count) noexcept {
    Cdb cdb = write10_cdb(lba, count);
    cdb.bytes[0] = 0x28;
    return cdb;
}

/// Makes SYNCHRONIZE CACHE.
Cdb synchronize_cache_cdb(bool immediate) noexcept {
    Cdb cdb = make(0x35, 10);
    cdb.bytes[1] = immediate ? 0x02 : 0x00;  // IMMED is bit 1.
    return cdb;
}

/// Makes READ DISC INFORMATION.
Cdb read_disc_information_cdb(u16 allocation) noexcept {
    Cdb cdb = make(0x51, 10);
    cdb.bytes[7] = static_cast<u8>(allocation >> 8U);
    cdb.bytes[8] = static_cast<u8>(allocation & 0xFFU);
    return cdb;
}

/// Makes BLANK.
Cdb blank_cdb(BlankType type, bool immediate) noexcept {
    Cdb cdb = make(0xA1, 12);
    cdb.bytes[1] = static_cast<u8>(static_cast<u8>(type) | (immediate ? 0x10U : 0x00U));
    return cdb;
}

/// Makes READ TRACK INFORMATION.
Cdb read_track_information_cdb(u32 track, u16 allocation) noexcept {
    Cdb cdb = make(0x52, 10);
    cdb.bytes[1] = 0x01;  // Address type 01b: the address is a track number.
    cdb.bytes[2] = static_cast<u8>(track >> 24U);
    cdb.bytes[3] = static_cast<u8>((track >> 16U) & 0xFFU);
    cdb.bytes[4] = static_cast<u8>((track >> 8U) & 0xFFU);
    cdb.bytes[5] = static_cast<u8>(track & 0xFFU);
    cdb.bytes[7] = static_cast<u8>(allocation >> 8U);
    cdb.bytes[8] = static_cast<u8>(allocation & 0xFFU);
    return cdb;
}

/// Makes CLOSE TRACK/SESSION.
Cdb close_track_session_cdb(CloseFunction function, u16 track, bool immediate) noexcept {
    Cdb cdb = make(0x5B, 10);
    cdb.bytes[1] = immediate ? 0x01 : 0x00;  // IMMED is bit 0.
    cdb.bytes[2] = static_cast<u8>(function);
    cdb.bytes[4] = static_cast<u8>(track >> 8U);
    cdb.bytes[5] = static_cast<u8>(track & 0xFFU);
    return cdb;
}

/// Reads READ TRACK INFORMATION data.
Result<TrackInformation> parse_track_information(std::span<const u8> data) {
    if (data.size() < 20) {
        return fail(ErrorCode::parse, "The track information has less than 20 bytes");
    }
    const auto be32 = [&](usize at) {
        return static_cast<s32>((u32{data[at]} << 24U) | (u32{data[at + 1]} << 16U) | (u32{data[at + 2]} << 8U) |
                                data[at + 3]);
    };
    TrackInformation info;
    info.track = data[2];
    info.blank = (data[6] & 0x40U) != 0;
    info.next_writable_valid = (data[7] & 0x01U) != 0;
    info.track_start = be32(8);
    info.next_writable = be32(12);
    info.free_blocks = be32(16);
    if (data.size() >= 28) {
        info.track_size = be32(24);
    }
    return info;
}

/// Reads READ DISC INFORMATION data.
Result<DiscInformation> parse_disc_information(std::span<const u8> data) {
    if (data.size() < 24) {
        return fail(ErrorCode::parse, "The disc information has less than 24 bytes");
    }
    DiscInformation info;
    switch (data[2] & 0x03U) {
        case 0: info.status = DiscStatus::empty; break;
        case 1: info.status = DiscStatus::incomplete; break;
        case 2: info.status = DiscStatus::complete; break;
        default: info.status = DiscStatus::other; break;
    }
    info.erasable = (data[2] & 0x10U) != 0;
    switch ((data[2] >> 2U) & 0x03U) {
        case 0: info.last_session = DiscStatus::empty; break;
        case 1: info.last_session = DiscStatus::incomplete; break;
        case 3: info.last_session = DiscStatus::complete; break;
        default: info.last_session = DiscStatus::other; break;
    }
    info.first_track = data[3];
    info.sessions = data[4] | (data[9] << 8);
    info.last_session_first_track = data[5] | (data[10] << 8);
    info.last_session_last_track = data[6] | (data[11] << 8);
    info.lead_in_start = atip_msf_to_lba(data[17], data[18], data[19]);
    info.last_lead_out = atip_msf_to_lba(data[21], data[22], data[23]);
    info.background_format = data[7] & 0x03U;
    return info;
}

/// Changes a Write Parameters mode page for an audio disc.
Result<void> apply_write_parameters(std::span<u8> page, const WriteParameters& parameters) {
    const bool tao = parameters.write_type == WriteType::track_at_once;
    if (page.size() < (tao ? 48U : 16U) || (page[0] & 0x3FU) != 0x05) {
        return fail(ErrorCode::invalid_argument, "The data is not a Write Parameters mode page");
    }
    page[0] = static_cast<u8>(page[0] & 0x3FU);  // Clear PS; byte 0 bit 6 is reserved.
    // Keep bit 7 (reserved). Clear LS_V (no link size) and set the write type, test write and BUFE.
    auto byte2 = static_cast<u8>((page[2] & 0x80U) | static_cast<u8>(parameters.write_type));
    if (parameters.test_write) {
        byte2 = static_cast<u8>(byte2 | 0x10U);
    }
    if (parameters.underrun_protection) {
        byte2 = static_cast<u8>(byte2 | 0x40U);
    }
    page[2] = byte2;
    page[3] = 0x00;  // Multi-session 00b (no next session), FP 0, Copy 0, track mode 0 (audio, 2 channels).
    page[4] = static_cast<u8>((page[4] & 0xF0U) | (parameters.raw_subchannel_blocks ? 0x03U : 0x00U));
    page[8] = 0x00;  // Session format: CD-DA or CD-ROM.
    if (tao) {
        // The track mode is the control nibble of the Q sub-channel of the track.
        page[3] =
            static_cast<u8>((parameters.pre_emphasis ? 0x01U : 0x00U) | (parameters.copy_permitted ? 0x02U : 0x00U));
        page[14] = 0x00;  // The audio pause length: 150 sectors (2 seconds) before each track.
        page[15] = 150;
        std::fill(page.begin() + 16, page.begin() + 48, u8{0});
        if (!parameters.mcn.empty()) {
            page[16] = 0x80;  // MCVAL.
            std::copy_n(parameters.mcn.begin(), std::min<usize>(parameters.mcn.size(), 13), page.begin() + 17);
        }
        if (!parameters.isrc.empty()) {
            page[32] = 0x80;  // TCVAL.
            std::copy_n(parameters.isrc.begin(), std::min<usize>(parameters.isrc.size(), 12), page.begin() + 33);
        }
    }
    return {};
}

/// Reads the standard INQUIRY data.
Result<DriveIdentity> parse_inquiry(std::span<const u8> data) {
    if (data.size() < 36) {
        return fail(ErrorCode::parse, "The INQUIRY data is shorter than 36 bytes");
    }
    DriveIdentity id;
    id.device_type = data[0] & 0x1F;
    id.vendor = field(data, 8, 8);
    id.product = field(data, 16, 16);
    id.revision = field(data, 32, 4);
    return id;
}

/// Reads fixed or descriptor sense data.
Result<Sense> parse_sense(std::span<const u8> data) {
    if (data.empty()) {
        return fail(ErrorCode::parse, "The sense data is empty");
    }
    const int code = data[0] & 0x7F;
    Sense sense;
    if (code == 0x70 || code == 0x71) {
        if (data.size() < 14) {
            return fail(ErrorCode::parse, "The fixed sense data is shorter than 14 bytes");
        }
        sense.key = data[2] & 0x0F;
        sense.asc = data[12];
        sense.ascq = data[13];
        return sense;
    }
    if (code == 0x72 || code == 0x73) {
        if (data.size() < 4) {
            return fail(ErrorCode::parse, "The descriptor sense data is shorter than 4 bytes");
        }
        sense.key = data[1] & 0x0F;
        sense.asc = data[2];
        sense.ascq = data[3];
        return sense;
    }
    return fail(ErrorCode::parse, "The sense data has an unknown response code");
}

/// Gives the English name of a sense key.
const char* sense_key_name(int key) noexcept {
    static constexpr const char* names[16] = {"no sense",       "recovered error", "not ready",      "medium error",
                                              "hardware error", "illegal request", "unit attention", "data protect",
                                              "blank check",    "vendor specific", "copy aborted",   "aborted command",
                                              "equal",          "volume overflow", "miscompare",     "completed"};
    return key >= 0 && key < 16 ? names[key] : "unknown";
}

/// Changes a Write Parameters mode page for a data track.
Result<void> apply_data_write_parameters(std::span<u8> page, const DataWriteParameters& parameters) {
    if (page.size() < 16U || (page[0] & 0x3FU) != 0x05) {
        return fail(ErrorCode::invalid_argument, "The data is not a Write Parameters mode page");
    }
    page[0] = static_cast<u8>(page[0] & 0x3FU);  // Clear PS; byte 0 bit 6 is reserved.
    auto byte2 = static_cast<u8>((page[2] & 0x80U) | static_cast<u8>(parameters.write_type));
    if (parameters.test_write) {
        byte2 = static_cast<u8>(byte2 | 0x10U);
    }
    if (parameters.underrun_protection) {
        byte2 = static_cast<u8>(byte2 | 0x40U);
    }
    if (parameters.fixed_packets) {
        byte2 = static_cast<u8>(byte2 | 0x20U);  // LS_V: the link size is valid.
    }
    page[2] = byte2;
    // Multi-session (bits 7 and 6), FP (bit 5), Copy 0 and the track mode (bits 3 to 0).
    page[3] = static_cast<u8>((parameters.multisession ? 0xC0U : 0x00U) | (parameters.fixed_packets ? 0x20U : 0x00U) |
                              (parameters.track_mode & 0x0FU));
    page[4] = static_cast<u8>((page[4] & 0xF0U) | 0x08U);  // Data block type 8: Mode 1, 2048 bytes.
    page[5] = parameters.fixed_packets ? 16 : 0;           // The link size.
    page[8] = 0x00;                                        // Session format: CD-DA or CD-ROM.
    const u32 packet = parameters.fixed_packets ? 16U : 0U;
    page[10] = static_cast<u8>(packet >> 24U);
    page[11] = static_cast<u8>((packet >> 16U) & 0xFFU);
    page[12] = static_cast<u8>((packet >> 8U) & 0xFFU);
    page[13] = static_cast<u8>(packet & 0xFFU);
    return {};
}

/// Gives the kind of the media of a profile.
MediaFamily media_family(u16 value) noexcept {
    if (value >= 0x0008 && value <= 0x000A) {
        return MediaFamily::cd;
    }
    if ((value >= 0x0010 && value <= 0x0016) || value == 0x001A || value == 0x001B || value == 0x002A ||
        value == 0x002B) {
        return MediaFamily::dvd;
    }
    if (value >= 0x0040 && value <= 0x0043) {
        return MediaFamily::bd;
    }
    return MediaFamily::none;
}

/// Gives the name of a profile.
const char* profile_name(u16 value) noexcept {
    switch (value) {
        case profile::none: return "No disc";
        case profile::cd_rom: return "CD-ROM";
        case profile::cd_r: return "CD-R";
        case profile::cd_rw: return "CD-RW";
        case profile::dvd_rom: return "DVD-ROM";
        case profile::dvd_r: return "DVD-R";
        case profile::dvd_ram: return "DVD-RAM";
        case profile::dvd_rw_overwrite: return "DVD-RW (restricted overwrite)";
        case profile::dvd_rw_sequential: return "DVD-RW (sequential)";
        case profile::dvd_r_dl: return "DVD-R DL";
        case profile::dvd_r_dl_jump: return "DVD-R DL (layer jump)";
        case profile::dvd_plus_rw: return "DVD+RW";
        case profile::dvd_plus_r: return "DVD+R";
        case profile::dvd_plus_rw_dl: return "DVD+RW DL";
        case profile::dvd_plus_r_dl: return "DVD+R DL";
        case profile::bd_rom: return "BD-ROM";
        case profile::bd_r_sequential: return "BD-R";
        case profile::bd_r_random: return "BD-R (random recording)";
        case profile::bd_re: return "BD-RE";
        default: return "Unknown media";
    }
}

/// Makes GET CONFIGURATION with RT 10b.
Cdb get_configuration_cdb(u16 feature, u16 allocation) noexcept {
    Cdb cdb = make(0x46, 10);
    cdb.bytes[1] = 0x02;  // RT 10b: the header and the feature of the number.
    cdb.bytes[2] = static_cast<u8>(feature >> 8U);
    cdb.bytes[3] = static_cast<u8>(feature & 0xFFU);
    cdb.bytes[7] = static_cast<u8>(allocation >> 8U);
    cdb.bytes[8] = static_cast<u8>(allocation & 0xFFU);
    return cdb;
}

/// Reads the current profile from the feature header.
Result<u16> parse_current_profile(std::span<const u8> data) {
    if (data.size() < 8) {
        return fail(ErrorCode::parse, "The configuration has less than 8 bytes");
    }
    return static_cast<u16>((u16{data[6]} << 8U) | data[7]);
}

/// Makes RESERVE TRACK with a size in sectors.
Cdb reserve_track_cdb(u32 sectors) noexcept {
    Cdb cdb = make(0x53, 10);
    cdb.bytes[5] = static_cast<u8>(sectors >> 24U);
    cdb.bytes[6] = static_cast<u8>((sectors >> 16U) & 0xFFU);
    cdb.bytes[7] = static_cast<u8>((sectors >> 8U) & 0xFFU);
    cdb.bytes[8] = static_cast<u8>(sectors & 0xFFU);
    return cdb;
}

/// Makes FORMAT UNIT with FmtData.
Cdb format_unit_cdb() noexcept {
    Cdb cdb = make(0x04, 6);
    cdb.bytes[1] = 0x11;  // FmtData, and format code 001b.
    return cdb;
}

/// Makes the parameter list of FORMAT UNIT.
std::vector<u8> format_unit_list(u8 format_type, u32 blocks, bool immediate) {
    std::vector<u8> list(12, 0);
    list[1] = immediate ? 0x02 : 0x00;  // IMMED.
    list[3] = 8;                        // The length of the format descriptor.
    list[4] = static_cast<u8>(blocks >> 24U);
    list[5] = static_cast<u8>((blocks >> 16U) & 0xFFU);
    list[6] = static_cast<u8>((blocks >> 8U) & 0xFFU);
    list[7] = static_cast<u8>(blocks & 0xFFU);
    list[8] = static_cast<u8>(format_type << 2U);  // The format type is in bits 7 to 2.
    return list;
}

/// Makes READ DISC STRUCTURE for DVD media.
Cdb read_disc_structure_cdb(u8 format, u8 layer, u16 allocation) noexcept {
    Cdb cdb = make(0xAD, 12);
    cdb.bytes[6] = layer;
    cdb.bytes[7] = format;
    cdb.bytes[8] = static_cast<u8>(allocation >> 8U);
    cdb.bytes[9] = static_cast<u8>(allocation & 0xFFU);
    return cdb;
}

/// Makes SEND DISC STRUCTURE for DVD media.
Cdb send_disc_structure_cdb(u8 format, u16 length) noexcept {
    Cdb cdb = make(0xBF, 12);
    cdb.bytes[7] = format;
    cdb.bytes[8] = static_cast<u8>(length >> 8U);
    cdb.bytes[9] = static_cast<u8>(length & 0xFFU);
    return cdb;
}

namespace {

/// Reads a big-endian 32-bit value.
u32 be32(std::span<const u8> data, usize at) noexcept {
    return (u32{data[at]} << 24U) | (u32{data[at + 1]} << 16U) | (u32{data[at + 2]} << 8U) | data[at + 3];
}

}  // namespace

/// Reads the physical format of a DVD layer.
Result<PhysicalFormat> parse_physical_format(std::span<const u8> data) {
    if (data.size() < 20) {
        return fail(ErrorCode::parse, "The physical format has less than 20 bytes");
    }
    PhysicalFormat format;
    format.book_type = data[4] >> 4U;
    format.layers = ((data[6] >> 5U) & 0x03U) + 1;
    format.opposite_track = (data[6] & 0x10U) != 0;
    format.start_psn = be32(data, 8) & 0x00FFFFFFU;
    format.end_psn = be32(data, 12) & 0x00FFFFFFU;
    format.end_psn_layer0 = be32(data, 16) & 0x00FFFFFFU;
    return format;
}

/// Reads the layer boundary of a recordable dual-layer DVD.
Result<LayerBoundary> parse_layer_boundary(std::span<const u8> data) {
    if (data.size() < 12) {
        return fail(ErrorCode::parse, "The layer boundary has less than 12 bytes");
    }
    LayerBoundary boundary;
    boundary.init_status = (data[4] & 0x80U) != 0;
    boundary.l0_capacity = be32(data, 8);
    return boundary;
}

/// Makes the parameter list of SEND DISC STRUCTURE format 20h.
std::vector<u8> layer_boundary_list(u32 l0_capacity) {
    std::vector<u8> list(12, 0);
    list[1] = 10;  // The data length after bytes 0 and 1.
    list[8] = static_cast<u8>(l0_capacity >> 24U);
    list[9] = static_cast<u8>((l0_capacity >> 16U) & 0xFFU);
    list[10] = static_cast<u8>((l0_capacity >> 8U) & 0xFFU);
    list[11] = static_cast<u8>(l0_capacity & 0xFFU);
    return list;
}

/// Tells if a profile takes a layer break.
bool takes_layer_break(u16 value) noexcept {
    return value == profile::dvd_r_dl || value == profile::dvd_r_dl_jump || value == profile::dvd_plus_r_dl;
}

}  // namespace dc::cd
