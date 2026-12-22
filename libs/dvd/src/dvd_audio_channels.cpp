// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/dvd_audio_channels.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dvd {
namespace {

using enum Speaker;

/// Tells if a rate is in the 44.1 kHz family or the 48 kHz family and gives its multiple (1, 2 or 4), or 0.
u32 rate_multiple(u32 rate) noexcept {
    switch (rate) {
        case 44'100:
        case 48'000: return 1;
        case 88'200:
        case 96'000: return 2;
        case 176'400:
        case 192'000: return 4;
        default: return 0;
    }
}

/// Tells if a sample size is 16, 20 or 24 bits.
bool valid_bits(u32 bits) noexcept {
    return bits == 16 || bits == 20 || bits == 24;
}

}  // namespace

/// Builds the table of section 3.4 of the book once.
const std::vector<ChannelAssignment>& channel_assignments() {
    static const std::vector<ChannelAssignment> table{
        {0, {centre}, {}},
        {1, {left, right}, {}},
        {2, {left, right}, {surround}},
        {3, {left, right}, {left_surround, right_surround}},
        {4, {left, right}, {lfe}},
        {5, {left, right}, {lfe, surround}},
        {6, {left, right}, {lfe, left_surround, right_surround}},
        {7, {left, right}, {centre}},
        {8, {left, right}, {centre, surround}},
        {9, {left, right}, {centre, left_surround, right_surround}},
        {10, {left, right}, {centre, lfe}},
        {11, {left, right}, {centre, lfe, surround}},
        {12, {left, right}, {centre, lfe, left_surround, right_surround}},
        {13, {left, right, centre}, {surround}},
        {14, {left, right, centre}, {left_surround, right_surround}},
        {15, {left, right, centre}, {lfe}},
        {16, {left, right, centre}, {lfe, surround}},
        {17, {left, right, centre}, {lfe, left_surround, right_surround}},
        {18, {left, right, left_surround, right_surround}, {lfe}},
        {19, {left, right, left_surround, right_surround}, {centre}},
        {20, {left, right, left_surround, right_surround}, {centre, lfe}},
    };
    return table;
}

/// Looks the code up in the table.
std::optional<ChannelAssignment> channel_assignment(u8 code) {
    const auto& table = channel_assignments();
    if (code >= table.size()) {
        return std::nullopt;
    }
    return table[code];
}

/// Compares the speakers of each group with each row of the table.
std::optional<u8> find_channel_assignment(std::span<const Speaker> group1, std::span<const Speaker> group2) {
    for (const auto& a : channel_assignments()) {
        if (std::ranges::equal(a.group1, group1) && std::ranges::equal(a.group2, group2)) {
            return a.code;
        }
    }
    return std::nullopt;
}

/// Maps each speaker to its short name.
const char* speaker_name(Speaker speaker) noexcept {
    switch (speaker) {
        case left: return "L";
        case right: return "R";
        case centre: return "C";
        case lfe: return "LFE";
        case surround: return "S";
        case left_surround: return "Ls";
        case right_surround: return "Rs";
    }
    return "?";
}

/// Checks group 1, then group 2 against group 1, then the bit rate.
bool is_valid_channel_groups(const ChannelAssignment& assignment, const ChannelGroupFormat& format) noexcept {
    const u32 m1 = rate_multiple(format.rate1);
    if (m1 == 0 || !valid_bits(format.bits1)) {
        return false;
    }
    if (!assignment.group2.empty()) {
        if (m1 == 4 || !valid_bits(format.bits2) || format.bits2 > format.bits1) {
            return false;
        }
        const bool same = format.rate2 == format.rate1;
        const bool half = m1 == 2 && format.rate2 * 2 == format.rate1;
        if (!same && !half) {
            return false;
        }
    }
    return lpcm_bit_rate(assignment, format) <= kMaxLpcmBitRate;
}

/// Adds the bits of each channel of each group.
u64 lpcm_bit_rate(const ChannelAssignment& assignment, const ChannelGroupFormat& format) noexcept {
    return u64{format.rate1} * format.bits1 * assignment.group1.size() +
           (assignment.group2.empty() ? 0 : u64{format.rate2} * format.bits2 * assignment.group2.size());
}

/// Gives the levels of the example table of the book.
MixTable default_mix_table() {
    MixTable t;
    t[0] = {-6.0, std::nullopt, false, false};
    t[1] = {std::nullopt, -6.0, false, false};
    t[2] = {-9.0, -9.0, false, false};
    t[3] = {-12.0, std::nullopt, false, false};
    t[4] = {std::nullopt, -12.0, false, false};
    t[5] = {-15.0, -15.0, false, false};
    return t;
}

/// Puts the phase bits, then one byte for each level (−0.2 dB steps, FFh off), then the reserved bytes.
std::array<u8, 18> encode_mix_table(const MixTable& table) {
    std::array<u8, 18> out{};
    u32 phase = 0;
    /// Gives the byte of a level: the number of 0.2 dB steps, at most 254, or FFh for off.
    const auto level = [](const std::optional<f64>& db) -> u8 {
        if (!db) {
            return 0xff;
        }
        const f64 steps = std::round(-std::min(0.0, *db) / 0.2);
        return static_cast<u8>(std::min(254.0, steps));
    };
    for (usize c = 0; c < table.size(); ++c) {
        out[2 + 2 * c] = level(table[c].left_db);
        out[3 + 2 * c] = level(table[c].right_db);
        if (table[c].left_invert) {
            phase |= 1U << (15 - 2 * c);
        }
        if (table[c].right_invert) {
            phase |= 1U << (14 - 2 * c);
        }
    }
    out[0] = static_cast<u8>(phase >> 8);
    out[1] = static_cast<u8>(phase);
    return out;
}

}  // namespace dc::dvd
