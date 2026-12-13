// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/drive_tools.hpp>

#include "burn_internal.hpp"

#include <bit>
#include <chrono>

namespace dc::cd {

namespace {

/// The key format of REPORT KEY for the RPC state of a drive.
constexpr u8 rpc_state_format = 0x08;

/// The key format of SEND KEY that sets the region of an RPC Phase II drive.
constexpr u8 set_region_format = 0x06;

/// Makes a CDB of an opcode and a length, with zero bytes.
Cdb make_cdb(u8 opcode, usize size) noexcept {
    Cdb cdb;
    cdb.bytes[0] = opcode;
    cdb.size = size;
    return cdb;
}

/// Puts a 16-bit allocation or parameter length in big-endian order at a byte of a CDB.
void put16(Cdb& cdb, usize at, u16 value) noexcept {
    cdb.bytes[at] = static_cast<u8>(value >> 8U);
    cdb.bytes[at + 1] = static_cast<u8>(value & 0xFFU);
}

/// Reads a big-endian 16-bit value.
u16 be16(std::span<const u8> data, usize at) noexcept {
    return static_cast<u16>((u16{data[at]} << 8U) | data[at + 1]);
}

/// Reads a big-endian 32-bit value.
u32 be32(std::span<const u8> data, usize at) noexcept {
    return (u32{data[at]} << 24U) | (u32{data[at + 1]} << 16U) | (u32{data[at + 2]} << 8U) | data[at + 3];
}

/// Reads a big-endian 24-bit value.
u32 be24(std::span<const u8> data, usize at) noexcept {
    return (u32{data[at]} << 16U) | (u32{data[at + 1]} << 8U) | data[at + 2];
}

/// Tells if a bit of a byte is set.
bool bit(u8 value, unsigned n) noexcept {
    return ((value >> n) & 1U) != 0;
}

/// Sends a command without data and turns the status into a result.
Result<void> simple(Drive& drive, const Cdb& cdb, std::chrono::milliseconds timeout = std::chrono::seconds(30)) {
    auto status = drive.run(cdb, {}, DataDirection::none, timeout);
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

}  // namespace

/// Makes REZERO UNIT.
Cdb rezero_unit_cdb() noexcept {
    return make_cdb(0x01, 6);
}

/// Makes PREVENT ALLOW MEDIUM REMOVAL.
Cdb prevent_allow_medium_removal_cdb(bool prevent) noexcept {
    Cdb cdb = make_cdb(0x1E, 6);
    cdb.bytes[4] = prevent ? 0x01 : 0x00;
    return cdb;
}

/// Makes GET CONFIGURATION with RT 00b.
Cdb get_all_features_cdb(u16 feature, u16 allocation) noexcept {
    Cdb cdb = make_cdb(0x46, 10);
    put16(cdb, 2, feature);
    put16(cdb, 7, allocation);
    return cdb;
}

/// Makes REPORT KEY with key class 0.
Cdb report_key_cdb(u8 key_format, u16 allocation) noexcept {
    Cdb cdb = make_cdb(0xA4, 12);
    put16(cdb, 8, allocation);
    cdb.bytes[10] = static_cast<u8>(key_format & 0x3FU);
    return cdb;
}

/// Makes SEND KEY with key class 0.
Cdb send_key_cdb(u8 key_format, u16 length) noexcept {
    Cdb cdb = make_cdb(0xA3, 12);
    put16(cdb, 8, length);
    cdb.bytes[10] = static_cast<u8>(key_format & 0x3FU);
    return cdb;
}

/// Makes READ FORMAT CAPACITIES.
Cdb read_format_capacities_cdb(u16 allocation) noexcept {
    Cdb cdb = make_cdb(0x23, 10);
    put16(cdb, 7, allocation);
    return cdb;
}

/// Finds feature 0000h after the feature header and reads its profile descriptors.
Result<std::vector<DriveProfile>> parse_profile_list(std::span<const u8> data) {
    if (data.size() < 12) {
        return fail(ErrorCode::parse, "The configuration has no profile list");
    }
    const usize end = std::min<usize>(data.size(), usize{be32(data, 0)} + 4);
    for (usize at = 8; at + 4 <= end;) {
        const u16 feature = be16(data, at);
        const usize length = data[at + 3];
        if (at + 4 + length > end) {
            break;
        }
        if (feature == 0x0000) {
            std::vector<DriveProfile> profiles;
            for (usize p = at + 4; p + 4 <= at + 4 + length; p += 4) {
                profiles.push_back({be16(data, p), bit(data[p + 2], 0)});
            }
            return profiles;
        }
        at += 4 + length;
    }
    return fail(ErrorCode::parse, "The configuration has no profile list");
}

/// Finds page 2Ah after the mode header and the block descriptors, and reads its bits.
Result<DriveCapabilities> parse_capabilities(std::span<const u8> data) {
    if (data.size() < 8) {
        return fail(ErrorCode::parse, "The mode data has no header");
    }
    const usize at = 8 + be16(data, 6);
    if (at + 22 > data.size() || (data[at] & 0x3FU) != 0x2A) {
        return fail(ErrorCode::parse, "The mode data has no capabilities page");
    }
    const usize length = std::min<usize>(usize{data[at + 1]} + 2, data.size() - at);
    if (length < 22) {
        return fail(ErrorCode::parse, "The capabilities page is too short");
    }
    const auto page = data.subspan(at, length);
    DriveCapabilities c;
    c.read_cd_r = bit(page[2], 0);
    c.read_cd_rw = bit(page[2], 1);
    c.read_dvd_rom = bit(page[2], 3);
    c.read_dvd_r = bit(page[2], 4);
    c.read_dvd_ram = bit(page[2], 5);
    c.write_cd_r = bit(page[3], 0);
    c.write_cd_rw = bit(page[3], 1);
    c.test_write = bit(page[3], 2);
    c.write_dvd_r = bit(page[3], 4);
    c.write_dvd_ram = bit(page[3], 5);
    c.multisession = bit(page[4], 6);
    c.cd_da_commands = bit(page[5], 0);
    c.accurate_stream = bit(page[5], 1);
    c.rw_subchannel = bit(page[5], 2);
    c.rw_deinterleaved = bit(page[5], 3);
    c.c2_pointers = bit(page[5], 4);
    c.reads_isrc = bit(page[5], 5);
    c.reads_upc = bit(page[5], 6);
    c.lockable = bit(page[6], 0);
    c.locked = bit(page[6], 1);
    c.ejectable = bit(page[6], 3);
    c.loading_mechanism = page[6] >> 5U;
    c.buffer_kb = be16(page, 12);
    c.write_speed_kbps = length >= 30 ? be16(page, 28) : be16(page, 20);
    if (length >= 32) {
        const usize count = be16(page, 30);
        for (usize i = 0; i < count && 32 + 4 * i + 4 <= length; ++i) {
            c.write_speeds.push_back(be16(page, 32 + 4 * i + 2));
        }
    }
    return c;
}

/// Gives the region of a mask with one clear bit.
int RegionState::region() const noexcept {
    const auto allowed = static_cast<u8>(~region_mask);
    if (std::popcount(allowed) != 1) {
        return 0;
    }
    return std::countr_zero(allowed) + 1;
}

/// Reads the RPC state.
Result<RegionState> parse_region_state(std::span<const u8> data) {
    if (data.size() < 8) {
        return fail(ErrorCode::parse, "The region state has less than 8 bytes");
    }
    RegionState state;
    state.type = data[4] >> 6U;
    state.vendor_resets = (data[4] >> 3U) & 0x07U;
    state.user_changes = data[4] & 0x07U;
    state.region_mask = data[5];
    state.rpc2 = data[6] == 0x01;
    return state;
}

/// Makes the parameter list of SEND KEY key format 06h.
std::vector<u8> region_list(int region) {
    std::vector<u8> list(8, 0);
    list[1] = 6;
    list[4] = static_cast<u8>(~(1U << static_cast<unsigned>(region - 1)) & 0xFFU);
    return list;
}

/// Reads the current capacity and the formattable capacities.
Result<FormatCapacities> parse_format_capacities(std::span<const u8> data) {
    if (data.size() < 12) {
        return fail(ErrorCode::parse, "The format capacities have less than 12 bytes");
    }
    FormatCapacities result;
    result.current_blocks = be32(data, 4);
    result.descriptor_type = data[8] & 0x03U;
    const usize end = std::min<usize>(data.size(), usize{data[3]} + 4);
    for (usize at = 12; at + 8 <= end; at += 8) {
        result.formats.push_back({be32(data, at), static_cast<u8>(data[at + 4] >> 2U), be24(data, at + 5)});
    }
    return result;
}

/// Sends REZERO UNIT.
Result<void> rezero(Drive& drive) {
    return simple(drive, rezero_unit_cdb(), std::chrono::seconds(60));
}

/// Sends PREVENT ALLOW MEDIUM REMOVAL.
Result<void> lock_tray(Drive& drive, bool lock) {
    return simple(drive, prevent_allow_medium_removal_cdb(lock));
}

/// Sends SYNCHRONIZE CACHE and waits.
Result<void> synchronize_cache(Drive& drive, const BurnOptions& options) {
    return detail::sync_and_wait(drive, options);
}

/// Sends CLOSE TRACK/SESSION with the function of the target and waits.
Result<void> close_disc(Drive& drive, CloseTarget target, u16 track, const BurnOptions& options) {
    CloseFunction function = CloseFunction::session;
    if (target == CloseTarget::track) {
        function = CloseFunction::track;
    } else if (target == CloseTarget::disc) {
        auto current = drive.current_profile();
        if (!current.ok()) {
            return current.error();
        }
        if (current.value() == profile::dvd_plus_r || current.value() == profile::dvd_plus_r_dl) {
            function = CloseFunction::finalize_minimal;
        } else if (current.value() == profile::bd_r_sequential) {
            function = CloseFunction::finalize;
        }
    }
    auto closed = drive.run(close_track_session_cdb(function, target == CloseTarget::track ? track : 0, true), {},
                            DataDirection::none, std::chrono::seconds(120));
    if (!closed.ok() && !detail::busy(drive.last_sense())) {
        return closed.error();
    }
    return detail::wait_until_ready(drive, options);
}

/// Reads the profile list.
Result<std::vector<DriveProfile>> read_profiles(Drive& drive) {
    std::vector<u8> data(8 + 4 + 4 * 64);
    auto status = drive.run(get_all_features_cdb(0, static_cast<u16>(data.size())), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_profile_list(data);
}

/// Reads mode page 2Ah.
Result<DriveCapabilities> read_capabilities(Drive& drive) {
    std::vector<u8> data(8 + 255);
    auto status = drive.run(mode_sense10_cdb(0x2A, static_cast<u16>(data.size())), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_capabilities(data);
}

/// Reads the RPC state.
Result<RegionState> read_region(Drive& drive) {
    std::vector<u8> data(8);
    auto status =
        drive.run(report_key_cdb(rpc_state_format, static_cast<u16>(data.size())), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_region_state(data);
}

/// Checks the region and the changes that are left, then sends SEND KEY.
Result<void> set_region(Drive& drive, int region) {
    if (region < 1 || region > 8) {
        return fail(ErrorCode::invalid_argument, "The region must be from 1 to 8");
    }
    auto state = read_region(drive);
    if (!state.ok()) {
        return state.error();
    }
    if (!state.value().rpc2) {
        return fail(ErrorCode::unsupported, "The drive does not keep a region (no RPC Phase II)");
    }
    if (state.value().user_changes == 0) {
        return fail(ErrorCode::conflict, "The drive has no region changes left");
    }
    auto list = region_list(region);
    auto status = drive.run(send_key_cdb(set_region_format, static_cast<u16>(list.size())), list,
                            DataDirection::to_device, std::chrono::seconds(60));
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Reads READ FORMAT CAPACITIES.
Result<FormatCapacities> read_format_capacities(Drive& drive) {
    std::vector<u8> data(4 + 8 + 8 * 32);
    auto status =
        drive.run(read_format_capacities_cdb(static_cast<u16>(data.size())), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_format_capacities(data);
}

/// Formats a BD-RE with the first capacity of the format type.
Result<void> format_bd_re(Drive& drive, BdFormat format, const BurnOptions& options) {
    auto current = drive.current_profile();
    if (!current.ok()) {
        return current.error();
    }
    if (current.value() != profile::bd_re) {
        return fail(ErrorCode::unsupported, "Only a BD-RE can be formatted here");
    }
    auto capacities = read_format_capacities(drive);
    if (!capacities.ok()) {
        return capacities.error();
    }
    const u8 type = format == BdFormat::spare ? 0x30 : 0x31;
    const FormatCapacity* chosen = nullptr;
    for (const auto& c : capacities.value().formats) {
        if (c.format_type == type) {
            chosen = &c;
            break;
        }
    }
    if (chosen == nullptr) {
        return fail(ErrorCode::unsupported, "The drive does not offer this format of the BD-RE");
    }
    // Subtype (bits 1 and 0 of the type byte) of format type 30h: quick reformat or quick certification.
    const u8 subtype = type == 0x30 ? (capacities.value().descriptor_type == 2 ? 0x00 : 0x03) : 0x00;
    std::vector<u8> list = format_unit_list(type, chosen->blocks, true);
    list[8] = static_cast<u8>((type << 2U) | subtype);
    list[9] = static_cast<u8>((chosen->parameter >> 16U) & 0xFFU);
    list[10] = static_cast<u8>((chosen->parameter >> 8U) & 0xFFU);
    list[11] = static_cast<u8>(chosen->parameter & 0xFFU);
    auto formatted = drive.run(format_unit_cdb(), list, DataDirection::to_device, std::chrono::seconds(120));
    if (!formatted.ok() && !detail::busy(drive.last_sense())) {
        return formatted.error();
    }
    return detail::wait_until_ready(drive, options);
}

/// Gives the name of a loading mechanism.
const char* loading_mechanism_name(int mechanism) noexcept {
    switch (mechanism) {
        case 0: return "Caddy";
        case 1: return "Tray";
        case 2: return "Pop-up";
        case 4: return "Changer (single disc)";
        case 5: return "Changer (cartridge)";
        default: return "Unknown";
    }
}

}  // namespace dc::cd
