// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The PIN of the locked full-screen mode. The lock stops the guests at the screen. It does not stop a person who can
/// change the files of the user.

#include <chrono>
#include <string>
#include <string_view>

#include <deckcast/base/settings.hpp>
#include <deckcast/base/types.hpp>

namespace dc::app {

/// A PIN as a hash with a random salt. The PIN itself is not saved.
struct PinHash {
    std::string salt;   ///< Random text.
    std::string hash;   ///< The PBKDF2-HMAC-SHA-256 hash of the PIN, in hexadecimal digits.
    u32 iterations{0};  ///< The number of iterations of the hash.

    /// Tells if there is no PIN.
    [[nodiscard]] bool empty() const noexcept { return hash.empty(); }
    /// Tells if a text is the PIN.
    [[nodiscard]] bool matches(std::string_view pin) const;

    /// Compares two hashes.
    friend bool operator==(const PinHash&, const PinHash&) = default;
};

/// The smallest and the largest number of digits of a PIN.
inline constexpr usize kMinPinDigits = 4;
inline constexpr usize kMaxPinDigits = 12;

/// Tells if a text can be a PIN: only digits, and not too short or too long.
[[nodiscard]] bool valid_pin(std::string_view pin) noexcept;
/// The number of hash iterations for a new PIN. A check takes some hundredths of a second.
inline constexpr u32 kPinIterations = 100'000;
/// Makes the hash of a PIN with a new salt. The tests use fewer iterations.
[[nodiscard]] PinHash make_pin(std::string_view pin, u32 iterations = kPinIterations);

/// The saved state of the lock.
struct LockState {
    PinHash pin;
    bool locked{false};

    /// Writes the state below "lock".
    void save(Settings& to) const;
    /// Reads the state. Damaged values give a state with no PIN.
    [[nodiscard]] static LockState load(const Settings& from);
};

/// Checks PINs, and makes the user wait after too many wrong ones.
class AttemptLimit {
public:
    using Time = std::chrono::steady_clock::time_point;

    /// Checks a text. Gives an empty text when it is the PIN, or a text for the user. After max_wrong wrong PINs, each
    /// PIN is refused for the time wait.
    [[nodiscard]] std::string check(const PinHash& pin, std::string_view typed, Time now);

    static constexpr int max_wrong = 5;
    static constexpr std::chrono::seconds wait{60};

private:
    int wrong_{0};
    Time blocked_until_{};
};

}  // namespace dc::app
