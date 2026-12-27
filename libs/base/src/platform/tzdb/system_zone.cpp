// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "system_zone.hpp"

#include <chrono>
#include <stdexcept>

namespace dc::detail {

const bool system_has_zones = true;

/// The zones stay in the database of the C++ library until the program ends.
const void* find_system_zone(std::string_view name) {
    try {
        return std::chrono::locate_zone(name);
    } catch (const std::runtime_error&) {
        return nullptr;  // The name is not in the database, or the system has no database files.
    }
}

/// Asks the zone.
s64 system_zone_offset_s(const void* zone, s64 utc_s) {
    const auto* z = static_cast<const std::chrono::time_zone*>(zone);
    return z->get_info(std::chrono::sys_seconds{std::chrono::seconds{utc_s}}).offset.count();
}

/// A system with a wrong setting has no zone.
std::string local_zone_name() {
    try {
        return std::string(std::chrono::current_zone()->name());
    } catch (const std::runtime_error&) {
        return {};
    }
}

}  // namespace dc::detail
