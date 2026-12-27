// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "system_zone.hpp"

namespace dc::detail {

const bool system_has_zones = false;

/// Finds no zone.
const void* find_system_zone(std::string_view /*name*/) {
    return nullptr;
}

/// Is never called, because there is no zone.
s64 system_zone_offset_s(const void* /*zone*/, s64 /*utc_s*/) {
    return 0;
}

/// Has no names.
std::string local_zone_name() {
    return {};
}

}  // namespace dc::detail
