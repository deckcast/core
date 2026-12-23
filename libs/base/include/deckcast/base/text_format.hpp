// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Numbers as text for people: file sizes and lengths of time. All programs and libraries use these functions, so
/// that a size looks the same everywhere.

#include <deckcast/base/types.hpp>

#include <string>

namespace dc {

/// The units of format_size.
enum class SizeUnits : u8 {
    decimal,  ///< Powers of 1,000: KB, MB, GB, TB. Use these for files, discs and drives.
    binary,   ///< Powers of 1,024: KiB, MiB, GiB, TiB. Use these for memory and forensic reports.
};

/// Gives a size in bytes with one decimal, for example "1 byte", "999 bytes" or "4.2 MB".
[[nodiscard]] std::string format_size(u64 bytes, SizeUnits units = SizeUnits::decimal);

/// Gives a length in milliseconds as minutes and seconds, for example "3:07", or with hours, for example "1:02:33".
/// It removes the part of a second, as a clock does. A negative length starts with "-".
[[nodiscard]] std::string format_duration(s64 ms);

}  // namespace dc
