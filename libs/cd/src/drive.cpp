// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/drive.hpp>

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/types.hpp>

#include <cstdio>
#include <string>

namespace dc::cd {

namespace {

/// Gives a sentence for a refused command, with its sense data.
std::string refused(const char* command, const ScsiStatus& status) {
    char text[160];
    std::snprintf(text, sizeof text, "The drive refused %s: %s (ASC %02Xh, ASCQ %02Xh)", command,
                  sense_key_name(status.sense.key), static_cast<unsigned>(status.sense.asc),
                  static_cast<unsigned>(status.sense.ascq));
    return text;
}

/// Gives the error code for sense data: no disc is not_found, a medium error is io, others are unsupported or io.
ErrorCode code_for(const Sense& sense) noexcept {
    if (sense.key == 2 && sense.asc == 0x3A) {
        return ErrorCode::not_found;  // Medium not present.
    }
    if (sense.key == 5) {
        return ErrorCode::unsupported;  // Illegal request: the drive does not support the command or field.
    }
    if (sense.key == 2 || sense.key == 6) {
        return ErrorCode::conflict;  // Not ready or unit attention: a retry can succeed.
    }
    return ErrorCode::io;
}

/// Gives the name of a command for messages.
const char* command_name(u8 opcode) noexcept {
    switch (opcode) {
        case 0x00: return "TEST UNIT READY";
        case 0x12: return "INQUIRY";
        case 0x1B: return "START STOP UNIT";
        case 0x25: return "READ CAPACITY";
        case 0x43: return "READ TOC";
        case 0xBB: return "SET CD SPEED";
        case 0xBE: return "READ CD";
        case 0x2A: return "WRITE (10)";
        case 0x35: return "SYNCHRONIZE CACHE";
        case 0x51: return "READ DISC INFORMATION";
        case 0x55: return "MODE SELECT (10)";
        case 0x5A: return "MODE SENSE (10)";
        case 0x5D: return "SEND CUE SHEET";
        case 0xA1: return "BLANK";
        default: return "the command";
    }
}

}  // namespace

/// Opens a drive by its device name.
Result<Drive> Drive::open(const std::string& device) {
    auto transport = open_scsi_transport(device);
    if (!transport.ok()) {
        return transport.error();
    }
    return Drive(std::move(transport).value());
}

/// Sends a command and turns a refused command into an error.
Result<ScsiStatus> Drive::run(const Cdb& cdb, std::span<u8> data, DataDirection direction,
                              std::chrono::milliseconds timeout) {
    auto status = transport_->execute(cdb, data, direction, timeout);
    if (!status.ok()) {
        return status.error();
    }
    if (!status.value().good()) {
        last_sense_ = status.value().sense;
        return fail(code_for(status.value().sense), refused(command_name(cdb.bytes[0]), status.value()));
    }
    return status;
}

/// Gives the vendor, product and firmware revision.
Result<DriveIdentity> Drive::identity() {
    std::vector<u8> data(96);
    auto status = run(inquiry_cdb(96), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_inquiry(data);
}

/// Tells if the drive has a disc and is ready.
Result<void> Drive::ready() {
    auto status = run(test_unit_ready_cdb(), {}, DataDirection::none);
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Reads a TOC response of a format.
Result<std::vector<u8>> Drive::toc_response(TocFormat format, u8 track) {
    std::vector<u8> header(4);
    auto first = run(read_toc_cdb(format, false, track, 4), header, DataDirection::from_device);
    if (!first.ok()) {
        return first.error();
    }
    const usize length = ((usize{header[0]} << 8U) | header[1]) + 2U;
    if (length <= 4) {
        return fail(ErrorCode::not_found, "The drive gave an empty TOC response");
    }
    std::vector<u8> data(length);
    auto whole = run(read_toc_cdb(format, false, track, static_cast<u16>(length)), data, DataDirection::from_device);
    if (!whole.ok()) {
        return whole.error();
    }
    return data;
}

/// Reads the TOC (format 0).
Result<Toc> Drive::read_toc() {
    auto data = toc_response(TocFormat::toc, 1);
    if (!data.ok()) {
        return data.error();
    }
    return parse_toc(data.value());
}

/// Reads the session information (format 1).
Result<SessionInfo> Drive::read_session_info() {
    auto data = toc_response(TocFormat::session, 0);
    if (!data.ok()) {
        return data.error();
    }
    return parse_session_info(data.value());
}

/// Reads the full TOC (format 2).
Result<Toc> Drive::read_full_toc() {
    auto data = toc_response(TocFormat::full_toc, 1);
    if (!data.ok()) {
        return data.error();
    }
    return parse_full_toc(data.value());
}

/// Reads the full TOC when the drive gives it, otherwise format 0.
Result<Toc> Drive::read_best_toc() {
    auto full = read_full_toc();
    if (full.ok()) {
        return full;
    }
    return read_toc();
}

/// Reads the CD-TEXT.
Result<CdText> Drive::read_cd_text() {
    auto data = toc_response(TocFormat::cd_text, 0);
    if (!data.ok()) {
        if (data.error().code == ErrorCode::unsupported) {
            return fail(ErrorCode::not_found, "The disc has no CD-TEXT");
        }
        return data.error();
    }
    return parse_cd_text(data.value());
}

/// Reads audio sectors with READ CD.
Result<void> Drive::read_audio(s32 lba, u32 count, C2Mode c2, SubchannelMode subchannel, std::span<u8> buffer) {
    const usize needed = count * read_cd_sector_size(c2, subchannel);
    if (buffer.size() < needed) {
        return fail(ErrorCode::invalid_argument, "The buffer is too small for the sectors");
    }
    // About 1 s for each 10 sectors, at least 10 s: a damaged disc can take long.
    const auto timeout = std::chrono::milliseconds(10000 + 100 * static_cast<s64>(count));
    auto status =
        run(read_cd_cdb(lba, count, c2, subchannel), buffer.first(needed), DataDirection::from_device, timeout);
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Runs READ CD for all sector types, with the same timeout as read_audio.
Result<void> Drive::read_raw(s32 lba, u32 count, SubchannelMode subchannel, std::span<u8> buffer) {
    const usize needed = count * read_cd_sector_size(C2Mode::none, subchannel);
    if (buffer.size() < needed) {
        return fail(ErrorCode::invalid_argument, "The buffer is too small for the sectors");
    }
    const auto timeout = std::chrono::milliseconds(10000 + 100 * static_cast<s64>(count));
    auto status =
        run(read_cd_raw_cdb(lba, count, subchannel), buffer.first(needed), DataDirection::from_device, timeout);
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Reads data sectors with READ (10).
Result<void> Drive::read_data(s32 lba, u16 count, std::span<u8> buffer) {
    const usize needed = usize{count} * 2048U;
    if (buffer.size() < needed) {
        return fail(ErrorCode::invalid_argument, "The buffer is too small for the sectors");
    }
    const auto timeout = std::chrono::milliseconds(10000 + 100 * static_cast<s64>(count));
    auto status = run(read10_cdb(lba, count), buffer.first(needed), DataDirection::from_device, timeout);
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Reads the last LBA with READ CAPACITY and adds one.
Result<s32> Drive::read_capacity() {
    std::vector<u8> data(8);
    auto status = run(read_capacity_cdb(), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    const u32 last = endian::be32(data.data());
    if (last >= 0x7FFFFFFFU) {
        return fail(ErrorCode::parse, "The drive gave a capacity that is too large");
    }
    return static_cast<s32>(last + 1);
}

/// Reads the disc information.
Result<DiscInformation> Drive::read_disc_information() {
    std::vector<u8> data(34);
    auto status = run(read_disc_information_cdb(34), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_disc_information(data);
}

/// Reads the current profile from the feature header of GET CONFIGURATION.
Result<u16> Drive::current_profile() {
    std::vector<u8> data(8);
    auto status = run(get_configuration_cdb(0, static_cast<u16>(data.size())), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_current_profile(data);
}

/// Reads the physical format of a DVD layer.
Result<PhysicalFormat> Drive::read_physical_format(u8 layer) {
    std::vector<u8> data(2052);
    auto status = run(read_disc_structure_cdb(disc_structure::physical_format, layer, static_cast<u16>(data.size())),
                      data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_physical_format(data);
}

/// Reads the layer boundary of a recordable dual-layer DVD.
Result<LayerBoundary> Drive::read_layer_boundary() {
    std::vector<u8> data(12);
    auto status = run(read_disc_structure_cdb(disc_structure::layer_boundary, 0, static_cast<u16>(data.size())), data,
                      DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_layer_boundary(data);
}

/// Sets the layer break of a blank recordable dual-layer DVD.
Result<void> Drive::set_layer_break(u32 l0_sectors) {
    auto list = layer_boundary_list(l0_sectors);
    auto status = run(send_disc_structure_cdb(disc_structure::layer_boundary, static_cast<u16>(list.size())), list,
                      DataDirection::to_device, std::chrono::seconds(60));
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Sets the read speed.
Result<void> Drive::set_speed(u16 read_kbps) {
    auto status = run(set_cd_speed_cdb(read_kbps), {}, DataDirection::none);
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Sends SET CD SPEED with the rotation control.
Result<void> Drive::set_speed(u16 read_kbps, Rotation rotation) {
    auto status = run(set_cd_speed_cdb(read_kbps, 0xFFFF, rotation), {}, DataDirection::none);
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Opens or closes the tray.
Result<void> Drive::eject(bool open) {
    auto status = run(eject_cdb(open), {}, DataDirection::none, std::chrono::seconds(60));
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

}  // namespace dc::cd
