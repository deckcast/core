// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/slow_key.hpp>

#include <openssl/crypto.h>
#include <openssl/evp.h>

namespace dc::client {

/// Uses OpenSSL. The limit of the memory also protects against a damaged cost in a database.
Result<std::array<u8, 32>> slow_key(std::string_view secret, std::string_view salt, SlowKeyCost cost) {
    constexpr u64 most_memory = u64{256} << 20U;
    std::array<u8, 32> key{};
    if (salt.empty() || cost.log_n == 0 || cost.log_n > 24 ||
        EVP_PBE_scrypt(secret.data(), secret.size(), reinterpret_cast<const unsigned char*>(salt.data()), salt.size(),
                       u64{1} << cost.log_n, cost.r, cost.p, most_memory, key.data(), key.size()) != 1) {
        return Error{ErrorCode::invalid_argument, "Cannot make a key from the secret."};
    }
    return key;
}

/// Uses the comparison of OpenSSL.
bool same_secret(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

}  // namespace dc::client
