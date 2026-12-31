// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes ImageDisk files (.imd) for the tests and the benchmarks, in the layout that fs/imd.hpp describes.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <string_view>
#include <vector>

namespace dc::fs::test {

/// The geometry of a test IMD file.
struct ImdLayout {
    u32 cylinders{77};           ///< The cylinders.
    u32 heads{2};                ///< The sides.
    u32 sectors{26};             ///< The sectors on each track side.
    u8 size_code{0};             ///< A sector has 128 << size_code bytes.
    u8 mode{0};                  ///< The track mode: 0 to 2 is FM, 3 to 5 is MFM.
    u32 interleave{1};           ///< The step between two sectors of a track in the file.
    bool continue_sides{false};  ///< Side 1 continues the sector numbers of side 0.
    bool maps{false};            ///< Write the maps of the cylinder and head numbers.
};

/// Makes an IMD file of an image (cylinder by cylinder, side by side). A sector of one repeated byte is stored as
/// that byte.
inline std::vector<u8> build_imd(const ImdLayout& g, const std::vector<u8>& image) {
    constexpr std::string_view kText = "IMD 1.18: 01/01/2026 12:00:00\r\nTest disk\r\n\x1A";
    const usize size = usize{128} << g.size_code;
    std::vector<u8> out(kText.begin(), kText.end());
    for (u32 c = 0; c < g.cylinders; ++c) {
        for (u32 h = 0; h < g.heads; ++h) {
            const u32 first = 1 + (g.continue_sides ? h * g.sectors : 0);
            out.insert(out.end(), {g.mode, static_cast<u8>(c), static_cast<u8>(h | (g.maps ? 0xC0U : 0U)),
                                   static_cast<u8>(g.sectors), g.size_code});
            std::vector<u32> order;
            for (u32 start = 0; start < g.interleave; ++start) {
                for (u32 s = start; s < g.sectors; s += g.interleave) {
                    order.push_back(s);
                }
            }
            for (const u32 s : order) {
                out.push_back(static_cast<u8>(first + s));
            }
            if (g.maps) {
                out.insert(out.end(), g.sectors, static_cast<u8>(c));
                out.insert(out.end(), g.sectors, static_cast<u8>(h));
            }
            for (const u32 s : order) {
                const auto at =
                    image.begin() + static_cast<std::ptrdiff_t>(((usize{c} * g.heads + h) * g.sectors + s) * size);
                const auto end = at + static_cast<std::ptrdiff_t>(size);
                if (std::all_of(at, end, [&](u8 v) { return v == *at; })) {
                    out.insert(out.end(), {u8{2}, *at});
                } else {
                    out.push_back(1);
                    out.insert(out.end(), at, end);
                }
            }
        }
    }
    return out;
}

}  // namespace dc::fs::test
