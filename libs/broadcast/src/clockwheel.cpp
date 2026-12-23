// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/clockwheel.hpp>

#include <array>

namespace dc::broadcast {

namespace {

/// The properties in the order of ItemKind.
constexpr std::array<ItemKindInfo, item_kind_count> kinds = {{
    {"song"},
    {"jingle"},
    {"promo"},
    {"advert"},
    {"voice track"},
    {"program"},
    {"live", false},
    {"graphic", false, true},
}};

}  // namespace

/// Uses the kind as the index.
const ItemKindInfo& info_of(ItemKind kind) noexcept {
    return kinds[static_cast<usize>(kind) % kinds.size()];
}

/// Adds the lengths. A hard slot sets the time again.
std::vector<s64> nominal_offsets(const Clockwheel& wheel) {
    std::vector<s64> out;
    out.reserve(wheel.slots.size());
    s64 next = 0;
    for (const ClockSlot& slot : wheel.slots) {
        if (slot.secondary()) {
            out.push_back(out.empty() ? 0 : out.back());
            continue;
        }
        if (slot.start == StartMode::hard) {
            next = slot.offset_ms;
        }
        out.push_back(next);
        next += slot.length_ms;
    }
    return out;
}

}  // namespace dc::broadcast
