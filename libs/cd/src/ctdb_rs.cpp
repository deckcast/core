// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include "ctdb_rs.hpp"

#include <algorithm>

namespace dc::cd::detail {

namespace {

/// The field polynomial x^16 + x^12 + x^3 + x + 1.
constexpr u32 kFieldPoly = 0x1100BU;

/// Gives the coefficients of the generator (x + a^0)...(x + a^(n-1)), highest first, with the leading 1.
std::vector<u16> generator(int n) {
    const auto& gf = Gf16::get();
    std::vector<u16> g{1};
    for (int k = 0; k < n; ++k) {
        std::vector<u16> next(g.size() + 1, 0);
        for (usize j = 0; j < g.size(); ++j) {
            next[j] = static_cast<u16>(next[j] ^ g[j]);
            next[j + 1] = static_cast<u16>(next[j + 1] ^ gf.mul_exp(g[j], k));
        }
        g = std::move(next);
    }
    return g;
}

/// Gives the value of a polynomial (lowest coefficient first) at x^e.
u16 eval_at(const std::vector<u16>& p, int e) {
    const auto& gf = Gf16::get();
    u16 sum = 0;
    for (usize j = 0; j < p.size(); ++j) {
        sum = static_cast<u16>(sum ^ gf.mul_exp(p[j], gf_mod(s64{e} * static_cast<s64>(j))));
    }
    return sum;
}

/// Gives the error locator (lowest coefficient first) of the syndromes (Berlekamp-Massey).
std::vector<u16> locator(std::span<const u16> s) {
    const auto& gf = Gf16::get();
    std::vector<u16> c{1};
    std::vector<u16> b{1};
    usize l = 0;
    usize m = 1;
    u16 bd = 1;
    for (usize r = 0; r < s.size(); ++r) {
        u16 d = s[r];
        for (usize j = 1; j <= l && j < c.size(); ++j) {
            d = static_cast<u16>(d ^ gf.mul(c[j], s[r - j]));
        }
        if (d == 0) {
            ++m;
            continue;
        }
        const u16 coef = gf.div(d, bd);
        auto t = c;
        if (c.size() < b.size() + m) {
            c.resize(b.size() + m, 0);
        }
        for (usize j = 0; j < b.size(); ++j) {
            c[j + m] = static_cast<u16>(c[j + m] ^ gf.mul(coef, b[j]));
        }
        if (2 * l <= r) {
            l = r + 1 - l;
            b = std::move(t);
            bd = d;
            m = 1;
        } else {
            ++m;
        }
    }
    c.resize(l + 1, 0);
    return c;
}

}  // namespace

/// Makes the antilog table twice as long as the field, so that a sum of two logs needs no modulo.
Gf16::Gf16() : exp_(2 * static_cast<usize>(kGfMax) + 2, 0), log_(kGfMax + 1, 0) {
    u32 v = 1;
    for (int i = 0; i < kGfMax; ++i) {
        exp_[static_cast<usize>(i)] = static_cast<u16>(v);
        exp_[static_cast<usize>(i) + kGfMax] = static_cast<u16>(v);
        log_[v] = static_cast<u16>(i);
        v <<= 1U;
        if ((v & 0x10000U) != 0) {
            v ^= kFieldPoly;
        }
    }
    exp_[2 * static_cast<usize>(kGfMax)] = 1;
    exp_[2 * static_cast<usize>(kGfMax) + 1] = 2;
}

/// Makes the tables once.
const Gf16& Gf16::get() {
    static const Gf16 instance;
    return instance;
}

/// Multiplies each byte value with each generator coefficient.
const RsEncodeTable& RsEncodeTable::get() {
    static const RsEncodeTable table = [] {
        const auto& gf = Gf16::get();
        const auto g = generator(kRsMaxParity);
        RsEncodeTable t;
        for (usize v = 0; v < 256; ++v) {
            for (usize k = 0; k < kRsMaxParity; ++k) {
                t.low[v][k] = gf.mul(static_cast<u16>(v), g[k + 1]);
                t.high[v][k] = gf.mul(static_cast<u16>(v << 8U), g[k + 1]);
            }
        }
        return t;
    }();
    return table;
}

/// S_i = r(a^i) / a^(16 i), so S_i is the sum of r[k] * a^(-i (k + 1)).
void rs_syndromes(const std::array<u16, kRsMaxParity>& r, int n, std::span<u16> out) {
    const auto& gf = Gf16::get();
    for (int i = 0; i < n; ++i) {
        u16 s = 0;
        for (int k = 0; k < kRsMaxParity; ++k) {
            s = static_cast<u16>(s ^ gf.mul_exp(r[static_cast<usize>(k)], gf_mod(-s64{i} * (k + 1))));
        }
        out[static_cast<usize>(i)] = s;
    }
}

/// Solves the n linear equations S_i = sum of p[k] * a^(-i (k + 1)) by Gauss-Jordan elimination.
std::vector<u16> rs_parity(std::span<const u16> syndromes) {
    const auto& gf = Gf16::get();
    const usize n = syndromes.size();
    std::vector<std::vector<u16>> m(n, std::vector<u16>(n + 1, 0));
    for (usize i = 0; i < n; ++i) {
        for (usize k = 0; k < n; ++k) {
            m[i][k] = gf.pow(gf_mod(-static_cast<s64>(i) * static_cast<s64>(k + 1)));
        }
        m[i][n] = syndromes[i];
    }
    for (usize col = 0; col < n; ++col) {
        usize pivot = col;
        while (pivot < n && m[pivot][col] == 0) {
            ++pivot;
        }
        if (pivot == n) {
            return std::vector<u16>(n, 0);  // Not possible: the matrix is a Vandermonde matrix.
        }
        std::swap(m[col], m[pivot]);
        const u16 inv = gf.div(1, m[col][col]);
        for (auto& v : m[col]) {
            v = gf.mul(v, inv);
        }
        for (usize row = 0; row < n; ++row) {
            const u16 f = m[row][col];
            if (row == col || f == 0) {
                continue;
            }
            for (usize k = col; k <= n; ++k) {
                m[row][k] = static_cast<u16>(m[row][k] ^ gf.mul(f, m[col][k]));
            }
        }
    }
    std::vector<u16> p(n);
    for (usize i = 0; i < n; ++i) {
        p[i] = m[i][n];
    }
    return p;
}

/// Gives the degree of the locator.
int rs_error_count(std::span<const u16> syndromes) {
    return static_cast<int>(locator(syndromes).size()) - 1;
}

/// The locator has a root at a^(-p) for each wrong symbol at degree p. The value at X = a^p is
/// X * Omega(1/X) / Lambda'(1/X), with Omega = S * Lambda modulo x^n (the first root is a^0).
RsErrors rs_find_errors(std::span<const u16> syndromes, int positions) {
    const auto& gf = Gf16::get();
    RsErrors out;
    const auto lambda = locator(syndromes);
    out.count = static_cast<int>(lambda.size()) - 1;
    if (out.count == 0) {
        out.ok = true;
        return out;
    }
    if (2 * static_cast<usize>(out.count) > syndromes.size()) {
        return out;
    }
    // Chien search: term j is lambda[j] * a^(-j p); each step multiplies it by a^(-j).
    std::vector<int> term_log(lambda.size(), -1);
    for (usize j = 0; j < lambda.size(); ++j) {
        if (lambda[j] != 0) {
            term_log[j] = gf.log(lambda[j]);
        }
    }
    for (int p = 0; p < positions && static_cast<int>(out.positions.size()) < out.count; ++p) {
        u16 sum = 0;
        for (usize j = 0; j < lambda.size(); ++j) {
            if (term_log[j] >= 0) {
                sum = static_cast<u16>(sum ^ gf.pow(term_log[j]));
                term_log[j] = gf_mod(term_log[j] - static_cast<int>(j));
            }
        }
        if (sum == 0) {
            out.positions.push_back(p);
        }
    }
    if (static_cast<int>(out.positions.size()) != out.count) {
        out.positions.clear();
        return out;
    }
    // Omega = S * Lambda modulo x^n.
    std::vector<u16> omega(syndromes.size(), 0);
    for (usize i = 0; i < syndromes.size(); ++i) {
        for (usize j = 0; j < lambda.size() && i + j < omega.size(); ++j) {
            omega[i + j] = static_cast<u16>(omega[i + j] ^ gf.mul(syndromes[i], lambda[j]));
        }
    }
    // The formal derivative keeps the odd terms: Lambda'(x) = sum of lambda[j] x^(j-1), j odd.
    std::vector<u16> deriv(lambda.size() > 1 ? lambda.size() - 1 : 1, 0);
    for (usize j = 1; j < lambda.size(); j += 2) {
        deriv[j - 1] = lambda[j];
    }
    for (const int p : out.positions) {
        const int inv = gf_mod(-p);
        const u16 num = eval_at(omega, inv);
        const u16 den = eval_at(deriv, inv);
        if (den == 0) {
            out.positions.clear();
            out.values.clear();
            return out;
        }
        out.values.push_back(gf.mul_exp(gf.div(num, den), p));
    }
    out.ok = std::all_of(out.values.begin(), out.values.end(), [](u16 v) { return v != 0; });
    return out;
}

}  // namespace dc::cd::detail
