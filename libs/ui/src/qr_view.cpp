// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ui/qr_view.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <deckcast/ui/context.hpp>
#include <deckcast/ui/painter.hpp>
#include <deckcast/ui/path.hpp>

namespace dc::ui {

/// Keeps the side.
QrView::QrView(f32 side) : side_(std::max(0.0F, side)) {}

/// Makes the code one time for each text.
bool QrView::set_text(std::string_view text) {
    if (text == text_ && code_) {
        return true;
    }
    auto made = QrCode::make(text);
    code_.reset();
    text_.clear();
    if (!made) {
        return false;
    }
    code_.emplace(std::move(made).value());
    text_ = text;
    return true;
}

/// Gives a square.
Size QrView::measure_content(Context&, Size) {
    return {side_, side_};
}

/// Draws all the dark modules as one path, so that no light lines show between them at a scale such as 125 percent.
void QrView::paint(Painter& painter, Context& ctx) const {
    const Theme& theme = ctx.theme();
    const Rect box = bounds();
    if (!code_) {
        painter.stroke_rect(box, Stroke{theme.colors.line, theme.metrics.border}, theme.metrics.radius);
        return;
    }
    painter.fill_rect(box, Color{255, 255, 255, 255}, theme.metrics.radius);
    const usize size = code_->size();
    const auto across = static_cast<f32>(size + 2 * QrCode::quiet_zone);
    const f32 side = std::min(box.width, box.height);
    // Full pixels make sharp modules. A very small box has no space for them.
    const f32 module = side >= across ? std::floor(side / across) : side / across;
    const f32 left = box.x + std::floor((box.width - module * static_cast<f32>(size)) / 2);
    const f32 top = box.y + std::floor((box.height - module * static_cast<f32>(size)) / 2);
    Path path;
    for (usize y = 0; y < size; ++y) {
        for (usize x = 0; x < size; ++x) {
            const usize start = x;
            while (code_->dark(x, y)) {
                ++x;
            }
            if (x > start) {
                path.add_rect({left + module * static_cast<f32>(start), top + module * static_cast<f32>(y),
                               module * static_cast<f32>(x - start), module});
            }
        }
    }
    painter.fill_path(path, Color{0, 0, 0, 255});
}

}  // namespace dc::ui
