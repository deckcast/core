// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/mmc.hpp>

#include <algorithm>

namespace dc::cd {

namespace {

/// Gives text from a fixed-size field, without spaces and NULs at the end.
std::string field(std::span<const std::uint8_t> data, std::size_t offset, std::size_t size) {
    std::string out(reinterpret_cast<const char*>(data.data() + offset), size);
    while (!out.empty() && (out.back() == ' ' || out.back() == '\0')) {
        out.pop_back();
    }
    return out;
}

/// Makes a CDB of a size with its operation code.
Cdb make(std::uint8_t opcode, std::size_t size) noexcept {
    Cdb cdb;
    cdb.bytes[0] = opcode;
    cdb.size = size;
    return cdb;
}

/// Gives the sub-channel data selection of READ CD (byte 10, bits 2 to 0).
std::uint8_t subchannel_selection(SubchannelMode subchannel) noexcept {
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
std::size_t read_cd_sector_size(C2Mode c2, SubchannelMode subchannel) noexcept {
    std::size_t size = sector_bytes;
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
Cdb inquiry_cdb(std::uint8_t allocation) noexcept {
    Cdb cdb = make(0x12, 6);
    cdb.bytes[4] = allocation;
    return cdb;
}

/// Makes REQUEST SENSE.
Cdb request_sense_cdb(std::uint8_t allocation) noexcept {
    Cdb cdb = make(0x03, 6);
    cdb.bytes[4] = allocation;
    return cdb;
}

/// Makes READ TOC/PMA/ATIP.
Cdb read_toc_cdb(TocFormat format, bool msf, std::uint8_t track, std::uint16_t allocation) noexcept {
    Cdb cdb = make(0x43, 10);
    cdb.bytes[1] = msf ? 0x02 : 0x00;
    cdb.bytes[2] = static_cast<std::uint8_t>(format) & 0x0FU;
    cdb.bytes[6] = track;
    cdb.bytes[7] = static_cast<std::uint8_t>(allocation >> 8U);
    cdb.bytes[8] = static_cast<std::uint8_t>(allocation & 0xFFU);
    return cdb;
}

/// Makes READ CD for CD-DA sectors.
Cdb read_cd_cdb(std::int32_t lba, std::uint32_t count, C2Mode c2, SubchannelMode subchannel) noexcept {
    Cdb cdb = make(0xBE, 12);
    cdb.bytes[1] = 0x04;  // Expected sector type: CD-DA.
    const auto address = static_cast<std::uint32_t>(lba);
    cdb.bytes[2] = static_cast<std::uint8_t>(address >> 24U);
    cdb.bytes[3] = static_cast<std::uint8_t>(address >> 16U);
    cdb.bytes[4] = static_cast<std::uint8_t>(address >> 8U);
    cdb.bytes[5] = static_cast<std::uint8_t>(address);
    cdb.bytes[6] = static_cast<std::uint8_t>(count >> 16U);
    cdb.bytes[7] = static_cast<std::uint8_t>(count >> 8U);
    cdb.bytes[8] = static_cast<std::uint8_t>(count);
    std::uint8_t fields = 0x10;  // User data.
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
Cdb read_cd_raw_cdb(std::int32_t lba, std::uint32_t count, SubchannelMode subchannel) noexcept {
    Cdb cdb = read_cd_cdb(lba, count, C2Mode::none, subchannel);
    cdb.bytes[1] = 0x00;  // Expected sector type: all types.
    cdb.bytes[9] = 0xF8;  // Sync, all headers, user data, EDC and ECC.
    return cdb;
}

/// Makes SET CD SPEED.
Cdb set_cd_speed_cdb(std::uint16_t read_kbps, std::uint16_t write_kbps) noexcept {
    Cdb cdb = make(0xBB, 12);
    cdb.bytes[2] = static_cast<std::uint8_t>(read_kbps >> 8U);
    cdb.bytes[3] = static_cast<std::uint8_t>(read_kbps & 0xFFU);
    cdb.bytes[4] = static_cast<std::uint8_t>(write_kbps >> 8U);
    cdb.bytes[5] = static_cast<std::uint8_t>(write_kbps & 0xFFU);
    return cdb;
}

/// Makes START STOP UNIT to open or close the tray.
Cdb eject_cdb(bool open) noexcept {
    Cdb cdb = make(0x1B, 6);
    cdb.bytes[4] = open ? 0x02 : 0x03;  // LoEj with Start 0 opens; LoEj with Start 1 closes.
    return cdb;
}

/// Makes MODE SENSE (10) for the current values of a mode page.
Cdb mode_sense10_cdb(std::uint8_t page, std::uint16_t allocation) noexcept {
    Cdb cdb = make(0x5A, 10);
    cdb.bytes[2] = static_cast<std::uint8_t>(page & 0x3FU);  // PC 00b: current values.
    cdb.bytes[7] = static_cast<std::uint8_t>(allocation >> 8U);
    cdb.bytes[8] = static_cast<std::uint8_t>(allocation & 0xFFU);
    return cdb;
}

/// Makes MODE SELECT (10) with the PF bit.
Cdb mode_select10_cdb(std::uint16_t length) noexcept {
    Cdb cdb = make(0x55, 10);
    cdb.bytes[1] = 0x10;  // PF: the pages have the format of the standard.
    cdb.bytes[7] = static_cast<std::uint8_t>(length >> 8U);
    cdb.bytes[8] = static_cast<std::uint8_t>(length & 0xFFU);
    return cdb;
}

/// Makes SEND CUE SHEET.
Cdb send_cue_sheet_cdb(std::uint32_t length) noexcept {
    Cdb cdb = make(0x5D, 10);
    cdb.bytes[6] = static_cast<std::uint8_t>((length >> 16U) & 0xFFU);
    cdb.bytes[7] = static_cast<std::uint8_t>((length >> 8U) & 0xFFU);
    cdb.bytes[8] = static_cast<std::uint8_t>(length & 0xFFU);
    return cdb;
}

/// Makes WRITE (10).
Cdb write10_cdb(std::int32_t lba, std::uint16_t count) noexcept {
    Cdb cdb = make(0x2A, 10);
    const auto address = static_cast<std::uint32_t>(lba);  // Two's complement for the lead-in.
    cdb.bytes[2] = static_cast<std::uint8_t>(address >> 24U);
    cdb.bytes[3] = static_cast<std::uint8_t>((address >> 16U) & 0xFFU);
    cdb.bytes[4] = static_cast<std::uint8_t>((address >> 8U) & 0xFFU);
    cdb.bytes[5] = static_cast<std::uint8_t>(address & 0xFFU);
    cdb.bytes[7] = static_cast<std::uint8_t>(count >> 8U);
    cdb.bytes[8] = static_cast<std::uint8_t>(count & 0xFFU);
    return cdb;
}

/// Makes SYNCHRONIZE CACHE.
Cdb synchronize_cache_cdb(bool immediate) noexcept {
    Cdb cdb = make(0x35, 10);
    cdb.bytes[1] = immediate ? 0x02 : 0x00;  // IMMED is bit 1.
    return cdb;
}

/// Makes READ DISC INFORMATION.
Cdb read_disc_information_cdb(std::uint16_t allocation) noexcept {
    Cdb cdb = make(0x51, 10);
    cdb.bytes[7] = static_cast<std::uint8_t>(allocation >> 8U);
    cdb.bytes[8] = static_cast<std::uint8_t>(allocation & 0xFFU);
    return cdb;
}

/// Makes BLANK.
Cdb blank_cdb(BlankType type, bool immediate) noexcept {
    Cdb cdb = make(0xA1, 12);
    cdb.bytes[1] = static_cast<std::uint8_t>(static_cast<std::uint8_t>(type) | (immediate ? 0x10U : 0x00U));
    return cdb;
}

/// Makes READ TRACK INFORMATION.
Cdb read_track_information_cdb(std::uint32_t track, std::uint16_t allocation) noexcept {
    Cdb cdb = make(0x52, 10);
    cdb.bytes[1] = 0x01;  // Address type 01b: the address is a track number.
    cdb.bytes[2] = static_cast<std::uint8_t>(track >> 24U);
    cdb.bytes[3] = static_cast<std::uint8_t>((track >> 16U) & 0xFFU);
    cdb.bytes[4] = static_cast<std::uint8_t>((track >> 8U) & 0xFFU);
    cdb.bytes[5] = static_cast<std::uint8_t>(track & 0xFFU);
    cdb.bytes[7] = static_cast<std::uint8_t>(allocation >> 8U);
    cdb.bytes[8] = static_cast<std::uint8_t>(allocation & 0xFFU);
    return cdb;
}

/// Makes CLOSE TRACK/SESSION.
Cdb close_track_session_cdb(CloseFunction function, std::uint16_t track, bool immediate) noexcept {
    Cdb cdb = make(0x5B, 10);
    cdb.bytes[1] = immediate ? 0x01 : 0x00;  // IMMED is bit 0.
    cdb.bytes[2] = static_cast<std::uint8_t>(function);
    cdb.bytes[4] = static_cast<std::uint8_t>(track >> 8U);
    cdb.bytes[5] = static_cast<std::uint8_t>(track & 0xFFU);
    return cdb;
}

/// Reads READ TRACK INFORMATION data.
Result<TrackInformation> parse_track_information(std::span<const std::uint8_t> data) {
    if (data.size() < 20) {
        return fail(ErrorCode::parse, "The track information has less than 20 bytes");
    }
    const auto be32 = [&](std::size_t at) {
        return static_cast<std::int32_t>((std::uint32_t{data[at]} << 24U) | (std::uint32_t{data[at + 1]} << 16U) |
                                         (std::uint32_t{data[at + 2]} << 8U) | data[at + 3]);
    };
    TrackInformation info;
    info.track = data[2];
    info.blank = (data[6] & 0x40U) != 0;
    info.next_writable_valid = (data[7] & 0x01U) != 0;
    info.track_start = be32(8);
    info.next_writable = be32(12);
    info.free_blocks = be32(16);
    return info;
}

/// Reads READ DISC INFORMATION data.
Result<DiscInformation> parse_disc_information(std::span<const std::uint8_t> data) {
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
    info.lead_in_start = atip_msf_to_lba(data[17], data[18], data[19]);
    info.last_lead_out = atip_msf_to_lba(data[21], data[22], data[23]);
    return info;
}

/// Changes a Write Parameters mode page for an audio disc.
Result<void> apply_write_parameters(std::span<std::uint8_t> page, const WriteParameters& parameters) {
    const bool tao = parameters.write_type == WriteType::track_at_once;
    if (page.size() < (tao ? 48U : 16U) || (page[0] & 0x3FU) != 0x05) {
        return fail(ErrorCode::invalid_argument, "The data is not a Write Parameters mode page");
    }
    page[0] = static_cast<std::uint8_t>(page[0] & 0x3FU);  // Clear PS; byte 0 bit 6 is reserved.
    // Keep bit 7 (reserved). Clear LS_V (no link size) and set the write type, test write and BUFE.
    auto byte2 = static_cast<std::uint8_t>((page[2] & 0x80U) | static_cast<std::uint8_t>(parameters.write_type));
    if (parameters.test_write) {
        byte2 = static_cast<std::uint8_t>(byte2 | 0x10U);
    }
    if (parameters.underrun_protection) {
        byte2 = static_cast<std::uint8_t>(byte2 | 0x40U);
    }
    page[2] = byte2;
    page[3] = 0x00;  // Multi-session 00b (no next session), FP 0, Copy 0, track mode 0 (audio, 2 channels).
    page[4] = static_cast<std::uint8_t>((page[4] & 0xF0U) | (parameters.raw_subchannel_blocks ? 0x03U : 0x00U));
    page[8] = 0x00;  // Session format: CD-DA or CD-ROM.
    if (tao) {
        // The track mode is the control nibble of the Q sub-channel of the track.
        page[3] = static_cast<std::uint8_t>((parameters.pre_emphasis ? 0x01U : 0x00U) |
                                            (parameters.copy_permitted ? 0x02U : 0x00U));
        page[14] = 0x00;  // The audio pause length: 150 sectors (2 seconds) before each track.
        page[15] = 150;
        std::fill(page.begin() + 16, page.begin() + 48, std::uint8_t{0});
        if (!parameters.mcn.empty()) {
            page[16] = 0x80;  // MCVAL.
            std::copy_n(parameters.mcn.begin(), std::min<std::size_t>(parameters.mcn.size(), 13), page.begin() + 17);
        }
        if (!parameters.isrc.empty()) {
            page[32] = 0x80;  // TCVAL.
            std::copy_n(parameters.isrc.begin(), std::min<std::size_t>(parameters.isrc.size(), 12), page.begin() + 33);
        }
    }
    return {};
}

/// Reads the standard INQUIRY data.
Result<DriveIdentity> parse_inquiry(std::span<const std::uint8_t> data) {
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
Result<Sense> parse_sense(std::span<const std::uint8_t> data) {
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

}  // namespace dc::cd
