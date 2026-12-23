// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/cdg.hpp>

#include <array>
#include <utility>

namespace dc::formats {

namespace {

/// The field GF(64) with the primitive polynomial x^6 + x + 1, as log and antilog tables.
struct Gf64 {
    std::array<u8, 126> exp{};  ///< a^i for i from 0 to 125 (twice the period, for sums of logs).
    std::array<u8, 64> log{};   ///< log_a(x) for x from 1 to 63.

    /// Fills the tables: a is x, and x^6 becomes x + 1.
    constexpr Gf64() {
        unsigned v = 1;
        for (usize i = 0; i < 63; ++i) {
            exp[i] = static_cast<u8>(v);
            exp[i + 63] = static_cast<u8>(v);
            log[v] = static_cast<u8>(i);
            v <<= 1U;
            if ((v & 0x40U) != 0) {
                v ^= 0x43U;
            }
        }
    }

    /// Multiplies two elements.
    [[nodiscard]] constexpr u8 mul(u8 a, u8 b) const noexcept {
        return a == 0 || b == 0 ? 0 : exp[static_cast<usize>(log[a]) + log[b]];
    }

    /// Gives a^e for e of 0 or more.
    [[nodiscard]] constexpr u8 pow(usize e) const noexcept { return exp[e % 63]; }

    /// Gives the inverse of an element that is not 0.
    [[nodiscard]] constexpr u8 inv(u8 a) const noexcept { return exp[(63U - static_cast<usize>(log[a])) % 63U]; }
};

constexpr Gf64 gf;

/// The weight of symbol i in syndrome j of a code of n symbols: a^(j * (n - 1 - i)) in the forward
/// order (symbol 0 is the highest power), a^(j * i) in the backward order.
u8 weight(usize i, usize j, usize n, bool backward) noexcept {
    return gf.pow(j * (backward ? i : n - 1 - i));
}

/// Tells if the first `roots` syndromes of the first n symbols are 0.
bool syndromes_zero(std::span<const u8> c, usize n, usize roots, bool backward) noexcept {
    for (usize j = 0; j < roots; ++j) {
        u8 s = 0;
        for (usize i = 0; i < n; ++i) {
            s ^= gf.mul(static_cast<u8>(c[i] & 0x3FU), weight(i, j, n, backward));
        }
        if (s != 0) {
            return false;
        }
    }
    return true;
}

/// Sets the last k of the first n symbols so that the first k syndromes (forward order) are 0. It
/// solves the k linear equations over GF(64) by Gaussian elimination.
void solve_parity(std::span<u8> c, usize n, usize k) noexcept {
    std::array<std::array<u8, 5>, 4> m{};  // k rows of k unknowns and the right side.
    for (usize j = 0; j < k; ++j) {
        u8 rhs = 0;
        for (usize i = 0; i < n - k; ++i) {
            rhs ^= gf.mul(c[i], weight(i, j, n, false));
        }
        for (usize u = 0; u < k; ++u) {
            m[j][u] = weight(n - k + u, j, n, false);
        }
        m[j][k] = rhs;
    }
    for (usize col = 0; col < k; ++col) {
        usize pivot = col;
        while (pivot < k && m[pivot][col] == 0) {
            ++pivot;
        }
        if (pivot == k) {
            return;  // Not reached: the weights make a Vandermonde system.
        }
        std::swap(m[col], m[pivot]);
        const u8 inv = gf.inv(m[col][col]);
        for (usize x = col; x <= k; ++x) {
            m[col][x] = gf.mul(m[col][x], inv);
        }
        for (usize r = 0; r < k; ++r) {
            if (r != col && m[r][col] != 0) {
                const u8 f = m[r][col];
                for (usize x = col; x <= k; ++x) {
                    m[r][x] ^= gf.mul(f, m[col][x]);
                }
            }
        }
    }
    for (usize u = 0; u < k; ++u) {
        c[n - k + u] = m[u][k];
    }
}

}  // namespace

/// Checks Q over symbols 0 to 3 and P over symbols 0 to 23, in the forward or the backward order.
bool cdg_parity_ok(std::span<const u8> pack) noexcept {
    if (pack.size() < cdg_pack_bytes) {
        return false;
    }
    for (const bool backward : {false, true}) {
        if (syndromes_zero(pack, 4, 2, backward) && syndromes_zero(pack, cdg_pack_bytes, 4, backward)) {
            return true;
        }
    }
    return false;
}

/// Clears bits 7 and 6, then solves Q (it covers symbols 0 to 3) and P (it covers Q too).
void cdg_add_parity(std::span<u8> pack) noexcept {
    if (pack.size() < cdg_pack_bytes) {
        return;
    }
    for (usize i = 0; i < cdg_pack_bytes; ++i) {
        pack[i] &= 0x3FU;
    }
    solve_parity(pack, 4, 2);
    solve_parity(pack, cdg_pack_bytes, 4);
}

}  // namespace dc::formats
