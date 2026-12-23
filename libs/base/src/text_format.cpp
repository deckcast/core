// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/text_format.hpp>

#include <array>
#include <cstdio>

namespace dc {

/// Changes to the next unit when the rounded number would be the full unit, so that 999,999 bytes give "1.0 MB".
std::string format_size(u64 bytes, SizeUnits units) {
    static constexpr std::array<std::array<const char*, 4>, 2> kNames{
        {{"KB", "MB", "GB", "TB"}, {"KiB", "MiB", "GiB", "TiB"}}};
    const u64 step = units == SizeUnits::decimal ? 1000 : 1024;
    if (bytes < step) {
        return std::to_string(bytes) + (bytes == 1 ? " byte" : " bytes");
    }
    const auto& names = kNames[static_cast<usize>(units)];
    const auto factor = static_cast<f64>(step);
    f64 value = static_cast<f64>(bytes) / factor;
    usize unit = 0;
    while (value >= factor - 0.05 && unit + 1 < names.size()) {
        value /= factor;
        ++unit;
    }
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.1f %s", value, names[unit]);
    return text.data();
}

/// Uses an unsigned value, so that the smallest number does not overflow.
std::string format_duration(s64 ms) {
    const bool negative = ms < 0;
    const u64 total = (negative ? 0 - static_cast<u64>(ms) : static_cast<u64>(ms)) / 1000;
    const auto hours = static_cast<unsigned long long>(total / 3600);
    const auto minutes = static_cast<unsigned long long>(total / 60 % 60);
    const auto seconds = static_cast<unsigned long long>(total % 60);
    const char* const sign = negative && total > 0 ? "-" : "";
    std::array<char, 40> text{};
    if (hours > 0) {
        std::snprintf(text.data(), text.size(), "%s%llu:%02llu:%02llu", sign, hours, minutes, seconds);
    } else {
        std::snprintf(text.data(), text.size(), "%s%llu:%02llu", sign, minutes, seconds);
    }
    return text.data();
}

}  // namespace dc
