// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/emergency.hpp>

#include <array>

namespace dc::broadcast {

/// The order is the order of the enum.
std::string_view name_of(AlertLevel level) noexcept {
    static constexpr std::array<std::string_view, alert_level_count> names{"test", "advisory", "watch", "warning",
                                                                           "national"};
    const auto index = static_cast<usize>(level);
    return index < names.size() ? names[index] : "unknown";
}

/// The order is the order of the enum.
std::string_view name_of(AlertState state) noexcept {
    static constexpr std::array<std::string_view, alert_state_count> names{"waiting", "approved", "on air",
                                                                           "aired",   "refused",  "cancelled"};
    const auto index = static_cast<usize>(state);
    return index < names.size() ? names[index] : "unknown";
}

/// The sender can cancel an alert until it is complete.
bool can_change(AlertState from, AlertState to) noexcept {
    switch (to) {
        case AlertState::approved: return from == AlertState::waiting || from == AlertState::refused;
        case AlertState::on_air: return from == AlertState::approved;
        case AlertState::aired: return from == AlertState::on_air;
        case AlertState::refused: return from == AlertState::waiting || from == AlertState::approved;
        case AlertState::cancelled: return from <= AlertState::on_air;
        default: return false;
    }
}

/// Finds the alert on air and the best approved alert in one pass.
const Alert* next_alert(std::span<const Alert> alerts, s64 now_ms) noexcept {
    const Alert* best = nullptr;
    const Alert* on_air = nullptr;
    for (const Alert& a : alerts) {
        if (a.state == AlertState::on_air && (on_air == nullptr || a.level > on_air->level)) {
            on_air = &a;
        }
        if (a.state != AlertState::approved || a.expires_ms <= now_ms) {
            continue;
        }
        if (best == nullptr || a.level > best->level || (a.level == best->level && a.received_ms < best->received_ms)) {
            best = &a;
        }
    }
    const bool blocked = best != nullptr && on_air != nullptr &&
                         (best->level != AlertLevel::national || on_air->level == AlertLevel::national);
    return blocked ? nullptr : best;
}

}  // namespace dc::broadcast
