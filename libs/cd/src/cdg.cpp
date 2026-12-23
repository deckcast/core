// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/cd/cdg.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::cd {

namespace {

/// Gives the position that symbol n of a pack has after the swap of 1 and 18, 2 and 5, 3 and 23.
constexpr usize swap_pos(usize n) noexcept {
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

/// Tells if a layout has 12 bytes for each channel.
constexpr bool channel_form(RwLayout layout) noexcept {
    return layout == RwLayout::channel_packs || layout == RwLayout::channel_swap_delay ||
           layout == RwLayout::channel_delay_swap;
}

/// Gives the pack and the symbol where raw symbol n of pack p is, for a layout.
constexpr std::pair<usize, usize> source_of(RwLayout layout, usize p, usize n) noexcept {
    switch (layout) {
        case RwLayout::swap_delay:
        case RwLayout::channel_swap_delay: {
            const usize pos = swap_pos(n);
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

/// Takes bit 7 - k % 8 of byte k / 8 of each channel, and puts channel c in bit 7 - c of symbol k.
void channels_to_symbols(std::span<const u8> channels, std::span<u8> symbols) noexcept {
    for (usize k = 0; k < subchannel_sector_bytes; ++k) {
        unsigned v = 0;
        for (usize c = 0; c < 8; ++c) {
            const unsigned bit = (channels[c * 12 + k / 8] >> (7U - k % 8)) & 1U;
            v |= bit << (7U - c);
        }
        symbols[k] = static_cast<u8>(v);
    }
}

/// The reverse of channels_to_symbols.
void symbols_to_channels(std::span<const u8> symbols, std::span<u8> channels) noexcept {
    std::fill(channels.begin(), channels.begin() + subchannel_sector_bytes, u8{0});
    for (usize k = 0; k < subchannel_sector_bytes; ++k) {
        for (usize c = 0; c < 8; ++c) {
            const unsigned bit = (symbols[k] >> (7U - c)) & 1U;
            channels[c * 12 + k / 8] = static_cast<u8>(channels[c * 12 + k / 8] | (bit << (7U - k % 8)));
        }
    }
}

/// Keeps the raw symbols of the sector, then emits each pack whose last delayed symbol has come.
void RwDecoder::push(std::span<const u8> sector, std::vector<u8>& out) {
    if (sector.size() < subchannel_sector_bytes) {
        return;
    }
    std::array<u8, subchannel_sector_bytes> symbols{};
    if (channel_form(layout_)) {
        channels_to_symbols(sector, symbols);
    } else {
        std::copy_n(sector.begin(), subchannel_sector_bytes, symbols.begin());
    }
    for (const auto s : symbols) {
        raw_.push_back(static_cast<u8>(s & 0x3FU));
    }
    const usize have = first_ + raw_.size() / cdg_pack_bytes;  // The number after the last raw pack.
    const usize lookahead = interleaved(layout_) ? rw_interleave_delay : 0;
    while (next_ + lookahead < have) {
        emit(next_, out);
        ++next_;
    }
    // Drop the raw packs that no later pack needs.
    if (next_ > first_) {
        const usize drop = next_ - first_;
        raw_.erase(raw_.begin(), raw_.begin() + static_cast<ssize>(drop * cdg_pack_bytes));
        first_ = next_;
    }
}

/// Emits the packs that are left, with 0 for the symbols after the end.
void RwDecoder::finish(std::vector<u8>& out) {
    const usize have = first_ + raw_.size() / cdg_pack_bytes;
    while (next_ < have) {
        emit(next_, out);
        ++next_;
    }
    raw_.clear();
    first_ = next_;
}

/// Looks up each symbol of pack p in the raw packs that are kept.
void RwDecoder::emit(usize p, std::vector<u8>& out) const {
    const usize count = raw_.size() / cdg_pack_bytes;
    for (usize n = 0; n < cdg_pack_bytes; ++n) {
        const auto [q, pos] = source_of(layout_, p, n);
        const usize index = q - first_;
        out.push_back(index < count ? raw_[index * cdg_pack_bytes + pos] : u8{0});
    }
}

/// Pushes each sector, then finishes.
std::vector<u8> decode_rw(std::span<const u8> sectors, RwLayout layout) {
    RwDecoder decoder(layout);
    std::vector<u8> out;
    out.reserve(sectors.size());
    for (usize s = 0; s + subchannel_sector_bytes <= sectors.size(); s += subchannel_sector_bytes) {
        decoder.push(sectors.subspan(s, subchannel_sector_bytes), out);
    }
    decoder.finish(out);
    return out;
}

/// Writes each symbol of each pack to the raw place that the decoder reads it from.
std::vector<u8> encode_rw(std::span<const u8> packs, RwLayout layout) {
    const usize sectors = packs.size() / subchannel_sector_bytes;
    const usize count = sectors * 4;
    std::vector<u8> raw(count * cdg_pack_bytes, 0);
    for (usize p = 0; p < count; ++p) {
        for (usize n = 0; n < cdg_pack_bytes; ++n) {
            const auto [q, pos] = source_of(layout, p, n);
            if (q < count) {
                raw[q * cdg_pack_bytes + pos] = static_cast<u8>(packs[p * cdg_pack_bytes + n] & 0x3FU);
            }
        }
    }
    if (!channel_form(layout)) {
        return raw;
    }
    std::vector<u8> channels(raw.size());
    for (usize s = 0; s < sectors; ++s) {
        symbols_to_channels(std::span(raw).subspan(s * subchannel_sector_bytes, subchannel_sector_bytes),
                            std::span(channels).subspan(s * subchannel_sector_bytes, subchannel_sector_bytes));
    }
    return channels;
}

/// Decodes the sectors in each layout and counts the CD+G packs with good parity.
std::optional<RwDetection> detect_rw_layout(std::span<const u8> sectors, usize min_cdg_packs) {
    std::optional<RwDetection> best;
    for (const RwLayout layout : all_rw_layouts) {
        const auto packs = decode_rw(sectors, layout);
        RwDetection d;
        d.layout = layout;
        for (usize p = 0; p + cdg_pack_bytes <= packs.size(); p += cdg_pack_bytes) {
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
