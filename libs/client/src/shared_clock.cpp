// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/shared_clock.hpp>

#include <deckcast/base/clock.hpp>

#include <algorithm>
#include <charconv>
#include <cstdlib>

namespace dc::client {

namespace {

constexpr std::string_view prefix = "clock ";

/// The clock moves 1 ns in this number of ns.
constexpr s64 move_step = 1000;

/// A larger difference is a new clock and not an error.
constexpr s64 jump_ns = 1'000'000'000;

/// Reads whole numbers with one space between them. Gives false when the text has a different form.
template <usize N>
bool read_numbers(std::string_view text, std::array<s64, N>& out) {
    const char* at = text.data();
    const char* end = at + text.size();
    for (usize i = 0; i < N; ++i) {
        if (i != 0 && (at == end || *at++ != ' ')) {
            return false;
        }
        const auto [next, error] = std::from_chars(at, end, out[i]);
        if (error != std::errc{}) {
            return false;
        }
        at = next;
    }
    return at == end;
}

}  // namespace

/// Writes the prefix and the time.
std::string clock_request(s64 local_ns) {
    return std::string(prefix) + std::to_string(local_ns);
}

/// Adds the two times of the server.
std::optional<std::string> clock_reply(std::string_view request, s64 received_ns, s64 answered_ns) {
    std::array<s64, 1> sent{};
    if (!is_clock_message(request) || !read_numbers(request.substr(prefix.size()), sent)) {
        return std::nullopt;
    }
    return clock_request(sent[0]) + " " + std::to_string(received_ns) + " " + std::to_string(answered_ns);
}

/// Reads the three times and adds the local time.
std::optional<ClockSample> read_clock_reply(std::string_view reply, s64 local_ns) {
    std::array<s64, 3> times{};
    if (!is_clock_message(reply) || !read_numbers(reply.substr(prefix.size()), times)) {
        return std::nullopt;
    }
    return ClockSample{times[0], times[1], times[2], local_ns};
}

/// Compares the prefix. The messages of the programs are JSON, so they never start with it.
bool is_clock_message(std::string_view message) noexcept {
    return message.starts_with(prefix);
}

/// Calculates the difference as NTP does (RFC 5905), then selects the best of the last ones.
void SharedClock::add(const ClockSample& sample) {
    // Subtract first: the clocks can have starts that are far apart, and a sum of times could be too large.
    const s64 there = sample.received - sample.sent;
    const s64 back = sample.answered - sample.reply_local;
    const Difference difference{back + (there - back) / 2,
                                (sample.reply_local - sample.sent) - (sample.answered - sample.received)};
    const std::lock_guard lock(mutex_);
    if (ready_ && std::abs(difference.offset - offset_at(sample.reply_local)) > jump_ns) {
        ready_ = false;
        count_ = 0;
    }
    last_[count_++ % window] = difference;
    const auto end = last_.begin() + static_cast<ssize>((std::min)(count_, window));
    const Difference best =
        *std::min_element(last_.begin(), end, [](const auto& a, const auto& b) { return a.delay < b.delay; });
    start_offset_ = ready_ ? offset_at(sample.reply_local) : best.offset;
    start_local_ = sample.reply_local;
    target_ = best.offset;
    accuracy_ = (std::max)(best.delay, s64{0}) / 2;
    ready_ = true;
}

/// Adds the difference.
s64 SharedClock::server_time(s64 local_ns) const {
    const std::lock_guard lock(mutex_);
    return local_ns + offset_at(local_ns);
}

/// Uses the monotonic clock of this computer.
s64 SharedClock::now() const {
    return server_time(monotonic_ns());
}

/// Reads the mark.
bool SharedClock::ready() const {
    const std::lock_guard lock(mutex_);
    return ready_;
}

/// Reads the value of the last selection.
s64 SharedClock::accuracy() const {
    const std::lock_guard lock(mutex_);
    return accuracy_;
}

/// Keeps the difference, and lets the next comparison be the best one.
void SharedClock::restart() {
    const std::lock_guard lock(mutex_);
    count_ = 0;
}

/// Limits the move by the time that passed.
s64 SharedClock::offset_at(s64 local_ns) const {
    const s64 most = (std::max)(local_ns - start_local_, s64{0}) / move_step;
    return start_offset_ + std::clamp(target_ - start_offset_, -most, most);
}

}  // namespace dc::client
