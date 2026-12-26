// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The broadcast delay: the program goes on air some seconds late, so that a person can remove bad words. The part here
/// decides how long the delay is at each time. The audio or video player of the program follows it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/tick_rate.hpp>

#include <string_view>

namespace dc::broadcast {

/// The settings of a delay.
struct DelaySettings {
    s64 target_ms{8'000};  ///< The full delay.
    s64 dump_ms{8'000};    ///< The time that one dump removes. Half of the target permits two dumps.
    s64 build_ms{80'000};  ///< The time to build the full delay, while the program plays slower. 0 builds it at once.
    s64 leave_ms{80'000};  ///< The time to go back to no delay, while the program plays faster. 0 leaves it at once.
    TickRate rate;         ///< The delay is always a full number of these ticks, for example of TV frames.
};

/// Checks the settings. The target is at most 10 minutes. Gives ErrorCode::invalid_argument when one is not correct.
[[nodiscard]] Result<void> check(const DelaySettings& settings);

/// What a delay does.
enum class DelayState : u8 {
    off,       ///< No delay.
    building,  ///< The delay becomes longer.
    full,      ///< The delay has its target.
    leaving,   ///< The delay becomes shorter, until it is off.
};

/// Gives the name of a state in English.
[[nodiscard]] std::string_view name_of(DelayState state) noexcept;

/// The length of the delay as a function of the time. The caller supplies the time, and the class starts nothing.
///
/// Use it on the control thread. The program gives depth_ms() to its player often, and the player follows the value:
/// Air changes the speed of the audio, and Roll changes the audio and repeats or drops frames.
class DelayControl {
public:
    /// Starts without a delay. The settings must obey check().
    explicit DelayControl(const DelaySettings& settings = {}) noexcept : settings_(settings) {}

    /// Builds the delay, or builds it again after leave().
    void start(s64 now_ms) noexcept;

    /// Goes back to no delay.
    void leave(s64 now_ms) noexcept;

    /// Removes the newest part of the delay, which is not on air yet. A delay that is not leaving builds again.
    /// @param now_ms  The time, UTC.
    /// @return The time that the player must remove from the end of its buffer. Without a delay, ErrorCode::conflict.
    [[nodiscard]] Result<s64> dump(s64 now_ms);

    /// Gives the length of the delay.
    [[nodiscard]] s64 depth_ms(s64 now_ms) const noexcept;

    /// Gives what the delay does.
    [[nodiscard]] DelayState state(s64 now_ms) const noexcept;

    /// Tells if one dump can remove all of its time.
    [[nodiscard]] bool safe(s64 now_ms) const noexcept;

    /// Gives the settings.
    [[nodiscard]] const DelaySettings& settings() const noexcept { return settings_; }

private:
    /// Keeps the present length as the start of a new change.
    void restart(s64 now_ms, s64 depth_ms, bool on) noexcept;

    DelaySettings settings_;
    bool on_{false};     ///< The target is the full delay, not 0.
    s64 since_ms_{0};    ///< The time of the last change.
    s64 from_depth_{0};  ///< The length at that time.
};

}  // namespace dc::broadcast
