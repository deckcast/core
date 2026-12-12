// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A surface that renders with the ThorVG CPU engine into memory.
/// The golden-image tests use it, and the Windows 9x backend will use it.

#include <cstdint>
#include <memory>
#include <span>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/geometry.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/painter.hpp>

namespace dc::ui {

/// Renders drawings into a block of memory with the CPU.
class SoftwareSurface {
public:
    /// Makes a surface with a size in logical pixels and a scale. A scale of 2 gives twice the pixels in each
    /// direction.
    explicit SoftwareSurface(Size logical_size, f32 scale = 1.0f);
    /// Frees the surface.
    ~SoftwareSurface();
    SoftwareSurface(const SoftwareSurface&) = delete;
    SoftwareSurface& operator=(const SoftwareSurface&) = delete;

    /// Starts a frame and gives the painter for it. Call end when the drawing is complete.
    Painter& begin();

    /// Renders the frame into the pixels.
    void end();

    /// Gives the size in logical pixels.
    [[nodiscard]] Size logical_size() const noexcept;

    /// Gives the width in physical pixels.
    [[nodiscard]] int width() const noexcept;

    /// Gives the height in physical pixels.
    [[nodiscard]] int height() const noexcept;

    /// Gives the scale.
    [[nodiscard]] f32 scale() const noexcept;

    /// Gives the pixels as 0xAARRGGBB values, not premultiplied, row by row from the top.
    [[nodiscard]] std::span<const u32> pixels() const noexcept;

    /// Gives a copy of the pixels as an Image.
    [[nodiscard]] Image to_image() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dc::ui
