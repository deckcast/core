// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The data frames of a DVD before the drive removes the scramble: the sector number, the error detection code, and
/// the data of the blocks of a Nintendo optical disc (GameCube and Wii). These discs use other scramble values than a
/// DVD, so a drive cannot give their data with READ.

#include <deckcast/base/types.hpp>

#include <span>

namespace dc::cd {

/// The bytes of one data frame: ID (4), ID check (2), 2054 bytes of data and copyright information, and EDC (4).
inline constexpr usize dvd_frame_bytes = 2064;

/// The frames of one error correction block.
inline constexpr usize dvd_block_frames = 16;

/// The sector number (PSN) of the first data sector of a DVD.
inline constexpr s32 dvd_first_psn = 0x030000;

/// The ID at the start of a data frame.
struct DvdFrameId {
    bool layer1{false};  ///< The frame is on the second layer.
    u32 number{0};       ///< The sector number, 24 bits.
};

/// Reads the ID of a frame.
/// @param frame  The frame, 4 bytes or more.
[[nodiscard]] DvdFrameId parse_dvd_frame_id(std::span<const u8> frame) noexcept;

/// Gives the error detection code of a DVD: a CRC of 32 bits with the polynomial 0x80000011, an initial value of 0 and
/// no final change.
/// @param data  The bytes. For a frame, these are all bytes before the last four.
[[nodiscard]] u32 dvd_edc(std::span<const u8> data) noexcept;

/// Removes the scramble of one block of a GameCube or Wii disc. The function finds the scramble value from the EDC of
/// the first frame, and then uses the EDC of all 16 frames to check it and the data.
/// @param frames  16 frames as they are on the disc.
/// @param data    Receives 16 sectors of 2048 bytes.
/// @return False when an EDC does not agree: the frames are damaged, or do not come from one block. The data is then
///         not changed.
[[nodiscard]] bool decode_nintendo_block(std::span<const u8> frames, std::span<u8> data) noexcept;

}  // namespace dc::cd
