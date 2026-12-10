// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Reed-Solomon arithmetic of the CTDB repair data, for the use of ctdb.cpp only.
///
/// The field is GF(2^16) with the polynomial x^16 + x^12 + x^3 + x + 1 (0x1100B) and the primitive
/// element a = x. The code of each column has the roots a^0 to a^(n-1). The syndrome S_i of a column
/// with the data symbols d_0 to d_(K-1) is d_0 * a^(i(K-1)) + ... + d_(K-1): the data polynomial at a^i,
/// with the last symbol at degree 0.

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace dc::cd::detail {

/// The number of non-zero elements of the field.
inline constexpr int kGfMax = 65535;

/// The largest number of syndromes of a column.
inline constexpr int kRsMaxParity = 16;

/// The log and antilog tables of GF(2^16).
class Gf16 {
public:
    /// Gives the tables, made on the first call.
    [[nodiscard]] static const Gf16& get();

    /// Gives a * b.
    [[nodiscard]] std::uint16_t mul(std::uint16_t a, std::uint16_t b) const noexcept {
        return a == 0 || b == 0 ? 0 : exp_[static_cast<std::size_t>(log_[a]) + log_[b]];
    }

    /// Gives a * x^e, for e from 0 to kGfMax - 1.
    [[nodiscard]] std::uint16_t mul_exp(std::uint16_t a, int e) const noexcept {
        return a == 0 ? 0 : exp_[static_cast<std::size_t>(log_[a]) + static_cast<std::size_t>(e)];
    }

    /// Gives a / b. b must not be 0.
    [[nodiscard]] std::uint16_t div(std::uint16_t a, std::uint16_t b) const noexcept {
        return a == 0 ? 0 : exp_[static_cast<std::size_t>(log_[a]) + kGfMax - log_[b]];
    }

    /// Gives x^e, for e from 0 to 2 * kGfMax - 1.
    [[nodiscard]] std::uint16_t pow(int e) const noexcept { return exp_[static_cast<std::size_t>(e)]; }

    /// Gives the log of a. a must not be 0.
    [[nodiscard]] int log(std::uint16_t a) const noexcept { return log_[a]; }

private:
    /// Fills the tables.
    Gf16();

    std::vector<std::uint16_t> exp_;
    std::vector<std::uint16_t> log_;
};

/// Gives e modulo kGfMax, in the range 0 to kGfMax - 1, for any e.
[[nodiscard]] constexpr int gf_mod(std::int64_t e) noexcept {
    const auto m = e % kGfMax;
    return static_cast<int>(m < 0 ? m + kGfMax : m);
}

/// The table of the encoder: the product of each byte value (low and high byte) with the coefficients
/// of the generator polynomial of degree 16, highest first, with no leading 1.
struct RsEncodeTable {
    /// Gives the table, made on the first call.
    [[nodiscard]] static const RsEncodeTable& get();

    std::array<std::array<std::uint16_t, kRsMaxParity>, 256> low{};   ///< For the low byte of the feedback.
    std::array<std::array<std::uint16_t, kRsMaxParity>, 256> high{};  ///< For the high byte of the feedback.
};

/// Adds one data symbol to the remainder (degree 16) of a column: the shift register of the encoder.
/// r[0] is the highest coefficient.
inline void rs_feed(std::array<std::uint16_t, kRsMaxParity>& r, std::uint16_t d, const RsEncodeTable& t) noexcept {
    const auto f = static_cast<std::uint16_t>(r[0] ^ d);
    const auto& lo = t.low[f & 0xFFU];
    const auto& hi = t.high[f >> 8U];
    for (std::size_t k = 0; k + 1 < kRsMaxParity; ++k) {
        r[k] = static_cast<std::uint16_t>(r[k + 1] ^ lo[k] ^ hi[k]);
    }
    r[kRsMaxParity - 1] = static_cast<std::uint16_t>(lo[kRsMaxParity - 1] ^ hi[kRsMaxParity - 1]);
}

/// Gives the first n syndromes (n up to 16) of a column from its remainder of degree 16.
void rs_syndromes(const std::array<std::uint16_t, kRsMaxParity>& r, int n, std::span<std::uint16_t> out);

/// Gives the n parity symbols of a code with n roots (r[0] the highest) from the first n syndromes of
/// the data. It is the opposite of rs_syndromes for a remainder of degree n.
[[nodiscard]] std::vector<std::uint16_t> rs_parity(std::span<const std::uint16_t> syndromes);

/// The errors of one column.
struct RsErrors {
    int count{0};                       ///< The number of errors, from the degree of the locator.
    bool ok{false};                     ///< True when the locator has count roots in the positions.
    std::vector<int> positions;         ///< The degree of each wrong symbol (0 is the last data symbol).
    std::vector<std::uint16_t> values;  ///< The value to add to each wrong symbol.
};

/// Gives the degree of the error locator for the error syndromes (Berlekamp-Massey).
[[nodiscard]] int rs_error_count(std::span<const std::uint16_t> syndromes);

/// Finds the errors of a column with `positions` data symbols from its error syndromes: the locator
/// (Berlekamp-Massey), its roots (Chien search) and the values (Forney). ok is false when there are
/// more than n/2 errors, or when the locator does not have all its roots in the positions.
[[nodiscard]] RsErrors rs_find_errors(std::span<const std::uint16_t> syndromes, int positions);

}  // namespace dc::cd::detail
