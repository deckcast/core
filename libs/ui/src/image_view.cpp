// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/image_view.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/context.hpp>
#include <deckcast/ui/label.hpp>

#include "draw_util.hpp"

namespace dc::ui {

/// Makes a view with a fixed size, or a square one.
ImageView::ImageView(f32 width, f32 height) : width_(std::max(0.0f, width)), height_(std::max(0.0f, height)) {}

/// Sets the image.
void ImageView::set_image(std::shared_ptr<const Image> image) {
    image_ = std::move(image);
}

/// Sets the image from a decoded image.
void ImageView::set_image(Image image) {
    image_ = std::make_shared<const Image>(std::move(image));
}

/// Sets the size of the box.
void ImageView::set_box_size(f32 width, f32 height) noexcept {
    width_ = std::max(0.0f, width);
    height_ = std::max(0.0f, height);
}

/// Sets the icon and the text of the placeholder.
void ImageView::set_placeholder(Icon icon, std::string text) {
    placeholder_icon_ = icon;
    placeholder_text_ = std::move(text);
}

/// Gives the rectangle in the box where an image of a size goes.
Rect ImageView::image_rect(Size image, const Rect& box, ImageFit fit) noexcept {
    if (fit == ImageFit::cover || image.width <= 0 || image.height <= 0 || box.empty()) {
        return box;
    }
    const f32 k = std::min(box.width / image.width, box.height / image.height);
    const f32 w = image.width * k;
    const f32 h = image.height * k;
    return {box.x + (box.width - w) / 2, box.y + (box.height - h) / 2, w, h};
}

/// Gives the part of an image that shows in the box.
ImageArea ImageView::source_area(Size image, Size box, ImageFit fit) noexcept {
    if (fit == ImageFit::contain || image.width <= 0 || image.height <= 0 || box.width <= 0 || box.height <= 0) {
        return {0, 0, image.width, image.height};
    }
    // Cover: the largest centered area with the shape of the box.
    const f32 k = std::min(image.width / box.width, image.height / box.height);
    const f32 w = box.width * k;
    const f32 h = box.height * k;
    return {(image.width - w) / 2, (image.height - h) / 2, w, h};
}

/// Gives the accessible name, or the placeholder text when there is no image.
std::string ImageView::accessible_name() const {
    std::string name = Widget::accessible_name();
    if (name.empty() && !image_) {
        return placeholder_text_;
    }
    return name;
}

/// Gives the fixed size, or a square as wide as the space.
Size ImageView::measure_content(Context&, Size available) {
    f32 w = width_;
    if (w <= 0) {
        w = std::isfinite(available.width) && available.width > 0 ? available.width : 160.0f;
    }
    const f32 h = height_ > 0 ? height_ : w;
    return {w, h};
}

/// Paints the image, or the placeholder.
void ImageView::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect box = bounds();
    if (box.empty()) {
        return;
    }
    const f32 radius = t.metrics.radius;
    const bool has_image = image_ && image_->width > 0 && image_->height > 0;
    if (!has_image) {
        p.fill_rect(box, t.colors.control, radius);
        p.stroke_rect(box, Stroke{t.colors.line, t.metrics.border}, radius);
        const f32 side = std::min(box.width, box.height);
        const f32 icon = std::round(side * 0.3f);
        const TextStyle style{t.metrics.caption_size, 400};
        const TextRun& run = detail::shape_fitted(ctx.font(), placeholder_text_, style, box.width - 8);
        // Show the text only when the box has space for the icon, a gap and one line of text.
        const bool text = !placeholder_text_.empty() && side >= 64;
        const f32 gap = 6;
        const f32 total = icon + (text ? gap + run.height() : 0.0f);
        const f32 top = box.y + (box.height - total) / 2;
        draw_icon(p, placeholder_icon_, {box.x + (box.width - icon) / 2, top, icon, icon}, t.colors.text_muted);
        if (text) {
            const f32 x = box.x + (box.width - run.width) / 2;
            p.draw_text(run, {x, top + icon + gap + run.ascent}, t.colors.text_muted);
        }
        return;
    }
    const Size size{static_cast<f32>(image_->width), static_cast<f32>(image_->height)};
    const Rect dest = image_rect(size, box, fit_);
    if (fit_ == ImageFit::contain && (dest.width < box.width - 0.5f || dest.height < box.height - 0.5f)) {
        p.fill_rect(box, t.colors.control, radius);  // The letterbox bars.
    }
    ImageStyle style;
    style.source = source_area(size, {box.width, box.height}, fit_);
    style.radius = radius;
    p.draw_image(image_, dest, style);
}

}  // namespace dc::ui
