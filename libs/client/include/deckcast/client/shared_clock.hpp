// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The clock that a program shares with its screens, and the messages that compare the two clocks.

#include <deckcast/base/types.hpp>

#include <array>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace dc::client {

/// The four times of one comparison, in nanoseconds.
struct ClockSample {
    s64 sent{0};         ///< Local time: the request left.
    s64 received{0};     ///< Server time: the request arrived.
    s64 answered{0};     ///< Server time: the reply left.
    s64 reply_local{0};  ///< Local time: the reply arrived.
};

/// Makes the request of a comparison: "clock <local time>".
[[nodiscard]] std::string clock_request(s64 local_ns);

/// Makes the reply to a request: "clock <local time> <received> <answered>". Gives no value for a different message.
[[nodiscard]] std::optional<std::string> clock_reply(std::string_view request, s64 received_ns, s64 answered_ns);

/// Reads a reply. Gives no value for a different message.
[[nodiscard]] std::optional<ClockSample> read_clock_reply(std::string_view reply, s64 local_ns);

/// Tells if a message belongs to the clock and not to the program.
[[nodiscard]] bool is_clock_message(std::string_view message) noexcept;

/// Follows the clock of a server. It uses the comparison with the shortest way through the network of the last ones,
/// and it moves at most 1 ms for each second, so that a picture never jumps. The time never goes back, except when the
/// clock of the server is more than one second away, for example after a restart of the server.
///
/// More than one thread can use it.
class SharedClock {
public:
    /// Adds a comparison.
    void add(const ClockSample& sample);

    /// Gives the server time for a local time from dc::monotonic_ns(). Before the first comparison it gives the local
    /// time.
    [[nodiscard]] s64 server_time(s64 local_ns) const;

    /// Gives the server time now.
    [[nodiscard]] s64 now() const;

    /// Tells if a comparison arrived.
    [[nodiscard]] bool ready() const;

    /// Gives the largest error of the best comparison: half of its time in the network, in nanoseconds.
    [[nodiscard]] s64 accuracy() const;

    /// Forgets the old comparisons, for a new connection. The time continues with no jump.
    void restart();

private:
    /// One comparison: the difference between the clocks, and the time in the network.
    struct Difference {
        s64 offset{0};
        s64 delay{0};
    };

    /// Gives the difference that is in use at a local time. The caller has the lock.
    [[nodiscard]] s64 offset_at(s64 local_ns) const;

    static constexpr usize window = 8;

    mutable std::mutex mutex_;
    std::array<Difference, window> last_{};
    usize count_{0};
    bool ready_{false};
    s64 start_local_{0};   ///< The local time when the move to target_ started.
    s64 start_offset_{0};  ///< The difference at that time.
    s64 target_{0};        ///< The difference that the clock moves to.
    s64 accuracy_{0};
};

}  // namespace dc::client
