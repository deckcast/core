// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "sector_grid.hpp"

#include <algorithm>
#include <array>
#include <map>

namespace dc::fs::detail {

namespace {

/// The lowest and the highest sector number of one side.
struct NumberRange {
    u32 low{~0U};
    u32 high{0};

    /// Adds a number to the range.
    void add(u32 number) noexcept {
        low = std::min(low, number);
        high = std::max(high, number);
    }
    /// Tells if the range has a number.
    [[nodiscard]] bool used() const noexcept { return low <= high; }
    /// Gives the count of the numbers in the range.
    [[nodiscard]] u32 count() const noexcept { return used() ? high - low + 1 : 0; }
};

/// Tells if side 1 continues the numbers of side 0: the ranges have the same length and do not overlap.
bool sides_continue(const std::array<NumberRange, 2>& r) noexcept {
    return r[0].used() && r[0].count() == r[1].count() && (r[1].low > r[0].high || r[0].low > r[1].high);
}

}  // namespace

/// Finds the number range and the common size, then copies each sector to its place.
std::optional<SectorGrid> lay_out_sectors(std::span<const GridSector> sectors, u32 cylinders) {
    std::array<NumberRange, 2> range;
    std::map<usize, usize> sizes;
    SectorGrid grid;
    for (const auto& s : sectors) {
        range[s.head & 1U].add(s.number);
        ++sizes[s.data.size()];
        grid.heads = std::max(grid.heads, (s.head & 1U) + 1);
    }
    if (sizes.empty()) {
        return std::nullopt;
    }
    if (!sides_continue(range)) {
        const NumberRange both{std::min(range[0].low, range[1].low), std::max(range[0].high, range[1].high)};
        range = {both, both};
    }
    grid.first_sector = range[0].low;
    grid.sectors_per_track = range[0].count();
    grid.sector_size =
        static_cast<u32>(std::max_element(sizes.begin(), sizes.end(),
                                          /// Compares the counts of two sizes.
                                          [](const auto& a, const auto& b) { return a.second < b.second; })
                             ->first);
    const usize places = usize{cylinders} * grid.heads * grid.sectors_per_track;
    grid.image.assign(places * grid.sector_size, 0);
    std::vector<bool> placed(places, false);
    usize done = 0;
    for (const auto& s : sectors) {
        if (s.cylinder >= cylinders || s.data.size() != grid.sector_size) {
            continue;
        }
        const u32 head = s.head & 1U;
        const usize place =
            (usize{s.cylinder} * grid.heads + head) * grid.sectors_per_track + (s.number - range[head].low);
        if (placed[place]) {
            continue;
        }
        placed[place] = true;
        ++done;
        std::copy(s.data.begin(), s.data.end(),
                  grid.image.begin() + static_cast<std::ptrdiff_t>(place * grid.sector_size));
    }
    grid.missing = static_cast<u32>(places - done);
    return grid;
}

}  // namespace dc::fs::detail
