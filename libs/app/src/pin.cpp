// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/pin.hpp>

#include <deckcast/base/crypto.hpp>

#include <algorithm>
#include <array>
#include <random>

namespace dc::app {

namespace {

/// The largest number of iterations in a file. A damaged file must not stop the program for a long time.
constexpr u32 kMaxIterations = 1'000'000;

}  // namespace

/// Compares all characters, so that the time does not show how many are right.
bool PinHash::matches(std::string_view pin) const {
    if (empty()) {
        return false;
    }
    const std::string other = to_hex(pbkdf2_sha256(pin, salt, iterations));
    u32 difference = other.size() == hash.size() ? 0 : 1;
    for (usize i = 0; i < std::min(other.size(), hash.size()); ++i) {
        difference |= static_cast<u32>(static_cast<u8>(other[i]) ^ static_cast<u8>(hash[i]));
    }
    return difference == 0;
}

/// Accepts only the digits 0 to 9.
bool valid_pin(std::string_view pin) noexcept {
    return pin.size() >= kMinPinDigits && pin.size() <= kMaxPinDigits &&
           std::ranges::all_of(pin, [](char c) { return c >= '0' && c <= '9'; });
}

/// Gets 16 random bytes from the system.
PinHash make_pin(std::string_view pin, u32 iterations) {
    std::random_device random;
    std::array<u8, 16> bytes{};
    std::ranges::generate(bytes, [&random] { return static_cast<u8>(random() & 0xFFU); });
    PinHash out{.salt = to_hex(bytes), .hash = {}, .iterations = iterations};
    out.hash = to_hex(pbkdf2_sha256(pin, out.salt, out.iterations));
    return out;
}

/// Writes empty texts when there is no PIN, so that an old PIN goes away.
void LockState::save(Settings& to) const {
    to.set("lock.locked", locked);
    to.set("lock.salt", pin.salt);
    to.set("lock.hash", pin.hash);
    to.set("lock.iterations", static_cast<s64>(pin.iterations));
}

/// A number of iterations out of the limits means that the file is damaged.
LockState LockState::load(const Settings& from) {
    const s64 iterations = from.get_int("lock.iterations", 0);
    if (iterations < 1 || iterations > s64{kMaxIterations}) {
        return {};
    }
    return {.pin = {.salt = from.get_string("lock.salt", {}),
                    .hash = from.get_string("lock.hash", {}),
                    .iterations = static_cast<u32>(iterations)},
            .locked = from.get_bool("lock.locked", false)};
}

/// Starts to count again after the wait.
std::string AttemptLimit::check(const PinHash& pin, std::string_view typed, Time now) {
    if (now < blocked_until_) {
        const auto seconds = std::chrono::ceil<std::chrono::seconds>(blocked_until_ - now).count();
        return "Too many wrong PINs. Try again in " + std::to_string(seconds) + " s.";
    }
    if (pin.matches(typed)) {
        wrong_ = 0;
        return {};
    }
    if (++wrong_ >= max_wrong) {
        wrong_ = 0;
        blocked_until_ = now + wait;
        return "Too many wrong PINs. Try again in " + std::to_string(wait.count()) + " s.";
    }
    return "The PIN is wrong.";
}

}  // namespace dc::app
