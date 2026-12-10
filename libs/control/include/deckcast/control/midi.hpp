// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// MIDI 1.0 messages: the message type, a byte stream parser with running status and system
/// exclusive data, and the encoder.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace dc::control {

/// The kinds of MIDI 1.0 message.
enum class MessageType : std::uint8_t {
    note_off,          ///< 8n: key, velocity.
    note_on,           ///< 9n: key, velocity. A velocity of 0 is a release.
    poly_pressure,     ///< An: key, pressure.
    control_change,    ///< Bn: controller, value.
    program_change,    ///< Cn: program.
    channel_pressure,  ///< Dn: pressure.
    pitch_bend,        ///< En: 14-bit value, 8192 is the centre.
    system_exclusive,  ///< F0 ... F7. The data is in MidiParser::sysex().
    time_code,         ///< F1: MIDI time code quarter frame.
    song_position,     ///< F2: 14-bit position in sixteenth notes.
    song_select,       ///< F3: song number.
    tune_request,      ///< F6.
    clock,             ///< F8: 24 pulses for each quarter note.
    start,             ///< FA.
    continue_,         ///< FB.
    stop,              ///< FC.
    active_sensing,    ///< FE.
    reset,             ///< FF.
};

/// One MIDI message. A system exclusive message has its data outside the message.
struct MidiMessage {
    MessageType type{MessageType::note_on};  ///< The kind of message.
    std::uint8_t channel{0};                 ///< The channel, 0 to 15. 0 for system messages.
    std::uint8_t data1{0};                   ///< The first data byte (key, controller, program), 0 to 127.
    std::uint8_t data2{0};                   ///< The second data byte (velocity, value), 0 to 127.

    /// Gives the 14-bit value of a pitch bend or a song position: data1 + 128 * data2.
    [[nodiscard]] constexpr std::uint16_t value14() const noexcept {
        return static_cast<std::uint16_t>(data1 | (data2 << 7U));
    }

    /// Compares two messages.
    friend constexpr bool operator==(const MidiMessage&, const MidiMessage&) = default;
};

/// Makes a note on message. The channel is 0 to 15.
[[nodiscard]] constexpr MidiMessage note_on(std::uint8_t channel, std::uint8_t key, std::uint8_t velocity) noexcept {
    return {MessageType::note_on, channel, key, velocity};
}

/// Makes a note off message. The channel is 0 to 15.
[[nodiscard]] constexpr MidiMessage note_off(std::uint8_t channel, std::uint8_t key,
                                             std::uint8_t velocity = 0) noexcept {
    return {MessageType::note_off, channel, key, velocity};
}

/// Makes a control change message. The channel is 0 to 15.
[[nodiscard]] constexpr MidiMessage control_change(std::uint8_t channel, std::uint8_t controller,
                                                   std::uint8_t value) noexcept {
    return {MessageType::control_change, channel, controller, value};
}

/// Makes a pitch bend message from a 14-bit value (0 to 16383). The channel is 0 to 15.
[[nodiscard]] constexpr MidiMessage pitch_bend(std::uint8_t channel, std::uint16_t value) noexcept {
    return {MessageType::pitch_bend, channel, static_cast<std::uint8_t>(value & 0x7FU),
            static_cast<std::uint8_t>((value >> 7U) & 0x7FU)};
}

/// Gives the English name of a message type, for logs.
[[nodiscard]] const char* to_string(MessageType type) noexcept;

/// The bytes of one encoded message: at most 3 bytes.
struct EncodedMessage {
    std::array<std::uint8_t, 3> bytes{};  ///< The bytes. Only the first size bytes are used.
    std::size_t size{0};                  ///< The number of bytes.

    /// Gives the used bytes.
    [[nodiscard]] std::span<const std::uint8_t> view() const noexcept { return {bytes.data(), size}; }
};

/// Encodes a message with its full status byte (no running status). Data bytes above 127 and
/// channels above 15 are masked. A system exclusive message gives 0 bytes: use encode_sysex().
[[nodiscard]] EncodedMessage encode(const MidiMessage& message) noexcept;

/// Encodes a system exclusive message: F0, the data and F7. The data must not contain bytes above
/// 127; they are masked.
[[nodiscard]] std::vector<std::uint8_t> encode_sysex(std::span<const std::uint8_t> data);

/// Reads a MIDI byte stream: running status, real-time messages between the bytes of another
/// message, and system exclusive data. One parser reads one stream.
class MidiParser {
public:
    /// Makes a parser that keeps at most max_sysex bytes of system exclusive data. Longer data is
    /// dropped, and the message is not given.
    explicit MidiParser(std::size_t max_sysex = 4096);

    /// Reads bytes. Calls on_message(const MidiMessage&) for each complete message. For a system
    /// exclusive message, sysex() gives the data (without F0 and F7) during the call.
    template <class F>
    void feed(std::span<const std::uint8_t> bytes, F&& on_message) {
        for (const auto byte : bytes) {
            if (push(byte)) {
                on_message(static_cast<const MidiMessage&>(message_));
            }
        }
    }

    /// Gives the data of the last system exclusive message, without F0 and F7.
    [[nodiscard]] std::span<const std::uint8_t> sysex() const noexcept { return sysex_; }

    /// Forgets the running status and a message that is not complete.
    void reset() noexcept;

    /// The number of bytes that were dropped: data bytes with no status, and long system
    /// exclusive data.
    [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }

private:
    /// Reads one byte. Tells if a message is complete in message_.
    bool push(std::uint8_t byte);

    MidiMessage message_{};
    std::vector<std::uint8_t> sysex_;
    std::size_t max_sysex_;
    std::uint64_t dropped_{0};
    std::uint8_t status_{0};  ///< The running status, or a system common status. 0 when none.
    std::uint8_t first_{0};   ///< The first data byte of a message with two data bytes.
    int needed_{0};           ///< The data bytes that the status needs.
    int have_{0};             ///< The data bytes that were read.
    bool in_sysex_{false};
    bool sysex_overflow_{false};
};

}  // namespace dc::control
