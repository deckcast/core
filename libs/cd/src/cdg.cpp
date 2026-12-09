// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/cd/cdg.hpp>

#include <algorithm>
#include <array>

namespace dc::cd {

namespace {

/// The field GF(64) with the primitive polynomial x^6 + x + 1, as log and antilog tables.
struct Gf64 {
    std::array<std::uint8_t, 126> exp{};  ///< a^i for i from 0 to 125 (twice the period, for sums of logs).
    std::array<std::uint8_t, 64> log{};   ///< log_a(x) for x from 1 to 63.

    /// Fills the tables: a is x, and x^6 becomes x + 1.
    constexpr Gf64() {
        unsigned v = 1;
        for (std::size_t i = 0; i < 63; ++i) {
            exp[i] = static_cast<std::uint8_t>(v);
            exp[i + 63] = static_cast<std::uint8_t>(v);
            log[v] = static_cast<std::uint8_t>(i);
            v <<= 1U;
            if ((v & 0x40U) != 0) {
                v ^= 0x43U;
            }
        }
    }

    /// Multiplies two elements.
    [[nodiscard]] constexpr std::uint8_t mul(std::uint8_t a, std::uint8_t b) const noexcept {
        return a == 0 || b == 0 ? 0 : exp[static_cast<std::size_t>(log[a]) + log[b]];
    }

    /// Gives a^e for e of 0 or more.
    [[nodiscard]] constexpr std::uint8_t pow(std::size_t e) const noexcept { return exp[e % 63]; }

    /// Gives the inverse of an element that is not 0.
    [[nodiscard]] constexpr std::uint8_t inv(std::uint8_t a) const noexcept {
        return exp[(63U - static_cast<std::size_t>(log[a])) % 63U];
    }
};

constexpr Gf64 gf;

/// Gives the position that symbol n of a pack has after the swap of 1 and 18, 2 and 5, 3 and 23.
constexpr std::size_t swap_pos(std::size_t n) noexcept {
    switch (n) {
        case 1: return 18;
        case 18: return 1;
        case 2: return 5;
        case 5: return 2;
        case 3: return 23;
        case 23: return 3;
        default: return n;
    }
}

/// The weight of symbol i in syndrome j of a code of n symbols: a^(j * (n - 1 - i)) in the forward
/// order (symbol 0 is the highest power), a^(j * i) in the backward order.
std::uint8_t weight(std::size_t i, std::size_t j, std::size_t n, bool backward) noexcept {
    return gf.pow(j * (backward ? i : n - 1 - i));
}

/// Tells if the first `roots` syndromes of the first n symbols are 0.
bool syndromes_zero(std::span<const std::uint8_t> c, std::size_t n, std::size_t roots, bool backward) noexcept {
    for (std::size_t j = 0; j < roots; ++j) {
        std::uint8_t s = 0;
        for (std::size_t i = 0; i < n; ++i) {
            s ^= gf.mul(static_cast<std::uint8_t>(c[i] & 0x3FU), weight(i, j, n, backward));
        }
        if (s != 0) {
            return false;
        }
    }
    return true;
}

/// Sets the last k of the first n symbols so that the first k syndromes (forward order) are 0. It
/// solves the k linear equations over GF(64) by Gaussian elimination.
void solve_parity(std::span<std::uint8_t> c, std::size_t n, std::size_t k) noexcept {
    std::array<std::array<std::uint8_t, 5>, 4> m{};  // k rows of k unknowns and the right side.
    for (std::size_t j = 0; j < k; ++j) {
        std::uint8_t rhs = 0;
        for (std::size_t i = 0; i < n - k; ++i) {
            rhs ^= gf.mul(c[i], weight(i, j, n, false));
        }
        for (std::size_t u = 0; u < k; ++u) {
            m[j][u] = weight(n - k + u, j, n, false);
        }
        m[j][k] = rhs;
    }
    for (std::size_t col = 0; col < k; ++col) {
        std::size_t pivot = col;
        while (pivot < k && m[pivot][col] == 0) {
            ++pivot;
        }
        if (pivot == k) {
            return;  // Not reached: the weights make a Vandermonde system.
        }
        std::swap(m[col], m[pivot]);
        const std::uint8_t inv = gf.inv(m[col][col]);
        for (std::size_t x = col; x <= k; ++x) {
            m[col][x] = gf.mul(m[col][x], inv);
        }
        for (std::size_t r = 0; r < k; ++r) {
            if (r != col && m[r][col] != 0) {
                const std::uint8_t f = m[r][col];
                for (std::size_t x = col; x <= k; ++x) {
                    m[r][x] ^= gf.mul(f, m[col][x]);
                }
            }
        }
    }
    for (std::size_t u = 0; u < k; ++u) {
        c[n - k + u] = m[u][k];
    }
}

/// Tells if a layout has 12 bytes for each channel.
constexpr bool channel_form(RwLayout layout) noexcept {
    return layout == RwLayout::channel_packs || layout == RwLayout::channel_swap_delay ||
           layout == RwLayout::channel_delay_swap;
}

/// Gives the pack and the symbol where raw symbol n of pack p is, for a layout.
constexpr std::pair<std::size_t, std::size_t> source_of(RwLayout layout, std::size_t p, std::size_t n) noexcept {
    switch (layout) {
        case RwLayout::swap_delay:
        case RwLayout::channel_swap_delay: {
            const std::size_t pos = swap_pos(n);
            return {p + pos % 8, pos};
        }
        case RwLayout::delay_swap:
        case RwLayout::channel_delay_swap: return {p + n % 8, swap_pos(n)};
        case RwLayout::packs:
        case RwLayout::channel_packs: break;
    }
    return {p, n};
}

/// Tells if a layout is interleaved, so that a pack needs later packs.
constexpr bool interleaved(RwLayout layout) noexcept {
    return layout != RwLayout::packs && layout != RwLayout::channel_packs;
}

}  // namespace

/// Names the layouts for logs.
const char* to_string(RwLayout layout) noexcept {
    switch (layout) {
        case RwLayout::packs: return "packs";
        case RwLayout::swap_delay: return "interleaved (swap, then delay)";
        case RwLayout::delay_swap: return "interleaved (delay, then swap)";
        case RwLayout::channel_packs: return "channels, packs";
        case RwLayout::channel_swap_delay: return "channels, interleaved (swap, then delay)";
        case RwLayout::channel_delay_swap: return "channels, interleaved (delay, then swap)";
    }
    return "unknown";
}

/// Checks Q over symbols 0 to 3 and P over symbols 0 to 23, in the forward or the backward order.
bool cdg_parity_ok(std::span<const std::uint8_t> pack) noexcept {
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
void cdg_add_parity(std::span<std::uint8_t> pack) noexcept {
    if (pack.size() < cdg_pack_bytes) {
        return;
    }
    for (std::size_t i = 0; i < cdg_pack_bytes; ++i) {
        pack[i] &= 0x3FU;
    }
    solve_parity(pack, 4, 2);
    solve_parity(pack, cdg_pack_bytes, 4);
}

/// Takes bit 7 - k % 8 of byte k / 8 of each channel, and puts channel c in bit 7 - c of symbol k.
void channels_to_symbols(std::span<const std::uint8_t> channels, std::span<std::uint8_t> symbols) noexcept {
    for (std::size_t k = 0; k < subchannel_sector_bytes; ++k) {
        unsigned v = 0;
        for (std::size_t c = 0; c < 8; ++c) {
            const unsigned bit = (channels[c * 12 + k / 8] >> (7U - k % 8)) & 1U;
            v |= bit << (7U - c);
        }
        symbols[k] = static_cast<std::uint8_t>(v);
    }
}

/// The reverse of channels_to_symbols.
void symbols_to_channels(std::span<const std::uint8_t> symbols, std::span<std::uint8_t> channels) noexcept {
    std::fill(channels.begin(), channels.begin() + subchannel_sector_bytes, std::uint8_t{0});
    for (std::size_t k = 0; k < subchannel_sector_bytes; ++k) {
        for (std::size_t c = 0; c < 8; ++c) {
            const unsigned bit = (symbols[k] >> (7U - c)) & 1U;
            channels[c * 12 + k / 8] = static_cast<std::uint8_t>(channels[c * 12 + k / 8] | (bit << (7U - k % 8)));
        }
    }
}

/// Keeps the raw symbols of the sector, then emits each pack whose last delayed symbol has come.
void RwDecoder::push(std::span<const std::uint8_t> sector, std::vector<std::uint8_t>& out) {
    if (sector.size() < subchannel_sector_bytes) {
        return;
    }
    std::array<std::uint8_t, subchannel_sector_bytes> symbols{};
    if (channel_form(layout_)) {
        channels_to_symbols(sector, symbols);
    } else {
        std::copy_n(sector.begin(), subchannel_sector_bytes, symbols.begin());
    }
    for (const auto s : symbols) {
        raw_.push_back(static_cast<std::uint8_t>(s & 0x3FU));
    }
    const std::size_t have = first_ + raw_.size() / cdg_pack_bytes;  // The number after the last raw pack.
    const std::size_t lookahead = interleaved(layout_) ? rw_interleave_delay : 0;
    while (next_ + lookahead < have) {
        emit(next_, out);
        ++next_;
    }
    // Drop the raw packs that no later pack needs.
    if (next_ > first_) {
        const std::size_t drop = next_ - first_;
        raw_.erase(raw_.begin(), raw_.begin() + static_cast<std::ptrdiff_t>(drop * cdg_pack_bytes));
        first_ = next_;
    }
}

/// Emits the packs that are left, with 0 for the symbols after the end.
void RwDecoder::finish(std::vector<std::uint8_t>& out) {
    const std::size_t have = first_ + raw_.size() / cdg_pack_bytes;
    while (next_ < have) {
        emit(next_, out);
        ++next_;
    }
    raw_.clear();
    first_ = next_;
}

/// Looks up each symbol of pack p in the raw packs that are kept.
void RwDecoder::emit(std::size_t p, std::vector<std::uint8_t>& out) const {
    const std::size_t count = raw_.size() / cdg_pack_bytes;
    for (std::size_t n = 0; n < cdg_pack_bytes; ++n) {
        const auto [q, pos] = source_of(layout_, p, n);
        const std::size_t index = q - first_;
        out.push_back(index < count ? raw_[index * cdg_pack_bytes + pos] : std::uint8_t{0});
    }
}

/// Pushes each sector, then finishes.
std::vector<std::uint8_t> decode_rw(std::span<const std::uint8_t> sectors, RwLayout layout) {
    RwDecoder decoder(layout);
    std::vector<std::uint8_t> out;
    out.reserve(sectors.size());
    for (std::size_t s = 0; s + subchannel_sector_bytes <= sectors.size(); s += subchannel_sector_bytes) {
        decoder.push(sectors.subspan(s, subchannel_sector_bytes), out);
    }
    decoder.finish(out);
    return out;
}

/// Writes each symbol of each pack to the raw place that the decoder reads it from.
std::vector<std::uint8_t> encode_rw(std::span<const std::uint8_t> packs, RwLayout layout) {
    const std::size_t sectors = packs.size() / subchannel_sector_bytes;
    const std::size_t count = sectors * 4;
    std::vector<std::uint8_t> raw(count * cdg_pack_bytes, 0);
    for (std::size_t p = 0; p < count; ++p) {
        for (std::size_t n = 0; n < cdg_pack_bytes; ++n) {
            const auto [q, pos] = source_of(layout, p, n);
            if (q < count) {
                raw[q * cdg_pack_bytes + pos] = static_cast<std::uint8_t>(packs[p * cdg_pack_bytes + n] & 0x3FU);
            }
        }
    }
    if (!channel_form(layout)) {
        return raw;
    }
    std::vector<std::uint8_t> channels(raw.size());
    for (std::size_t s = 0; s < sectors; ++s) {
        symbols_to_channels(std::span(raw).subspan(s * subchannel_sector_bytes, subchannel_sector_bytes),
                            std::span(channels).subspan(s * subchannel_sector_bytes, subchannel_sector_bytes));
    }
    return channels;
}

/// Decodes the sectors in each layout and counts the CD+G packs with good parity.
std::optional<RwDetection> detect_rw_layout(std::span<const std::uint8_t> sectors, std::size_t min_cdg_packs) {
    std::optional<RwDetection> best;
    for (const RwLayout layout : all_rw_layouts) {
        const auto packs = decode_rw(sectors, layout);
        RwDetection d;
        d.layout = layout;
        for (std::size_t p = 0; p + cdg_pack_bytes <= packs.size(); p += cdg_pack_bytes) {
            const auto pack = std::span(packs).subspan(p, cdg_pack_bytes);
            ++d.packs;
            if (is_cdg_pack(pack) && cdg_parity_ok(pack)) {
                ++d.cdg_packs;
            }
        }
        if (d.cdg_packs >= min_cdg_packs && (!best || d.cdg_packs > best->cdg_packs)) {
            best = d;
        }
    }
    return best;
}

}  // namespace dc::cd
