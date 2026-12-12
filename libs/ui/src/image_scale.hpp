// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The scaler that scale_image and the image cache of the painter share.

#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/image.hpp>

namespace dc::ui::detail {

/// Scales an area of an image to width * height pixels. out gets premultiplied RGBA floats from 0 to 255, four for
/// each pixel, row by row from the top. The source must have pixels, and width and height must be more than 0.
void scale_premultiplied(const Image& source, int width, int height, ImageSampling sampling, const ImageArea& area,
                         std::vector<f32>& out);

}  // namespace dc::ui::detail
