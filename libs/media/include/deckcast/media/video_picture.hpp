// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A picture in memory with 10 bits for each value, for the code that makes video (for example the decoder of LaserDisc
/// captures) and for VideoWriter.

#include <deckcast/base/types.hpp>

#include <vector>

namespace dc::media {

/// A picture in 10-bit YCbCr 4:2:2 with the BT.601 matrix. The values have the video range: 64 to 940 for Y, and 64 to
/// 960 with the middle at 512 for Cb and Cr. The rows have no space between them.
struct VideoPicture {
    u32 width{0};         ///< The width of the Y plane. It is an even number.
    u32 height{0};        ///< The height of all the planes.
    std::vector<u16> y;   ///< The luma: width × height values.
    std::vector<u16> cb;  ///< The blue difference: width / 2 × height values.
    std::vector<u16> cr;  ///< The red difference: width / 2 × height values.

    /// Sets the size of the planes. The memory is used again when it is large enough.
    void resize(u32 new_width, u32 new_height) {
        width = new_width;
        height = new_height;
        const usize size = usize{width} * height;
        y.resize(size);
        cb.resize(size / 2);
        cr.resize(size / 2);
    }
};

}  // namespace dc::media
