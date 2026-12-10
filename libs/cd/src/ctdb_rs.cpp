// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ctdb_rs.hpp"

#include <algorithm>

namespace dc::cd::detail {

namespace {

/// The field polynomial x^16 + x^12 + x^3 + x + 1.
constexpr std::uint32_t kFieldPoly = 0x1100BU;

/// Gives the coefficients of the generator (x + a^0)...(x + a^(n-1)), highest first, with the leading 1.
std::vector<std::uint16_t> generator(int n) {
    const auto& gf = Gf16::get();
    std::vector<std::uint16_t> g{1};
    for (int k = 0; k < n; ++k) {
        std::vector<std::uint16_t> next(g.size() + 1, 0);
        for (std::size_t j = 0; j < g.size(); ++j) {
            next[j] = static_cast<std::uint16_t>(next[j] ^ g[j]);
            next[j + 1] = static_cast<std::uint16_t>(next[j + 1] ^ gf.mul_exp(g[j], k));
        }
        g = std::move(next);
    }
    return g;
}

/// Gives the value of a polynomial (lowest coefficient first) at x^e.
std::uint16_t eval_at(const std::vector<std::uint16_t>& p, int e) {
    const auto& gf = Gf16::get();
    std::uint16_t sum = 0;
    for (std::size_t j = 0; j < p.size(); ++j) {
        sum =
            static_cast<std::uint16_t>(sum ^ gf.mul_exp(p[j], gf_mod(std::int64_t{e} * static_cast<std::int64_t>(j))));
    }
    return sum;
}

/// Gives the error locator (lowest coefficient first) of the syndromes (Berlekamp-Massey).
std::vector<std::uint16_t> locator(std::span<const std::uint16_t> s) {
    const auto& gf = Gf16::get();
    std::vector<std::uint16_t> c{1};
    std::vector<std::uint16_t> b{1};
    std::size_t l = 0;
    std::size_t m = 1;
    std::uint16_t bd = 1;
    for (std::size_t r = 0; r < s.size(); ++r) {
        std::uint16_t d = s[r];
        for (std::size_t j = 1; j <= l && j < c.size(); ++j) {
            d = static_cast<std::uint16_t>(d ^ gf.mul(c[j], s[r - j]));
        }
        if (d == 0) {
            ++m;
            continue;
        }
        const std::uint16_t coef = gf.div(d, bd);
        auto t = c;
        if (c.size() < b.size() + m) {
            c.resize(b.size() + m, 0);
        }
        for (std::size_t j = 0; j < b.size(); ++j) {
            c[j + m] = static_cast<std::uint16_t>(c[j + m] ^ gf.mul(coef, b[j]));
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
Gf16::Gf16() : exp_(2 * static_cast<std::size_t>(kGfMax) + 2, 0), log_(kGfMax + 1, 0) {
    std::uint32_t v = 1;
    for (int i = 0; i < kGfMax; ++i) {
        exp_[static_cast<std::size_t>(i)] = static_cast<std::uint16_t>(v);
        exp_[static_cast<std::size_t>(i) + kGfMax] = static_cast<std::uint16_t>(v);
        log_[v] = static_cast<std::uint16_t>(i);
        v <<= 1U;
        if ((v & 0x10000U) != 0) {
            v ^= kFieldPoly;
        }
    }
    exp_[2 * static_cast<std::size_t>(kGfMax)] = 1;
    exp_[2 * static_cast<std::size_t>(kGfMax) + 1] = 2;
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
        for (std::size_t v = 0; v < 256; ++v) {
            for (std::size_t k = 0; k < kRsMaxParity; ++k) {
                t.low[v][k] = gf.mul(static_cast<std::uint16_t>(v), g[k + 1]);
                t.high[v][k] = gf.mul(static_cast<std::uint16_t>(v << 8U), g[k + 1]);
            }
        }
        return t;
    }();
    return table;
}

/// S_i = r(a^i) / a^(16 i), so S_i is the sum of r[k] * a^(-i (k + 1)).
void rs_syndromes(const std::array<std::uint16_t, kRsMaxParity>& r, int n, std::span<std::uint16_t> out) {
    const auto& gf = Gf16::get();
    for (int i = 0; i < n; ++i) {
        std::uint16_t s = 0;
        for (int k = 0; k < kRsMaxParity; ++k) {
            s = static_cast<std::uint16_t>(
                s ^ gf.mul_exp(r[static_cast<std::size_t>(k)], gf_mod(-std::int64_t{i} * (k + 1))));
        }
        out[static_cast<std::size_t>(i)] = s;
    }
}

/// Solves the n linear equations S_i = sum of p[k] * a^(-i (k + 1)) by Gauss-Jordan elimination.
std::vector<std::uint16_t> rs_parity(std::span<const std::uint16_t> syndromes) {
    const auto& gf = Gf16::get();
    const std::size_t n = syndromes.size();
    std::vector<std::vector<std::uint16_t>> m(n, std::vector<std::uint16_t>(n + 1, 0));
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < n; ++k) {
            m[i][k] = gf.pow(gf_mod(-static_cast<std::int64_t>(i) * static_cast<std::int64_t>(k + 1)));
        }
        m[i][n] = syndromes[i];
    }
    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot = col;
        while (pivot < n && m[pivot][col] == 0) {
            ++pivot;
        }
        if (pivot == n) {
            return std::vector<std::uint16_t>(n, 0);  // Not possible: the matrix is a Vandermonde matrix.
        }
        std::swap(m[col], m[pivot]);
        const std::uint16_t inv = gf.div(1, m[col][col]);
        for (auto& v : m[col]) {
            v = gf.mul(v, inv);
        }
        for (std::size_t row = 0; row < n; ++row) {
            const std::uint16_t f = m[row][col];
            if (row == col || f == 0) {
                continue;
            }
            for (std::size_t k = col; k <= n; ++k) {
                m[row][k] = static_cast<std::uint16_t>(m[row][k] ^ gf.mul(f, m[col][k]));
            }
        }
    }
    std::vector<std::uint16_t> p(n);
    for (std::size_t i = 0; i < n; ++i) {
        p[i] = m[i][n];
    }
    return p;
}

/// Gives the degree of the locator.
int rs_error_count(std::span<const std::uint16_t> syndromes) {
    return static_cast<int>(locator(syndromes).size()) - 1;
}

/// The locator has a root at a^(-p) for each wrong symbol at degree p. The value at X = a^p is
/// X * Omega(1/X) / Lambda'(1/X), with Omega = S * Lambda modulo x^n (the first root is a^0).
RsErrors rs_find_errors(std::span<const std::uint16_t> syndromes, int positions) {
    const auto& gf = Gf16::get();
    RsErrors out;
    const auto lambda = locator(syndromes);
    out.count = static_cast<int>(lambda.size()) - 1;
    if (out.count == 0) {
        out.ok = true;
        return out;
    }
    if (2 * static_cast<std::size_t>(out.count) > syndromes.size()) {
        return out;
    }
    // Chien search: term j is lambda[j] * a^(-j p); each step multiplies it by a^(-j).
    std::vector<int> term_log(lambda.size(), -1);
    for (std::size_t j = 0; j < lambda.size(); ++j) {
        if (lambda[j] != 0) {
            term_log[j] = gf.log(lambda[j]);
        }
    }
    for (int p = 0; p < positions && static_cast<int>(out.positions.size()) < out.count; ++p) {
        std::uint16_t sum = 0;
        for (std::size_t j = 0; j < lambda.size(); ++j) {
            if (term_log[j] >= 0) {
                sum = static_cast<std::uint16_t>(sum ^ gf.pow(term_log[j]));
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
    std::vector<std::uint16_t> omega(syndromes.size(), 0);
    for (std::size_t i = 0; i < syndromes.size(); ++i) {
        for (std::size_t j = 0; j < lambda.size() && i + j < omega.size(); ++j) {
            omega[i + j] = static_cast<std::uint16_t>(omega[i + j] ^ gf.mul(syndromes[i], lambda[j]));
        }
    }
    // The formal derivative keeps the odd terms: Lambda'(x) = sum of lambda[j] x^(j-1), j odd.
    std::vector<std::uint16_t> deriv(lambda.size() > 1 ? lambda.size() - 1 : 1, 0);
    for (std::size_t j = 1; j < lambda.size(); j += 2) {
        deriv[j - 1] = lambda[j];
    }
    for (const int p : out.positions) {
        const int inv = gf_mod(-p);
        const std::uint16_t num = eval_at(omega, inv);
        const std::uint16_t den = eval_at(deriv, inv);
        if (den == 0) {
            out.positions.clear();
            out.values.clear();
            return out;
        }
        out.values.push_back(gf.mul_exp(gf.div(num, den), p));
    }
    out.ok = std::all_of(out.values.begin(), out.values.end(), [](std::uint16_t v) { return v != 0; });
    return out;
}

}  // namespace dc::cd::detail
