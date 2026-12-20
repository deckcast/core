// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The sub-picture of a DVD-Video menu (Dub milestone 7, step 6). The buttons of a menu page are drawn as a
/// sub-picture with 2-bit pixels over the video: 0 is the background, 1 the pattern (the fill of a button) and 2 and 3
/// the emphasis colours (the edge of a button). The highlight of the NAV packs gives the colours of the selected and
/// the activated button. The encoding follows the public sub-picture page of the DVD-Video information pages
/// (dvd.sourceforge.net, spu.html): a 4-byte header, the run-length coded top and bottom fields and one display
/// control sequence with the forced start, the colours, the contrast, the area and the field addresses.

#include <deckcast/base/types.hpp>

#include <array>
#include <vector>

namespace dc::dvd {

/// A picture of 2-bit pixel codes.
struct SubpictureImage {
    u32 width{0};           ///< The width in pixels (720).
    u32 height{0};          ///< The height in pixels (480 or 576).
    std::vector<u8> codes;  ///< width × height codes from 0 to 3, rows from the top.

    /// Makes an image of the size with all pixels 0.
    SubpictureImage(u32 w, u32 h) : width(w), height(h), codes(static_cast<usize>(w) * h, 0) {}
    /// Sets the pixels of a rectangle (right and bottom not included) to a code. The rectangle is cut to the image.
    void fill(u32 left, u32 top, u32 right, u32 bottom, u8 code) noexcept;
    /// Draws a frame of a thickness inside a rectangle (right and bottom not included) in a code.
    void frame(u32 left, u32 top, u32 right, u32 bottom, u32 thickness, u8 code) noexcept;
};

/// The palette index (0 to 15) and the contrast (0 transparent to 15 opaque) of each pixel code.
struct SubpictureColors {
    std::array<u8, 4> color{};     ///< The palette index of the codes 0 to 3.
    std::array<u8, 4> contrast{};  ///< The contrast of the codes 0 to 3.
};

/// Codes one line of pixel codes with the 2-bit run-length code. The last run fills the rest of the line. The line
/// ends on a byte boundary.
[[nodiscard]] std::vector<u8> encode_subpicture_line(const u8* codes, u32 width);

/// Makes a sub-picture unit: the header, the two fields and a display control sequence that shows the picture at
/// once. forced shows it also when the user turned the sub-pictures off (menus use it).
[[nodiscard]] std::vector<u8> encode_subpicture(const SubpictureImage& image, const SubpictureColors& colors,
                                                bool forced = true);

/// Puts a sub-picture unit into 2048-byte packs of private stream 1 (sub-stream 0x20 + stream) with a PTS in the
/// first pack. The packs get the SCR and the mux rate (in units of 50 bytes a second) of the caller.
[[nodiscard]] std::vector<std::array<u8, 2048>> subpicture_packs(const std::vector<u8>& unit, s64 pts, s64 scr,
                                                                 u32 mux_rate, u8 stream = 0);

}  // namespace dc::dvd
