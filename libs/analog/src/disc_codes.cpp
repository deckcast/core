// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/disc_codes.hpp>

#include <algorithm>
#include <cmath>

namespace dc::analog {

namespace {

/// The bits of a code.
constexpr u32 kCodeBits = 24;
/// The length of one bit in seconds.
constexpr f64 kBitSeconds = 2.0e-6;
/// The place in the line where the search for the first change starts and ends, in seconds from the line start. The
/// first bit is always a one, so its change is up.
constexpr f64 kSearchFrom = 9.0e-6;
constexpr f64 kSearchTo = 18.0e-6;

/// Reads a group of decimal digits from a code. Gives no value when a digit is not 0 to 9.
/// @param code    The code.
/// @param shift   The bit of the lowest digit.
/// @param digits  The number of digits.
std::optional<u32> decimal(u32 code, u32 shift, u32 digits) noexcept {
    u32 value = 0;
    for (u32 i = digits; i-- > 0;) {
        const u32 digit = (code >> (shift + 4 * i)) & 0xFU;
        if (digit > 9) {
            return std::nullopt;
        }
        value = value * 10 + digit;
    }
    return value;
}

/// Adds the meaning of one code. ntsc tells that the first bit of a picture number is a stop mark.
void add_code(u32 code, bool ntsc, DiscCodes& out) noexcept {
    if (code == 0x88FFFFU) {
        out.lead_in = true;
    } else if (code == 0x80EEEEU) {
        out.lead_out = true;
    } else if (code == 0x87FFFFU) {
        out.constant_velocity = true;
    } else if (code == 0x82CFFFU) {
        out.picture_stop = true;
    } else if ((code & 0xF0FF00U) == 0xF0DD00U) {
        const auto hours = decimal(code, 16, 1);
        const auto minutes = decimal(code, 0, 2);
        if (hours && minutes && *minutes < 60) {
            out.constant_velocity = true;
            out.hours = hours;
            out.minutes = minutes;
        }
    } else if ((code & 0xF00000U) == 0xF00000U) {
        if (const auto number = decimal(ntsc ? code & 0xF7FFFFU : code, 0, 5)) {
            out.picture = number;
        }
    } else if ((code & 0xF00FFFU) == 0x800DDDU) {
        // The first bit after the key is a mark for the search of the player, not a part of the chapter.
        const u32 tens = (code >> 16U) & 0x7U;
        const u32 ones = (code >> 12U) & 0xFU;
        if (ones <= 9) {
            out.chapter = tens * 10 + ones;
        }
    } else if ((code & 0xF0F000U) == 0x80E000U) {
        const u32 tens = (code >> 16U) & 0xFU;
        const u32 ones = (code >> 8U) & 0xFU;
        const auto picture = decimal(code, 0, 2);
        if (tens >= 0xA && ones <= 9 && picture && *picture < 30) {
            out.constant_velocity = true;
            out.seconds = (tens - 0xA) * 10 + ones;
            out.second_picture = picture;
        }
    } else if ((code & 0xFFF000U) == 0x8DC000U || (code & 0xFFF000U) == 0x8BA000U) {
        out.cx = (code & 0xFFF000U) == 0x8DC000U;
        out.digital_video = (code & 0x40U) != 0;
    } else if ((code & 0xF0F000U) == 0x80D000U && ((code >> 16U) & 0xFU) <= 7) {
        out.user = code;
    }
}

}  // namespace

/// Examines the codes in the order of their lines. A later code of the same kind replaces an earlier one.
DiscCodes decode_disc_codes(const std::array<FieldCodes, 2>& codes, VideoSystem system) noexcept {
    DiscCodes out;
    for (const FieldCodes& field : codes) {
        for (const u32 code : field) {
            add_code(code, system == VideoSystem::ntsc, out);
        }
    }
    return out;
}

/// Finds the first edge, then samples both halves of each of the 24 bits.
u32 read_biphase_code(std::span<const f32> line, f64 sample_rate) noexcept {
    const f64 bit = kBitSeconds * sample_rate;
    const auto from = static_cast<usize>(kSearchFrom * sample_rate);
    const auto to = std::min(line.size(), static_cast<usize>(kSearchTo * sample_rate));
    if (from + 1 >= to || line.size() < from + static_cast<usize>(bit * (kCodeBits + 1))) {
        return 0;
    }
    constexpr f32 kMiddle = 0.5F;
    usize first = from;
    while (first < to && !(line[first - 1] < kMiddle && line[first] >= kMiddle)) {
        ++first;
    }
    if (first == to) {
        return 0;
    }
    // Each bit is the difference of the mean levels after and before the middle of the bit. The place of each change
    // corrects the clock.
    f64 centre = static_cast<f64>(first);
    u32 code = 0;
    const auto reach = static_cast<s64>(bit * 0.4);
    for (u32 i = 0; i < kCodeBits; ++i) {
        const auto middle = static_cast<s64>(std::lround(centre));
        if (middle - reach < 1 || middle + reach >= static_cast<s64>(line.size())) {
            return 0;
        }
        f32 before = 0.0F;
        f32 after = 0.0F;
        for (s64 k = 1; k <= reach; ++k) {
            before += line[static_cast<usize>(middle - k)];
            after += line[static_cast<usize>(middle + k - 1)];
        }
        const f32 step = (after - before) / static_cast<f32>(reach);
        if (std::abs(step) < 0.4F) {
            return 0;
        }
        code = (code << 1U) | (step > 0 ? 1U : 0U);
        s64 edge = middle;
        s64 best = reach;
        for (s64 k = middle - reach / 2; k <= middle + reach / 2; ++k) {
            const bool low = line[static_cast<usize>(k - 1)] < kMiddle;
            const bool high = line[static_cast<usize>(k)] >= kMiddle;
            if (low == high && std::abs(k - middle) < best) {
                best = std::abs(k - middle);
                edge = k;
            }
        }
        centre = static_cast<f64>(edge) + bit;
    }
    return code;
}

}  // namespace dc::analog
