// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/midi.hpp>

namespace dc::control {

namespace {

/// Gives the number of data bytes of a channel status (0x80 to 0xEF).
int channel_data_bytes(std::uint8_t status) noexcept {
    const auto kind = status & 0xF0U;
    return kind == 0xC0U || kind == 0xD0U ? 1 : 2;
}

/// Gives the message type of a channel status (0x80 to 0xEF).
MessageType channel_type(std::uint8_t status) noexcept {
    switch (status & 0xF0U) {
        case 0x80U: return MessageType::note_off;
        case 0x90U: return MessageType::note_on;
        case 0xA0U: return MessageType::poly_pressure;
        case 0xB0U: return MessageType::control_change;
        case 0xC0U: return MessageType::program_change;
        case 0xD0U: return MessageType::channel_pressure;
        default: return MessageType::pitch_bend;
    }
}

/// Gives the status nibble of a channel message type, or 0 for a system message type.
std::uint8_t channel_status(MessageType type) noexcept {
    switch (type) {
        case MessageType::note_off: return 0x80U;
        case MessageType::note_on: return 0x90U;
        case MessageType::poly_pressure: return 0xA0U;
        case MessageType::control_change: return 0xB0U;
        case MessageType::program_change: return 0xC0U;
        case MessageType::channel_pressure: return 0xD0U;
        case MessageType::pitch_bend: return 0xE0U;
        default: return 0;
    }
}

}  // namespace

/// Gives the English name of a value, for logs and for the JSON.
const char* to_string(MessageType type) noexcept {
    switch (type) {
        case MessageType::note_off: return "note_off";
        case MessageType::note_on: return "note_on";
        case MessageType::poly_pressure: return "poly_pressure";
        case MessageType::control_change: return "control_change";
        case MessageType::program_change: return "program_change";
        case MessageType::channel_pressure: return "channel_pressure";
        case MessageType::pitch_bend: return "pitch_bend";
        case MessageType::system_exclusive: return "system_exclusive";
        case MessageType::time_code: return "time_code";
        case MessageType::song_position: return "song_position";
        case MessageType::song_select: return "song_select";
        case MessageType::tune_request: return "tune_request";
        case MessageType::clock: return "clock";
        case MessageType::start: return "start";
        case MessageType::continue_: return "continue";
        case MessageType::stop: return "stop";
        case MessageType::active_sensing: return "active_sensing";
        case MessageType::reset: return "reset";
    }
    return "unknown";
}

/// Encodes a message with its full status byte.
EncodedMessage encode(const MidiMessage& message) noexcept {
    EncodedMessage out;
    const auto d1 = static_cast<std::uint8_t>(message.data1 & 0x7FU);
    const auto d2 = static_cast<std::uint8_t>(message.data2 & 0x7FU);
    if (const auto status = channel_status(message.type); status != 0) {
        out.bytes[0] = static_cast<std::uint8_t>(status | (message.channel & 0x0FU));
        out.bytes[1] = d1;
        out.bytes[2] = d2;
        out.size = static_cast<std::size_t>(1 + channel_data_bytes(status));
        return out;
    }
    switch (message.type) {
        case MessageType::time_code:
            out.bytes = {0xF1U, d1, 0};
            out.size = 2;
            break;
        case MessageType::song_position:
            out.bytes = {0xF2U, d1, d2};
            out.size = 3;
            break;
        case MessageType::song_select:
            out.bytes = {0xF3U, d1, 0};
            out.size = 2;
            break;
        case MessageType::tune_request:
            out.bytes[0] = 0xF6U;
            out.size = 1;
            break;
        case MessageType::clock:
            out.bytes[0] = 0xF8U;
            out.size = 1;
            break;
        case MessageType::start:
            out.bytes[0] = 0xFAU;
            out.size = 1;
            break;
        case MessageType::continue_:
            out.bytes[0] = 0xFBU;
            out.size = 1;
            break;
        case MessageType::stop:
            out.bytes[0] = 0xFCU;
            out.size = 1;
            break;
        case MessageType::active_sensing:
            out.bytes[0] = 0xFEU;
            out.size = 1;
            break;
        case MessageType::reset:
            out.bytes[0] = 0xFFU;
            out.size = 1;
            break;
        default: break;
    }
    return out;
}

/// Encodes a system exclusive message: F0, the data and F7.
std::vector<std::uint8_t> encode_sysex(std::span<const std::uint8_t> data) {
    std::vector<std::uint8_t> out;
    out.reserve(data.size() + 2);
    out.push_back(0xF0U);
    for (const auto byte : data) {
        out.push_back(static_cast<std::uint8_t>(byte & 0x7FU));
    }
    out.push_back(0xF7U);
    return out;
}

/// Makes a parser with a limit for system exclusive data.
MidiParser::MidiParser(std::size_t max_sysex) : max_sysex_(max_sysex) {
    sysex_.reserve(max_sysex);
}

/// Forgets the running status and a message that is not complete.
void MidiParser::reset() noexcept {
    status_ = 0;
    needed_ = 0;
    have_ = 0;
    in_sysex_ = false;
    sysex_overflow_ = false;
    sysex_.clear();
}

/// Reads one byte, and tells if a message is complete.
bool MidiParser::push(std::uint8_t byte) {
    if (byte >= 0xF8U) {
        // A real-time message can come between any two bytes. It does not change the state.
        switch (byte) {
            case 0xF8U: message_ = {MessageType::clock, 0, 0, 0}; return true;
            case 0xFAU: message_ = {MessageType::start, 0, 0, 0}; return true;
            case 0xFBU: message_ = {MessageType::continue_, 0, 0, 0}; return true;
            case 0xFCU: message_ = {MessageType::stop, 0, 0, 0}; return true;
            case 0xFEU: message_ = {MessageType::active_sensing, 0, 0, 0}; return true;
            case 0xFFU: message_ = {MessageType::reset, 0, 0, 0}; return true;
            default: return false;  // F9 and FD are not defined.
        }
    }
    if (byte == 0xF0U) {
        in_sysex_ = true;
        sysex_overflow_ = false;
        sysex_.clear();
        status_ = 0;
        return false;
    }
    if (byte == 0xF7U) {
        if (!in_sysex_) {
            ++dropped_;
            return false;
        }
        in_sysex_ = false;
        if (sysex_overflow_) {
            return false;
        }
        message_ = {MessageType::system_exclusive, 0, 0, 0};
        return true;
    }
    if (byte >= 0x80U) {
        // A status byte ends system exclusive data that has no F7: the data is dropped.
        if (in_sysex_) {
            in_sysex_ = false;
            dropped_ += sysex_.size();
            sysex_.clear();
        }
        have_ = 0;
        if (byte < 0xF0U) {
            status_ = byte;
            needed_ = channel_data_bytes(byte);
            return false;
        }
        switch (byte) {
            case 0xF1U:
            case 0xF3U:
                status_ = byte;
                needed_ = 1;
                return false;
            case 0xF2U:
                status_ = byte;
                needed_ = 2;
                return false;
            case 0xF6U:
                status_ = 0;
                message_ = {MessageType::tune_request, 0, 0, 0};
                return true;
            default:
                status_ = 0;  // F4 and F5 are not defined.
                return false;
        }
    }
    if (in_sysex_) {
        if (sysex_.size() >= max_sysex_) {
            sysex_overflow_ = true;
            ++dropped_;
        } else {
            sysex_.push_back(byte);
        }
        return false;
    }
    if (status_ == 0) {
        ++dropped_;
        return false;
    }
    if (have_ == 0 && needed_ == 2) {
        first_ = byte;
        have_ = 1;
        return false;
    }
    const auto d1 = needed_ == 2 ? first_ : byte;
    const auto d2 = needed_ == 2 ? byte : std::uint8_t{0};
    have_ = 0;
    if (status_ < 0xF0U) {
        message_ = {channel_type(status_), static_cast<std::uint8_t>(status_ & 0x0FU), d1, d2};
        return true;
    }
    // System common messages cancel the running status.
    const auto status = status_;
    status_ = 0;
    if (status == 0xF1U) {
        message_ = {MessageType::time_code, 0, d1, 0};
    } else if (status == 0xF3U) {
        message_ = {MessageType::song_select, 0, d1, 0};
    } else {
        message_ = {MessageType::song_position, 0, d1, d2};
    }
    return true;
}

}  // namespace dc::control
