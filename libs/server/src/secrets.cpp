// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "secrets.hpp"

#include <deckcast/base/crypto.hpp>
#include <deckcast/server/random.hpp>

#include <openssl/rand.h>

#include <chrono>
#include <vector>

namespace dc::server {

/// Uses the random source of OpenSSL.
Result<std::string> random_hex(usize bytes) {
    std::vector<u8> random(bytes);
    if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1) {
        return fail(ErrorCode::internal, "The random source of OpenSSL failed.");
    }
    return to_hex(random);
}

namespace detail {

/// Reads the clock of the system.
s64 now_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// The scheme can have upper-case and lower-case letters.
std::string_view bearer(std::string_view header) noexcept {
    constexpr std::string_view scheme = "bearer ";
    if (header.size() < scheme.size()) {
        return {};
    }
    for (usize i = 0; i < scheme.size(); ++i) {
        const char c = header[i];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != scheme[i]) {
            return {};
        }
    }
    return header.substr(scheme.size());
}

}  // namespace detail

}  // namespace dc::server
