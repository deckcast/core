// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// RGBA images, PNG files and image comparison, for screenshots and the golden-image tests.

#include <cstdint>
#include <filesystem>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/ui/color.hpp>

namespace dc::ui {

/// An image of 8-bit RGBA pixels, not premultiplied, row by row from the top.
struct Image {
    int width{0};               ///< Width in pixels.
    int height{0};              ///< Height in pixels.
    std::vector<Color> pixels;  ///< width * height pixels.

    /// Gives the pixel at (x, y). The position must be inside the image.
    [[nodiscard]] Color at(int x, int y) const noexcept {
        return pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
    }
};

/// Writes an image to a PNG file.
Result<void> write_png(const Image& image, const std::filesystem::path& file);

/// Reads a PNG file.
Result<Image> read_png(const std::filesystem::path& file);

/// The difference between two images of the same size.
struct ImageDiff {
    bool same_size{false};     ///< False when the sizes are not the same; then the other values are 0.
    int max_channel_delta{0};  ///< The largest difference of one channel of one pixel, from 0 to 255.
    std::size_t over{0};       ///< The number of pixels with a channel difference above the tolerance.
    double over_fraction{0};   ///< over divided by the number of pixels.
};

/// Compares two images. A pixel counts as different when one channel differs by more than tolerance.
[[nodiscard]] ImageDiff compare_images(const Image& a, const Image& b, int tolerance);

/// Makes an image that shows the differences in red on a grey copy of a, to find a failure fast.
[[nodiscard]] Image diff_image(const Image& a, const Image& b, int tolerance);

}  // namespace dc::ui
