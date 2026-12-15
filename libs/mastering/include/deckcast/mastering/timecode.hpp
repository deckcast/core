// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The time formats of a CD project: CD time (minutes, seconds and sectors), SMPTE time code at 24, 25,
/// 29.97 and 30 frames per second, samples, seconds, and hours-minutes-seconds. A position is a count of
/// samples at 44.1 kHz. The functions also round a position to a CD sector (1/75 s).

#include <deckcast/base/types.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace dc::mastering {

/// The samples of one CD sector at 44.1 kHz (1/75 s).
inline constexpr s64 samples_per_sector = 588;

/// The CD sectors in one second.
inline constexpr s64 sectors_per_second = 75;

/// The samples in one second of CD audio.
inline constexpr s64 samples_per_second = 44100;

/// A format of a position or a length.
enum class TimeFormat {
    cd_time,        ///< "mm:ss:ff", with ff the sector in the second (00 to 74). The CUE sheet form.
    smpte_24,       ///< SMPTE film, 24 fps: "hh:mm:ss:ff".
    smpte_25,       ///< SMPTE EBU, 25 fps: "hh:mm:ss:ff".
    smpte_2997_nd,  ///< SMPTE 29.97 fps, non-drop: "hh:mm:ss:ff".
    smpte_2997_df,  ///< SMPTE 29.97 fps, drop frame: "hh:mm:ss;ff".
    smpte_30,       ///< SMPTE 30 fps: "hh:mm:ss:ff".
    samples,        ///< The sample count: "1234567".
    seconds,        ///< Seconds with three decimals: "12.345".
    time,           ///< Hours, minutes, seconds and milliseconds: "hh:mm:ss.mmm".
};

/// Gives the English name of a format, for a menu. For example "SMPTE 29.97 (drop frame)".
[[nodiscard]] std::string_view time_format_name(TimeFormat format) noexcept;

/// Gives the short identifier of a format, for settings and project files. For example "smpte-2997-df".
[[nodiscard]] std::string_view time_format_id(TimeFormat format) noexcept;

/// Gives the format with an identifier from time_format_id(), or none.
[[nodiscard]] std::optional<TimeFormat> time_format_from_id(std::string_view id) noexcept;

/// Gives the first sector that starts at or before a sample position (rounds down).
[[nodiscard]] s64 sector_floor(s64 samples) noexcept;

/// Gives the first sector that starts at or after a sample position (rounds up).
[[nodiscard]] s64 sector_ceil(s64 samples) noexcept;

/// Gives the sector that starts nearest to a sample position. A position half way rounds up.
[[nodiscard]] s64 sector_nearest(s64 samples) noexcept;

/// Gives the sample position of the start of a sector.
[[nodiscard]] constexpr s64 sector_to_samples(s64 sectors) noexcept {
    return sectors * samples_per_sector;
}

/// Formats a sample position. A negative position gets a minus sign. With cd_hours, CD time has an
/// hours field when the position is one hour or more ("h:mm:ss:ff"). SMPTE time and CD time round
/// down to the frame or sector that has the position.
[[nodiscard]] std::string format_time(s64 samples, TimeFormat format, bool cd_hours = false);

/// Parses a text in a format to a sample position. It accepts what format_time() writes, and also
/// fewer fields ("2:00" is 2 minutes in CD time) and ':' or ';' before the frames of SMPTE time.
/// Frames out of range (75 or more in CD time) and other bad text give none.
[[nodiscard]] std::optional<s64> parse_time(std::string_view text, TimeFormat format);

}  // namespace dc::mastering
