// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/mmc.hpp>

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

}  // namespace

/// Gives the number of bytes of each sector that READ CD returns.
std::size_t read_cd_sector_size(C2Mode c2, SubchannelMode subchannel) noexcept {
    std::size_t size = sector_bytes;
    if (c2 == C2Mode::pointers) {
        size += 294;
    } else if (c2 == C2Mode::pointers_and_block) {
        size += 296;
    }
    if (subchannel == SubchannelMode::raw) {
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
    if (subchannel == SubchannelMode::raw) {
        cdb.bytes[10] = 0x01;
    } else if (subchannel == SubchannelMode::q) {
        cdb.bytes[10] = 0x02;
    }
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
