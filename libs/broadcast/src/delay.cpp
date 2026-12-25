// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/delay.hpp>

#include <algorithm>
#include <array>

namespace dc::broadcast {

/// The limit prevents an overflow and a buffer that is too large.
Result<void> check(const DelaySettings& settings) {
    constexpr s64 max_ms = 10 * 60'000;
    if (settings.target_ms <= 0 || settings.target_ms > max_ms) {
        return fail(ErrorCode::invalid_argument, "The delay must be more than 0 and at most 10 minutes.");
    }
    if (settings.dump_ms <= 0 || settings.dump_ms > settings.target_ms) {
        return fail(ErrorCode::invalid_argument, "A dump must remove more than 0 and at most the full delay.");
    }
    if (settings.build_ms < 0 || settings.leave_ms < 0) {
        return fail(ErrorCode::invalid_argument, "The times to build and to leave the delay must not be negative.");
    }
    if (!settings.rate.valid()) {
        return fail(ErrorCode::invalid_argument, "The rate of the delay is not correct.");
    }
    return {};
}

/// The order is the order of the enum.
std::string_view name_of(DelayState state) noexcept {
    constexpr std::array<std::string_view, 4> names{"off", "building", "full", "leaving"};
    return names[static_cast<usize>(state) % names.size()];
}

/// A second start changes nothing.
void DelayControl::start(s64 now_ms) noexcept {
    if (!on_) {
        restart(now_ms, depth_ms(now_ms), true);
    }
}

/// A second leave changes nothing.
void DelayControl::leave(s64 now_ms) noexcept {
    if (on_) {
        restart(now_ms, depth_ms(now_ms), false);
    }
}

/// A delay that is shorter than one dump loses all of its time.
Result<s64> DelayControl::dump(s64 now_ms) {
    const s64 depth = depth_ms(now_ms);
    if (depth == 0) {
        return fail(ErrorCode::conflict, "There is no delay to dump.");
    }
    const s64 removed = std::min(depth, settings_.rate.to_ms(settings_.rate.ticks(settings_.dump_ms)));
    restart(now_ms, depth - removed, on_);
    return removed;
}

/// The change is linear, with the speed of a full build or a full leave.
s64 DelayControl::depth_ms(s64 now_ms) const noexcept {
    const s64 full_time = on_ ? settings_.build_ms : settings_.leave_ms;
    // After the full time the change is complete. The limit also prevents an overflow.
    const s64 elapsed = std::clamp<s64>(now_ms - since_ms_, 0, full_time);
    const s64 change = full_time == 0 ? settings_.target_ms : settings_.target_ms * elapsed / full_time;
    const s64 depth =
        on_ ? std::min(from_depth_ + change, settings_.target_ms) : std::max<s64>(from_depth_ - change, 0);
    return settings_.rate.to_ms(settings_.rate.ticks(depth));
}

/// Compares the lengths in full ticks.
DelayState DelayControl::state(s64 now_ms) const noexcept {
    const s64 depth = depth_ms(now_ms);
    if (on_) {
        const s64 full = settings_.rate.to_ms(settings_.rate.ticks(settings_.target_ms));
        return depth >= full ? DelayState::full : DelayState::building;
    }
    return depth == 0 ? DelayState::off : DelayState::leaving;
}

/// Compares the lengths in full ticks.
bool DelayControl::safe(s64 now_ms) const noexcept {
    return depth_ms(now_ms) >= settings_.rate.to_ms(settings_.rate.ticks(settings_.dump_ms));
}

/// The next length counts from here.
void DelayControl::restart(s64 now_ms, s64 depth_ms, bool on) noexcept {
    since_ms_ = now_ms;
    from_depth_ = depth_ms;
    on_ = on;
}

}  // namespace dc::broadcast
