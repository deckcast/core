// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/surface.hpp>

#include <cmath>
#include <vector>

#include "thorvg_painter.hpp"

namespace dc::ui {

/// The ThorVG canvas, the pixel memory and the painter of a software surface.
struct SoftwareSurface::Impl {
    detail::ThorvgEngine engine;
    std::unique_ptr<tvg::SwCanvas> canvas;
    detail::ThorvgPainter painter;
    std::vector<std::uint32_t> pixels;
    Size logical{};
    float scale{1};
    int width{0};
    int height{0};
};

/// Makes a surface with a size in logical pixels and a scale.
SoftwareSurface::SoftwareSurface(Size logical_size, float scale) : impl_(std::make_unique<Impl>()) {
    impl_->logical = logical_size;
    impl_->scale = scale > 0 ? scale : 1.0f;
    impl_->width = std::max(1, static_cast<int>(std::lround(logical_size.width * impl_->scale)));
    impl_->height = std::max(1, static_cast<int>(std::lround(logical_size.height * impl_->scale)));
    impl_->pixels.assign(static_cast<std::size_t>(impl_->width) * static_cast<std::size_t>(impl_->height), 0);
    impl_->canvas.reset(tvg::SwCanvas::gen());
    impl_->painter.enable_text_cache();
    impl_->canvas->target(impl_->pixels.data(), static_cast<std::uint32_t>(impl_->width),
                          static_cast<std::uint32_t>(impl_->width), static_cast<std::uint32_t>(impl_->height),
                          tvg::ColorSpace::ARGB8888S);
}

/// Frees the surface.
SoftwareSurface::~SoftwareSurface() {
    if (tvg::Scene* left = impl_->painter.finish()) {
        tvg::Paint::rel(left);
    }
    impl_->canvas.reset();
}

/// Starts a frame and gives the painter for it.
Painter& SoftwareSurface::begin() {
    impl_->painter.begin(impl_->scale);
    return impl_->painter;
}

/// Renders the frame into the pixels.
void SoftwareSurface::end() {
    tvg::Scene* scene = impl_->painter.finish();
    if (scene == nullptr) {
        return;
    }
    tvg::SwCanvas& c = *impl_->canvas;
    c.remove();
    c.add(scene);
    c.update();
    c.draw(true);
    c.sync();
    c.remove();
}

/// Gives the size in logical pixels.
Size SoftwareSurface::logical_size() const noexcept {
    return impl_->logical;
}

/// Gives the width in physical pixels.
int SoftwareSurface::width() const noexcept {
    return impl_->width;
}

/// Gives the height in physical pixels.
int SoftwareSurface::height() const noexcept {
    return impl_->height;
}

/// Gives the scale.
float SoftwareSurface::scale() const noexcept {
    return impl_->scale;
}

/// Gives the pixels as 0xAARRGGBB values, not premultiplied.
std::span<const std::uint32_t> SoftwareSurface::pixels() const noexcept {
    return impl_->pixels;
}

/// Gives a copy of the pixels as an Image.
Image SoftwareSurface::to_image() const {
    Image img;
    img.width = impl_->width;
    img.height = impl_->height;
    img.pixels.reserve(impl_->pixels.size());
    for (std::uint32_t p : impl_->pixels) {
        img.pixels.push_back({static_cast<std::uint8_t>((p >> 16) & 0xFF), static_cast<std::uint8_t>((p >> 8) & 0xFF),
                              static_cast<std::uint8_t>(p & 0xFF), static_cast<std::uint8_t>(p >> 24)});
    }
    return img;
}

}  // namespace dc::ui
