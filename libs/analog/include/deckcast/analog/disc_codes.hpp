// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The 24-bit codes that a LaserDisc has in the vertical interval (IEC 60856 for PAL and IEC 60857 for NTSC, clause
/// 10.1): picture numbers, times, chapters, stops, the lead-in and the lead-out.

#include <deckcast/analog/capture.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <optional>
#include <span>

namespace dc::analog {

/// What the codes of one frame say.
struct DiscCodes {
    bool lead_in{false};                ///< The frame is before the programme.
    bool lead_out{false};               ///< The frame is after the programme.
    bool constant_velocity{false};      ///< A CLV disc (long play).
    bool picture_stop{false};           ///< The player stops on this picture.
    std::optional<u32> picture;         ///< The picture number of a CAV disc.
    std::optional<u32> chapter;         ///< The chapter.
    std::optional<u32> hours;           ///< The hours of the time of a CLV disc.
    std::optional<u32> minutes;         ///< The minutes of the time of a CLV disc.
    std::optional<u32> seconds;         ///< The seconds of the time of a CLV disc. Old discs do not have them.
    std::optional<u32> second_picture;  ///< The picture in the second of a CLV disc.
    std::optional<bool> cx;             ///< The analogue sound uses the CX noise reduction.
    std::optional<bool> digital_video;  ///< The picture area has data and not a picture.
    std::optional<u32> user;            ///< The user code of the disc maker (the full 24 bits).
};

/// Decodes the codes of both fields of a frame.
/// @param codes   The codes of both fields.
/// @param system  The system of the disc. The first bit of an NTSC picture number is a stop mark on early discs, so an
///                NTSC number has at most 79999. A PAL disc can use all five digits.
[[nodiscard]] DiscCodes decode_disc_codes(const std::array<FieldCodes, 2>& codes, VideoSystem system) noexcept;

/// Reads a 24-bit biphase code from a video line. Each bit is 2 µs, and the level changes in the middle of each bit:
/// a change up is a one.
/// @param line         The samples of the line, with black at 0 and white at 1.
/// @param sample_rate  The samples in a second.
/// Gives 0 when the line has no code.
[[nodiscard]] u32 read_biphase_code(std::span<const f32> line, f64 sample_rate) noexcept;

}  // namespace dc::analog
