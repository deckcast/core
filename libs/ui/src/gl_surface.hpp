// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A surface that renders with the ThorVG OpenGL engine into the back buffer of a window. Window uses it when the
/// window has an OpenGL 3.3 context. This header is not public.

#include <deckcast/base/result.hpp>

#include <memory>
#include <string>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/painter.hpp>

namespace dc::ui::detail {

class GlContext;

/// Renders drawings with the GPU into the default frame buffer of a GL context.
class GlSurface {
public:
    /// Makes a surface for a context. Fails when this build has no GL engine, or when ThorVG cannot use the context.
    [[nodiscard]] static Result<std::unique_ptr<GlSurface>> create(GlContext& context, int width, int height,
                                                                   f32 scale);
    /// Frees the canvas while the context is current.
    ~GlSurface();
    GlSurface(const GlSurface&) = delete;
    GlSurface& operator=(const GlSurface&) = delete;

    /// Changes the size in physical pixels and the scale.
    void resize(int width, int height, f32 scale);

    /// Starts a frame and gives the painter for it.
    Painter& begin();

    /// Renders the frame into the back buffer. Shows it when present is true.
    void end(bool present);

    /// Reads the back buffer into an image. Call it after end(false).
    [[nodiscard]] Image read_pixels() const;

    /// Gives the width in physical pixels.
    [[nodiscard]] int width() const noexcept;

    /// Gives the height in physical pixels.
    [[nodiscard]] int height() const noexcept;

    /// Gives the GL_RENDERER string of the driver, for example "llvmpipe (LLVM 17.0.6, 256 bits)".
    [[nodiscard]] const std::string& device() const noexcept;

    /// Tells if a GL_RENDERER string names a driver that renders with the CPU, such as llvmpipe or GDI Generic.
    /// The CPU renderer of dc_ui is faster than these drivers.
    [[nodiscard]] static bool is_software(const std::string& device) noexcept;

private:
    struct Impl;
    /// Stores the state.
    explicit GlSurface(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace dc::ui::detail
