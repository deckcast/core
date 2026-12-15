// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/netmd.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

// Opcodes of the MiniDisc subunit.
constexpr u8 op_read_info_block = 0x06;
constexpr u8 op_write_info_block = 0x07;
constexpr u8 op_open_descriptor = 0x08;
constexpr u8 op_read_descriptor = 0x09;
constexpr u8 op_erase = 0x40;
constexpr u8 op_combine = 0x41;
constexpr u8 op_move = 0x43;
constexpr u8 op_search = 0x50;
constexpr u8 op_eject = 0xC1;
constexpr u8 op_play = 0xC3;
constexpr u8 op_stop = 0xC5;

// The frame header: ctype, subunit and opcode.
constexpr usize header_size = 3;

// The operands of a title read or write that come before the data.
constexpr usize title_operands = 16;

// The bytes at the start of the data of the first title reply. Bytes 4 and 5 give the total size.
constexpr usize title_data_header = 6;

// The longest title that the device keeps (as in SonicStage).
constexpr usize max_title_bytes = 0x701;

/// The NetMD models of the SonicStage 4.3 driver files.
constexpr NetmdModel models[] = {
    {sony_vendor_id, 0x0075, "MZ-N1"},           {sony_vendor_id, 0x0080, "LAM-1"},
    {sony_vendor_id, 0x0084, "MZ-N505"},         {sony_vendor_id, 0x0085, "MZ-S1"},
    {sony_vendor_id, 0x0086, "MZ-N707"},         {sony_vendor_id, 0x00C6, "MZ-N10"},
    {sony_vendor_id, 0x00C7, "MZ-N910"},         {sony_vendor_id, 0x00C8, "MZ-N710/NF810"},
    {sony_vendor_id, 0x00C9, "MZ-N510/NF610"},   {sony_vendor_id, 0x00CA, "MZ-NE410"},
    {sony_vendor_id, 0x00EB, "MZ-NE810/NE910"},  {sony_vendor_id, 0x0101, "LAM-10"},
    {sony_vendor_id, 0x0113, "AM-NX1"},          {sony_vendor_id, 0x014C, "AM-NX9"},
    {sony_vendor_id, 0x017E, "MZ-NH1"},          {sony_vendor_id, 0x0180, "MZ-NH3D"},
    {sony_vendor_id, 0x0182, "MZ-NH900"},        {sony_vendor_id, 0x0184, "MZ-NH700/NH800"},
    {sony_vendor_id, 0x0186, "MZ-NH600/NH600D"}, {sony_vendor_id, 0x0188, "MZ-N920"},
    {sony_vendor_id, 0x018A, "LAM-3"},           {sony_vendor_id, 0x01E9, "MZ-DH10P"},
    {sony_vendor_id, 0x0219, "MZ-RH10"},         {sony_vendor_id, 0x021B, "MZ-RH910"},
    {sony_vendor_id, 0x021D, "CMT-AH10"},        {sony_vendor_id, 0x022C, "CMT-AH10"},
    {sony_vendor_id, 0x023C, "DS-HMD1"},         {sony_vendor_id, 0x0286, "MZ-RH1"},
};

/// Appends a big-endian u16.
void put_u16(std::vector<u8>& out, u32 value) {
    out.push_back(static_cast<u8>(value >> 8));
    out.push_back(static_cast<u8>(value & 0xFF));
}

/// Reads a big-endian u16 at offset.
u16 get_u16(std::span<const u8> data, usize offset) {
    return static_cast<u16>(data[offset] << 8 | data[offset + 1]);
}

/// Converts a BCD byte to a number.
s32 from_bcd(u8 value) {
    return (value >> 4) * 10 + (value & 0x0F);
}

/// Makes a frame of a track action: FF, a byte, 00, then "20 10 01" and the track.
std::vector<u8> track_action_frame(u8 opcode, u8 kind, s32 track) {
    std::vector<u8> operands{0xFF, kind, 0x00, 0x20, 0x10, 0x01};
    put_u16(operands, static_cast<u32>(track));
    return make_frame(Ctype::control, opcode, operands);
}

/// Gives a byte as two hexadecimal digits.
std::string hex_byte(u8 value) {
    constexpr char digits[] = "0123456789ABCDEF";
    return {digits[value >> 4], digits[value & 0x0F]};
}

/// Makes the error of a reply status that is not a success.
Error status_error(u8 status, u8 opcode) {
    if (status == static_cast<u8>(Response::not_implemented)) {
        return fail(ErrorCode::unsupported,
                    "The device does not know the command with opcode " + hex_byte(opcode) + ".");
    }
    if (status == static_cast<u8>(Response::rejected)) {
        return fail(ErrorCode::conflict, "The device refused the command with opcode " + hex_byte(opcode) + ".");
    }
    return fail(ErrorCode::parse, "The device gave the status " + hex_byte(status) + " to the command with opcode " +
                                      hex_byte(opcode) + ".");
}

}  // namespace

/// Gives the NetMD models that DeckCast knows.
std::span<const NetmdModel> netmd_models() noexcept {
    return models;
}

/// Gives the model of a USB device, or nullptr when it is not a known NetMD device.
const NetmdModel* find_netmd_model(u16 vendor_id, u16 product_id) noexcept {
    for (const NetmdModel& model : models) {
        if (model.vendor_id == vendor_id && model.product_id == product_id) {
            return &model;
        }
    }
    return nullptr;
}

/// Makes a frame: ctype, the MiniDisc subunit, the opcode and the operands.
std::vector<u8> make_frame(Ctype ctype, u8 opcode, std::span<const u8> operands) {
    std::vector<u8> frame{static_cast<u8>(ctype), minidisc_subunit, opcode};
    frame.insert(frame.end(), operands.begin(), operands.end());
    return frame;
}

/// Makes the frame that opens or closes a descriptor.
std::vector<u8> open_descriptor_frame(u16 descriptor_id, DescriptorAction action) {
    std::vector<u8> operands;
    put_u16(operands, descriptor_id);
    operands.push_back(static_cast<u8>(action));
    operands.push_back(0x00);
    return make_frame(Ctype::control, op_open_descriptor, operands);
}

/// Makes the frame that reads a title.
std::vector<u8> read_title_frame(u16 descriptor_id, s32 track, u16 length, u16 offset) {
    std::vector<u8> operands{0x02, 0x20};
    put_u16(operands, descriptor_id);
    put_u16(operands, static_cast<u32>(track));
    operands.insert(operands.end(), {0x30, 0x00, 0x0A, 0x00, 0xFF, 0x00});
    put_u16(operands, length);
    put_u16(operands, offset);
    return make_frame(Ctype::control, op_read_info_block, operands);
}

/// Makes the frame that writes a title.
std::vector<u8> write_title_frame(u16 descriptor_id, s32 track, std::string_view title, u16 old_length) {
    std::vector<u8> operands{0x02, 0x20};
    put_u16(operands, descriptor_id);
    put_u16(operands, static_cast<u32>(track));
    operands.insert(operands.end(), {0x30, 0x00, 0x0A, 0x00, 0x50, 0x00});
    put_u16(operands, static_cast<u32>(title.size()));
    put_u16(operands, 0);
    put_u16(operands, old_length);
    operands.insert(operands.end(), title.begin(), title.end());
    return make_frame(Ctype::control, op_write_info_block, operands);
}

/// Makes the frame that reads the track count.
std::vector<u8> track_count_frame() {
    constexpr u8 operands[] = {0x02, 0x10, 0x10, 0x01, 0x30, 0x00, 0x10, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00};
    return make_frame(Ctype::control, op_read_info_block, operands);
}

/// Makes the frame that reads the length of a track.
std::vector<u8> track_length_frame(s32 track) {
    std::vector<u8> operands{0x02, 0x20, 0x10, 0x01};
    put_u16(operands, static_cast<u32>(track));
    operands.insert(operands.end(), {0x30, 0x00, 0x01, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00});
    return make_frame(Ctype::control, op_read_info_block, operands);
}

/// Makes the frame that reads the encoding (bit rate and channels) of a track.
std::vector<u8> track_encoding_frame(s32 track) {
    std::vector<u8> operands{0x02, 0x20, 0x10, 0x01};
    put_u16(operands, static_cast<u32>(track));
    operands.insert(operands.end(), {0x30, 0x80, 0x07, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00});
    return make_frame(Ctype::control, op_read_info_block, operands);
}

/// Makes the frame that reads the free, used and total space of the disc.
std::vector<u8> disc_capacity_frame() {
    constexpr u8 operands[] = {0x80, 0x01, 0x03, 0x30, 0x88, 0x01, 0x00, 0x30, 0x88, 0x05, 0x00,
                               0x30, 0x88, 0x07, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00};
    return make_frame(Ctype::control, op_read_descriptor, operands);
}

/// Makes the frame that erases a track.
std::vector<u8> erase_track_frame(s32 track) {
    return track_action_frame(op_erase, 0x01, track);
}

/// Makes the frame that erases all tracks of the disc.
std::vector<u8> erase_disc_frame() {
    constexpr u8 operands[] = {0xFF, 0x00, 0x00};
    return make_frame(Ctype::control, op_erase, operands);
}

/// Makes the frame that moves a track to a new position.
std::vector<u8> move_track_frame(s32 from, s32 to) {
    std::vector<u8> frame = track_action_frame(op_move, 0x00, from);
    frame.insert(frame.end(), {0x20, 0x10, 0x01});
    put_u16(frame, static_cast<u32>(to));
    return frame;
}

/// Makes the frame that joins track first and the track after it.
std::vector<u8> join_tracks_frame(s32 first) {
    std::vector<u8> frame = track_action_frame(op_combine, 0x00, first);
    frame.insert(frame.end(), {0x20, 0x10, 0x01});
    put_u16(frame, static_cast<u32>(first + 1));
    return frame;
}

/// Makes the frame of a PLAY command.
std::vector<u8> play_frame(PlayMode mode) {
    const u8 operands[] = {0xFF, static_cast<u8>(mode), 0x00, 0x00, 0x00};
    return make_frame(Ctype::control, op_play, operands);
}

/// Makes the frame of a STOP command.
std::vector<u8> stop_frame() {
    constexpr u8 operands[] = {0xFF, 0x00, 0x00, 0x00, 0x00};
    return make_frame(Ctype::control, op_stop, operands);
}

/// Makes the frame that moves the play position to the start of a track.
std::vector<u8> go_to_track_frame(s32 track) {
    std::vector<u8> operands{0xFF, 0x01, 0x00, 0x00, 0x00, 0x00};
    put_u16(operands, static_cast<u32>(track));
    return make_frame(Ctype::control, op_search, operands);
}

/// Makes the frame of an EJECT command.
std::vector<u8> eject_frame() {
    constexpr u8 operands[] = {0xFF, 0x60, 0x00};
    return make_frame(Ctype::control, op_eject, operands);
}

/// Reads a time from 4 BCD bytes: hours, minutes, seconds and frames.
NetmdTime parse_bcd_time(std::span<const u8, 4> bytes) noexcept {
    return NetmdTime{from_bcd(bytes[0]), from_bcd(bytes[1]), from_bcd(bytes[2]), from_bcd(bytes[3])};
}

/// Makes a device on an open control endpoint.
NetmdDevice::NetmdDevice(UsbControl& usb, NetmdOptions options) : usb_(usb), options_(options) {}

/// Polls the device.
Result<usize> NetmdDevice::poll() {
    auto status = usb_.control_in(netmd_request::type_in, netmd_request::poll, 0, 0, 4);
    if (!status) {
        return status.error();
    }
    const std::vector<u8>& bytes = status.value();
    if (bytes.size() < 4) {
        return fail(ErrorCode::io, "The NetMD poll gave " + std::to_string(bytes.size()) + " bytes, not 4.");
    }
    return static_cast<usize>(bytes[2] | bytes[3] << 8);
}

/// Discards an old reply and sends a frame.
Result<void> NetmdDevice::send(std::span<const u8> frame) {
    if (frame.size() < header_size) {
        return fail(ErrorCode::invalid_argument, "A NetMD frame has at least 3 bytes.");
    }
    // Discard an old reply, so that the next reply belongs to this command.
    auto pending = poll();
    if (!pending) {
        return pending.error();
    }
    if (pending.value() > 0) {
        auto old = usb_.control_in(netmd_request::type_in, netmd_request::read, 0, 0, pending.value());
        if (!old) {
            return old.error();
        }
    }
    return usb_.control_out(netmd_request::type_out, netmd_request::send, 0, 0, frame);
}

/// Waits for the reply to frame. With stop_at_interim, it gives an INTERIM reply too.
Result<std::vector<u8>> NetmdDevice::receive(std::span<const u8> frame, bool stop_at_interim) {
    if (frame.size() < header_size) {
        return fail(ErrorCode::invalid_argument, "A NetMD frame has at least 3 bytes.");
    }
    s32 waited = 0;
    while (true) {
        auto length = poll();
        if (!length) {
            return length.error();
        }
        if (length.value() == 0) {
            if (waited >= options_.timeout_ms) {
                return fail(ErrorCode::io, "The NetMD device did not reply in time.");
            }
            usb_.wait_ms(options_.poll_interval_ms);
            waited += std::max(options_.poll_interval_ms, 1);
            continue;
        }
        auto reply = usb_.control_in(netmd_request::type_in, netmd_request::read, 0, 0, length.value());
        if (!reply) {
            return reply.error();
        }
        std::vector<u8> bytes = std::move(reply).value();
        if (bytes.size() < header_size) {
            return fail(ErrorCode::parse, "The NetMD reply is shorter than 3 bytes.");
        }
        if (bytes[0] == static_cast<u8>(Response::interim)) {
            if (stop_at_interim) {
                return bytes;
            }
            continue;  // The final reply comes later.
        }
        if (bytes[2] != frame[2]) {
            return fail(ErrorCode::parse, "The NetMD reply is for another opcode.");
        }
        const u8 status = bytes[0];
        if (status == static_cast<u8>(Response::accepted) || status == static_cast<u8>(Response::stable) ||
            status == static_cast<u8>(Response::changed) || status == static_cast<u8>(Response::in_transition)) {
            return bytes;
        }
        return status_error(status, frame[2]);
    }
}

/// Sends a command frame and gives the final reply frame.
Result<std::vector<u8>> NetmdDevice::exchange(std::span<const u8> frame) {
    if (auto sent = send(frame); !sent) {
        return sent.error();
    }
    return receive(frame, false);
}

/// Sends a command frame and gives the first reply, also when it is INTERIM.
Result<std::vector<u8>> NetmdDevice::begin(std::span<const u8> frame) {
    if (auto sent = send(frame); !sent) {
        return sent.error();
    }
    return receive(frame, true);
}

/// Waits for the final reply to the frame that begin() sent.
Result<std::vector<u8>> NetmdDevice::finish(std::span<const u8> frame) {
    return receive(frame, false);
}

/// Waits for a time.
void NetmdDevice::wait(s32 milliseconds) {
    usb_.wait_ms(milliseconds);
}

/// Sends data on the bulk OUT endpoint of the download.
Result<void> NetmdDevice::send_bulk(std::span<const u8> data) {
    return usb_.bulk_out(netmd_bulk_out_endpoint, data);
}

/// Sends a command that needs no data from the reply.
Result<void> NetmdDevice::command(std::span<const u8> frame) {
    auto reply = exchange(frame);
    if (!reply) {
        return reply.error();
    }
    return {};
}

/// Reads a title in one or more parts.
Result<std::string> NetmdDevice::read_title(u16 descriptor_id, s32 track) {
    if (auto opened = command(open_descriptor_frame(descriptor_id, DescriptorAction::open_read)); !opened) {
        return opened.error();
    }
    std::string title;
    usize total = 0;
    usize offset = 0;
    bool first = true;
    Result<void> failure;
    while (true) {
        auto reply = exchange(read_title_frame(descriptor_id, track, first ? 0 : static_cast<u16>(total - title.size()),
                                               static_cast<u16>(offset)));
        if (!reply) {
            failure = reply.error();
            break;
        }
        const std::vector<u8>& bytes = reply.value();
        if (bytes.size() < header_size + title_operands) {
            failure = fail(ErrorCode::parse, "The NetMD title reply is too short.");
            break;
        }
        const usize chunk = get_u16(bytes, header_size + 12);
        const usize data_at = header_size + title_operands;
        const usize available = std::min(chunk, bytes.size() - data_at);
        std::span<const u8> data(bytes.data() + data_at, available);
        if (first) {
            if (data.size() < title_data_header) {
                failure = fail(ErrorCode::parse, "The NetMD title reply has no title header.");
                break;
            }
            total = std::min<usize>(get_u16(data, 4), max_title_bytes);
            data = data.subspan(title_data_header);
            first = false;
        }
        const usize take = std::min(data.size(), total - title.size());
        title.append(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(take));
        offset += available;
        if (title.size() >= total || available == 0) {
            break;
        }
    }
    auto closed = command(open_descriptor_frame(descriptor_id, DescriptorAction::close));
    if (!failure) {
        return failure.error();
    }
    if (!closed) {
        return closed.error();
    }
    return title;
}

/// Writes a title: reads the old length, opens the descriptor for writing, writes and closes.
Result<void> NetmdDevice::write_title(u16 descriptor_id, s32 track, std::string_view title) {
    if (title.size() > max_title_bytes) {
        return fail(ErrorCode::invalid_argument, "A NetMD title has at most 1793 bytes.");
    }
    auto old = read_title(descriptor_id, track);
    if (!old) {
        return old.error();
    }
    if (auto opened = command(open_descriptor_frame(descriptor_id, DescriptorAction::open_write)); !opened) {
        return opened;
    }
    auto written = command(write_title_frame(descriptor_id, track, title, static_cast<u16>(old.value().size())));
    auto closed = command(open_descriptor_frame(descriptor_id, DescriptorAction::close));
    if (!written) {
        return written;
    }
    return closed;
}

/// Reads the disc title text (with the group text).
Result<std::string> NetmdDevice::disc_title() {
    return read_title(descriptor::disc_title, 0);
}

/// Writes the disc title text (with the group text).
Result<void> NetmdDevice::set_disc_title(std::string_view text) {
    return write_title(descriptor::disc_title, 0, text);
}

/// Reads the number of tracks.
Result<s32> NetmdDevice::track_count() {
    if (auto opened = command(open_descriptor_frame(descriptor::track_list, DescriptorAction::open_read)); !opened) {
        return opened.error();
    }
    auto reply = exchange(track_count_frame());
    auto closed = command(open_descriptor_frame(descriptor::track_list, DescriptorAction::close));
    if (!reply) {
        return reply.error();
    }
    if (!closed) {
        return closed.error();
    }
    return static_cast<s32>(reply.value().back());
}

/// Reads the half-width title of a track.
Result<std::string> NetmdDevice::track_title(s32 track) {
    return read_title(descriptor::track_titles, track);
}

/// Writes the half-width title of a track.
Result<void> NetmdDevice::set_track_title(s32 track, std::string_view title) {
    return write_title(descriptor::track_titles, track, title);
}

/// Reads the length of a track.
Result<NetmdTime> NetmdDevice::track_length(s32 track) {
    auto reply = exchange(track_length_frame(track));
    if (!reply) {
        return reply.error();
    }
    const std::vector<u8>& bytes = reply.value();
    if (bytes.size() < header_size + 4) {
        return fail(ErrorCode::parse, "The NetMD track length reply is too short.");
    }
    return parse_bcd_time(std::span<const u8, 4>(bytes.data() + bytes.size() - 4, 4));
}

/// Reads the encoding of a track.
Result<TrackEncoding> NetmdDevice::track_encoding(s32 track) {
    auto reply = exchange(track_encoding_frame(track));
    if (!reply) {
        return reply.error();
    }
    const std::vector<u8>& bytes = reply.value();
    if (bytes.size() < header_size + 2) {
        return fail(ErrorCode::parse, "The NetMD track encoding reply is too short.");
    }
    TrackEncoding encoding;
    encoding.raw_encoding = bytes[bytes.size() - 2];
    encoding.raw_channels = bytes[bytes.size() - 1];
    switch (encoding.raw_encoding) {
        case 0x90: encoding.mode = encoding.raw_channels == 0x01 ? Mode::sp_mono : Mode::sp_stereo; break;
        case 0x92: encoding.mode = Mode::lp2; break;
        case 0x93: encoding.mode = Mode::lp4; break;
        default:
            return fail(ErrorCode::parse,
                        "The NetMD track encoding " + std::to_string(encoding.raw_encoding) + " is not known.");
    }
    return encoding;
}

/// Erases a track.
Result<void> NetmdDevice::erase_track(s32 track) {
    return command(erase_track_frame(track));
}

/// Moves a track.
Result<void> NetmdDevice::move_track(s32 from, s32 to) {
    return command(move_track_frame(from, to));
}

/// Plays, pauses, winds or rewinds.
Result<void> NetmdDevice::play(PlayMode mode) {
    return command(play_frame(mode));
}

/// Stops playback or recording.
Result<void> NetmdDevice::stop() {
    return command(stop_frame());
}

/// Moves the play position to the start of a track.
Result<void> NetmdDevice::go_to_track(s32 track) {
    return command(go_to_track_frame(track));
}

}  // namespace dc::minidisc
