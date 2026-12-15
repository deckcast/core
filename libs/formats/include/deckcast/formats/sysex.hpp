// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// MIDI System Exclusive (SysEx) files and the preset dumps of E-mu sound modules.
///
/// A SysEx file (.syx, and the .EMU files of the E-mu preset libraries) holds MIDI System Exclusive messages one after
/// the other: F0h, the manufacturer ID (one byte, or 00h and two bytes), data bytes below 80h, and F7h. The MIDI 1.0
/// specification describes this frame.
///
/// An E-mu preset dump (manufacturer ID 18h, command 01h) is: F0h 18h, the product ID, the device ID, 01h, the preset
/// number (two 7-bit bytes, low byte first), the parameters (each one 14-bit value in two 7-bit bytes, low byte
/// first), a checksum and F7h. The checksum is the sum of the parameter bytes, modulo 128. The first 12 parameters are
/// the characters of the preset name. This layout is the one of the E-mu Proteus preset library files (product ID 04h,
/// 128 parameters); the reader takes other product IDs and parameter counts in the same frame.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::formats {

/// The place of one message in a SysEx file.
struct SysexMessage {
    usize offset{0};      ///< The offset of the F0h byte.
    usize size{0};        ///< The bytes of the message, F0h and F7h included.
    u32 manufacturer{0};  ///< The manufacturer ID: one byte, or 00h and two bytes as 00xxyyh.
};

/// Splits a SysEx file into its messages. It fails with parse when a byte outside a message is not F0h, when a data
/// byte is 80h or more, or when the last message has no F7h.
[[nodiscard]] Result<std::vector<SysexMessage>> split_sysex(std::span<const u8> file);

/// One E-mu preset dump.
struct EmuPreset {
    usize message{0};         ///< The index of the message in the file.
    u8 product{0};            ///< The product ID (04h: Proteus).
    u8 device{0};             ///< The device ID (0 to 15).
    u32 number{0};            ///< The preset number.
    std::string name;         ///< The name (the first 12 parameters), without the spaces at the end.
    std::vector<u16> params;  ///< The parameters, as 14-bit values.
    bool checksum_ok{false};  ///< The checksum agrees with the parameter bytes.
};

/// Gives the name of an E-mu product ID, or an empty string when it is not known.
[[nodiscard]] const char* emu_product_name(u8 product) noexcept;

/// Reads the E-mu preset dumps of a SysEx file. Other messages are left out. It fails as split_sysex() does.
[[nodiscard]] Result<std::vector<EmuPreset>> read_emu_presets(std::span<const u8> file);

/// Writes the preset dump of one preset as a SysEx message, with a new preset number and device ID. The parameters
/// and the checksum are written again from preset.params.
[[nodiscard]] std::vector<u8> write_emu_preset(const EmuPreset& preset, u32 number, u8 device);

}  // namespace dc::formats
