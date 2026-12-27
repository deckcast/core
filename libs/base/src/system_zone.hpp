// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The time zone database of the system. src/platform has one file for each source: the C++ library (tzdb), Core
/// Foundation (macos) and no database (none). CMake selects the file. Internal to dc_base.

#include <deckcast/base/types.hpp>

#include <string>
#include <string_view>

namespace dc::detail {

/// True when find_system_zone() can find zones.
extern const bool system_has_zones;

/// Finds an IANA zone. The zone exists until the program ends. Gives null for an unknown name.
[[nodiscard]] const void* find_system_zone(std::string_view name);

/// Gives the offset from UTC of a zone of find_system_zone(), in seconds, at a UTC time in seconds since 1970.
[[nodiscard]] s64 system_zone_offset_s(const void* zone, s64 utc_s);

/// Gives the IANA name of the zone that the user selected in the system, or an empty text.
[[nodiscard]] std::string local_zone_name();

}  // namespace dc::detail
