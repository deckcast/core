// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Writes test images of E-mu SP-12 disks for the tests and the benchmarks.

#include <deckcast/formats/sp12.hpp>

#include <array>
#include <vector>

namespace dc::formats {

/// Gives the sectors in a track of a 1541 disk.
inline usize sp12_track_sectors(u32 track) {
    return track <= 17 ? 21 : track <= 24 ? 19 : track <= 30 ? 18 : 17;
}

/// Writes a byte stream into a D64 image in the sector order of the SP-12: the inverse of sp12_stream.
inline std::vector<u8> make_sp12_image(const std::vector<u8>& stream) {
    std::vector<u8> image(kSp12DiskBytes, 0);
    usize track_at = 0;
    usize from = 0;
    for (u32 t = 1; t <= 35; ++t) {
        const usize n = sp12_track_sectors(t);
        if (t != 18) {
            const usize step = t < 18 ? 12 : 11;
            std::array<bool, 21> used{};
            usize s = 0;
            for (usize k = 0; k < n; ++k) {
                while (used[s]) {
                    s = (s + 1) % n;
                }
                used[s] = true;
                for (usize i = 0; i < 256 && from + i < stream.size(); ++i) {
                    image[track_at + s * 256 + i] = stream[from + i];
                }
                from += 256;
                s = (s + step) % n;
            }
        }
        track_at += n * 256;
    }
    return image;
}

}  // namespace dc::formats
