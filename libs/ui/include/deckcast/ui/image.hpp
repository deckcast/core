// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// RGBA images: decoding of JPEG and PNG data, scaling, PNG files, and image comparison for the golden-image tests.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/color.hpp>

namespace dc::ui {

/// An image of 8-bit RGBA pixels, not premultiplied, row by row from the top.
struct Image {
    int width{0};               ///< Width in pixels.
    int height{0};              ///< Height in pixels.
    std::vector<Color> pixels;  ///< width * height pixels.

    /// Gives the pixel at (x, y). The position must be inside the image.
    [[nodiscard]] Color at(int x, int y) const noexcept {
        return pixels[static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)];
    }
};

/// A file format that decode_image can read.
enum class ImageFormat {
    unknown,  ///< Not JPEG and not PNG.
    jpeg,     ///< JPEG (JFIF or Exif).
    png,      ///< PNG.
};

/// Finds the format of image data from its first bytes. The function does not read the rest of the data.
[[nodiscard]] ImageFormat sniff_image_format(std::span<const std::byte> data) noexcept;

/// The limits that decode_image applies, so that bad data cannot make it use too much memory.
struct DecodeLimits {
    int max_side{16384};           ///< The largest width or height, in pixels.
    usize max_pixels{40'000'000};  ///< The largest width * height. 40 million pixels use 160 MB.
};

/// Decodes JPEG or PNG data in memory into an RGBA image.
/// The function finds the format from the data. mime_type is optional: when the data is not JPEG or PNG, the error
/// message names it. The function is safe on any thread, and many threads can decode at the same time.
/// It gives ErrorCode::unsupported for other formats, ErrorCode::parse for damaged data, and
/// ErrorCode::invalid_argument for an image larger than the limits.
[[nodiscard]] Result<Image> decode_image(std::span<const std::byte> data, std::string_view mime_type = {},
                                         const DecodeLimits& limits = {});

/// How scale_image finds the color of an output pixel.
enum class ImageSampling {
    smooth,   ///< The average of the source area when the image gets smaller, linear blend when it gets larger.
    nearest,  ///< The color of the nearest source pixel, for pixel art.
};

/// A part of an image, in source pixels. x and y can have fractions.
struct ImageArea {
    f32 x{0};       ///< The left side.
    f32 y{0};       ///< The top side.
    f32 width{0};   ///< The width. 0 means the full image.
    f32 height{0};  ///< The height. 0 means the full image.
};

/// Scales an area of an image to width * height pixels. The result is not premultiplied, as all images are.
/// Gives an empty image when a size is 0 or less, or when the source has no pixels.
[[nodiscard]] Image scale_image(const Image& source, int width, int height,
                                ImageSampling sampling = ImageSampling::smooth, const ImageArea& area = {});

/// Encodes an image as PNG data in memory.
[[nodiscard]] Result<std::vector<std::byte>> encode_png(const Image& image);

/// Writes an image to a PNG file.
Result<void> write_png(const Image& image, const std::filesystem::path& file);

/// Reads a PNG file.
Result<Image> read_png(const std::filesystem::path& file);

/// The difference between two images of the same size.
struct ImageDiff {
    bool same_size{false};     ///< False when the sizes are not the same; then the other values are 0.
    int max_channel_delta{0};  ///< The largest difference of one channel of one pixel, from 0 to 255.
    usize over{0};             ///< The number of pixels with a channel difference above the tolerance.
    f64 over_fraction{0};      ///< over divided by the number of pixels.
};

/// Compares two images. A pixel counts as different when one channel differs by more than tolerance.
[[nodiscard]] ImageDiff compare_images(const Image& a, const Image& b, int tolerance);

/// Makes an image that shows the differences in red on a grey copy of a, to find a failure fast.
[[nodiscard]] Image diff_image(const Image& a, const Image& b, int tolerance);

}  // namespace dc::ui
