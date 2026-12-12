// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD-i image codings (Green Book chapter V): DYUV for natural pictures, CLUT4, CLUT7 and CLUT8
/// for graphics, the run-length codings RL7 and RL3, and RGB555. Each coding has an encoder
/// from 8-bit RGB and a decoder back to 8-bit RGB, for the preview and the tests.
///
/// The code is written from the clean-room description `dub/clean-room/cdi-format.md` section 8.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <span>
#include <vector>

namespace dc::formats {

/// An RGB colour with 8 bits for each component.
struct Rgb8 {
    u8 r{0};  ///< Red.
    u8 g{0};  ///< Green.
    u8 b{0};  ///< Blue.
    /// Compares all fields.
    friend bool operator==(const Rgb8&, const Rgb8&) = default;
};

/// A DYUV picture: 2 bytes for each pixel pair, and the start values of Y, U and V of each line.
/// The start values are not in the pixel data: the program loads them into the player.
struct CdiDyuvImage {
    u32 width{0};                           ///< The width in pixels, even.
    u32 height{0};                          ///< The height in lines.
    std::vector<u8> pixels;                 ///< width bytes for each line.
    std::vector<std::array<u8, 3>> starts;  ///< Y, U and V start values of each line.
};

/// Encodes 8-bit RGB (3 bytes per pixel, rows from the top) as DYUV. width must be even. The
/// encoder filters U and V before it takes one sample per pixel pair, and chooses for each
/// sample the code whose decoded value is nearest and stays in 0 to 255.
[[nodiscard]] Result<CdiDyuvImage> encode_dyuv(std::span<const u8> rgb, u32 width, u32 height);

/// Decodes a DYUV picture to 8-bit RGB (full range). U and V are interpolated between pixel pairs.
[[nodiscard]] std::vector<u8> decode_dyuv(const CdiDyuvImage& image);

/// Makes a colour table of at most count colours for an RGB picture (median cut).
[[nodiscard]] std::vector<Rgb8> make_palette(std::span<const u8> rgb, u32 count);

/// Gives the index of the nearest colour of a table for each pixel of an RGB picture.
[[nodiscard]] std::vector<u8> map_to_palette(std::span<const u8> rgb, std::span<const Rgb8> palette);

/// The CLUT and run-length codings of indexed pictures.
enum class CdiClutCoding : u8 {
    clut4,  ///< 4 bits per pixel, two pixels in each byte.
    clut7,  ///< 7 bits per pixel, one byte each.
    clut8,  ///< 8 bits per pixel, one byte each.
    rl3,    ///< Run-length pixel pairs of 3-bit indexes.
    rl7,    ///< Run-length pixels of 7-bit indexes.
};

/// Gives the largest index of a coding plus 1: 16, 128, 256, 8 or 128.
[[nodiscard]] u32 cdi_clut_colours(CdiClutCoding coding) noexcept;

/// Encodes indexes (one byte per pixel, rows from the top) in a CLUT or run-length coding.
/// Indexes must be below cdi_clut_colours(coding). width must be even for CLUT4 and RL3. A
/// run-length line must end with two equal pixels (RL7) or pixel pairs (RL3): when it does not,
/// the encoder repeats the second-last pixel or pair in the last one.
[[nodiscard]] Result<std::vector<u8>> encode_clut(std::span<const u8> indexes, u32 width, u32 height,
                                                  CdiClutCoding coding);

/// Decodes a CLUT or run-length picture to indexes, one byte per pixel.
[[nodiscard]] Result<std::vector<u8>> decode_clut(std::span<const u8> data, u32 width, u32 height,
                                                  CdiClutCoding coding);

/// Encodes 8-bit RGB as RGB555: the upper bytes (image store 0) then the lower bytes (image
/// store 1), width × height bytes each. The transparency bit is 0.
[[nodiscard]] std::vector<u8> encode_rgb555(std::span<const u8> rgb, u32 width, u32 height);

/// Decodes RGB555 (upper bytes then lower bytes) to 8-bit RGB.
[[nodiscard]] std::vector<u8> decode_rgb555(std::span<const u8> data, u32 width, u32 height);

}  // namespace dc::formats
