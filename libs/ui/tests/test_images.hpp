// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// JPEG and PNG encoding of images, for the tests and the benchmarks. gallery::make_cover makes the images.

#include <cstddef>
#include <vector>

#include <deckcast/ui/image.hpp>

namespace dc::ui::test {

/// Encodes an image as JPEG data with a quality from 1 to 100.
[[nodiscard]] std::vector<std::byte> encode_jpeg(const Image& image, int quality = 90);

/// Encodes an image as PNG data.
[[nodiscard]] std::vector<std::byte> encode_png(const Image& image);

}  // namespace dc::ui::test
