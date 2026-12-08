// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/layout.hpp>

#include <algorithm>
#include <span>
#include <vector>

namespace dc::ui {

namespace {

/// Gives the size along an axis.
float along(Axis axis, Size s) noexcept {
    return axis == Axis::horizontal ? s.width : s.height;
}

/// Gives the size across an axis.
float across(Axis axis, Size s) noexcept {
    return axis == Axis::horizontal ? s.height : s.width;
}

/// Makes a size from a value along an axis and a value across it.
Size make_size(Axis axis, float main, float cross) noexcept {
    return axis == Axis::horizontal ? Size{main, cross} : Size{cross, main};
}

}  // namespace

// --- Stack ------------------------------------------------------------------------------

/// Makes an empty row or column.
Stack::Stack(Axis axis, float gap) : axis_(axis), gap_(gap) {}

/// Sets the space between children.
Stack& Stack::set_gap(float gap) noexcept {
    gap_ = gap;
    return *this;
}

/// Sets the space inside the edges.
Stack& Stack::set_padding(Insets padding) noexcept {
    padding_ = padding;
    return *this;
}

/// Sets the placement across the axis.
Stack& Stack::set_align(Align align) noexcept {
    align_ = align;
    return *this;
}

/// Sets the use of free space along the axis.
Stack& Stack::set_justify(Justify justify) noexcept {
    justify_ = justify;
    return *this;
}

/// Gives the sum of the child sizes along the axis and the largest child size across it.
Size Stack::measure_content(Context& ctx, Size available) {
    const Size inner{std::max(0.0f, available.width - padding_.horizontal()),
                     std::max(0.0f, available.height - padding_.vertical())};
    float main = 0;
    float cross = 0;
    int count = 0;
    for (const auto& c : children()) {
        if (!c->visible()) {
            continue;
        }
        const Size s = c->measure(ctx, inner);
        main += along(axis_, s);
        cross = std::max(cross, across(axis_, s));
        ++count;
    }
    if (count > 1) {
        main += gap_ * static_cast<float>(count - 1);
    }
    const Size content = make_size(axis_, main, cross);
    return {content.width + padding_.horizontal(), content.height + padding_.vertical()};
}

/// Places the children.
void Stack::arrange_content(Context& ctx) {
    const Rect inner = bounds().inset(padding_);
    const float main_total = axis_ == Axis::horizontal ? inner.width : inner.height;
    const float cross_total = axis_ == Axis::horizontal ? inner.height : inner.width;

    std::vector<Widget*> items;
    std::vector<Size> sizes;
    float used = 0;
    float flex_sum = 0;
    for (const auto& c : children()) {
        if (!c->visible()) {
            continue;
        }
        const Size s = c->measure(ctx, inner.size());
        items.push_back(c.get());
        sizes.push_back(s);
        if (c->flex() > 0) {
            flex_sum += c->flex();
        } else {
            used += along(axis_, s);
        }
    }
    if (items.empty()) {
        return;
    }
    const float gaps = gap_ * static_cast<float>(items.size() - 1);
    const float free_space = std::max(0.0f, main_total - used - gaps);

    float pos = 0;
    float extra_gap = 0;
    if (flex_sum <= 0) {
        switch (justify_) {
            case Justify::start: break;
            case Justify::center: pos = free_space / 2; break;
            case Justify::end: pos = free_space; break;
            case Justify::space_between:
                if (items.size() > 1) {
                    extra_gap = free_space / static_cast<float>(items.size() - 1);
                }
                break;
        }
    }

    for (std::size_t i = 0; i < items.size(); ++i) {
        Widget* w = items[i];
        float main = w->flex() > 0 ? free_space * w->flex() / flex_sum : along(axis_, sizes[i]);
        float cross = align_ == Align::stretch ? cross_total : std::min(cross_total, across(axis_, sizes[i]));
        float offset = 0;
        switch (align_) {
            case Align::start:
            case Align::stretch: break;
            case Align::center: offset = (cross_total - cross) / 2; break;
            case Align::end: offset = cross_total - cross; break;
        }
        Rect r = axis_ == Axis::horizontal ? Rect{inner.x + pos, inner.y + offset, main, cross}
                                           : Rect{inner.x + offset, inner.y + pos, cross, main};
        w->arrange(ctx, r);
        pos += main + gap_ + extra_gap;
    }
}

// --- Grid -------------------------------------------------------------------------------

/// Makes a grid with a number of columns and the space between cells.
Grid::Grid(int columns, float gap) : columns_(std::max(1, columns)), gap_(gap) {}

namespace {

/// Gives the visible children of a grid. Hidden children take no cell.
std::vector<Widget*> shown(std::span<const std::unique_ptr<Widget>> children) {
    std::vector<Widget*> out;
    out.reserve(children.size());
    for (const auto& c : children) {
        if (c->visible()) {
            out.push_back(c.get());
        }
    }
    return out;
}

}  // namespace

/// Gives the size of the grid: the tallest child of each row sets the row height.
Size Grid::measure_content(Context& ctx, Size available) {
    const auto cols = static_cast<float>(columns_);
    const float cell_w = std::max(0.0f, (available.width - gap_ * (cols - 1)) / cols);
    float widest = 0;
    float height = 0;
    float row_h = 0;
    int col = 0;
    for (Widget* c : shown(children())) {
        const Size s = c->measure(ctx, {cell_w, available.height});
        widest = std::max(widest, s.width);
        row_h = std::max(row_h, s.height);
        if (++col == columns_) {
            height += row_h + gap_;
            row_h = 0;
            col = 0;
        }
    }
    if (col > 0) {
        height += row_h;
    } else if (height > 0) {
        height -= gap_;
    }
    return {widest * cols + gap_ * (cols - 1), height};
}

/// Places the visible children in the cells, in order.
void Grid::arrange_content(Context& ctx) {
    const Rect b = bounds();
    const auto cols = static_cast<float>(columns_);
    const float cell_w = std::max(0.0f, (b.width - gap_ * (cols - 1)) / cols);
    const std::vector<Widget*> kids = shown(children());
    float y = b.y;
    for (std::size_t start = 0; start < kids.size(); start += static_cast<std::size_t>(columns_)) {
        const std::size_t stop = std::min(kids.size(), start + static_cast<std::size_t>(columns_));
        float row_h = 0;
        for (std::size_t i = start; i < stop; ++i) {
            row_h = std::max(row_h, kids[i]->measure(ctx, {cell_w, b.height}).height);
        }
        for (std::size_t i = start; i < stop; ++i) {
            const auto col = static_cast<float>(i - start);
            kids[i]->arrange(ctx, {b.x + col * (cell_w + gap_), y, cell_w, row_h});
        }
        y += row_h + gap_;
    }
}

// --- Spacer -----------------------------------------------------------------------------

/// Makes a spacer with a flex value.
Spacer::Spacer(float flex) {
    set_flex(flex);
}

// --- Card -------------------------------------------------------------------------------

namespace {
constexpr float kCardPadding = 20;
constexpr float kCardGap = 16;
}  // namespace

/// Makes a card with a title and a caption.
Card::Card(std::string title, std::string caption) : title_(std::move(title)), caption_(std::move(caption)) {}

/// Gives the height of the title line.
float Card::header_height(Context& ctx) const {
    const auto& m = ctx.theme().metrics;
    const TextRun& run = ctx.font().shape(title_, {m.heading_size, 700});
    return run.height();
}

/// Gives the size of the header and the body, with padding.
Size Card::measure_content(Context& ctx, Size available) {
    const auto& m = ctx.theme().metrics;
    const float title_w = ctx.font().shape(title_, {m.heading_size, 700}).width;
    const float caption_w = caption_.empty() ? 0 : ctx.font().shape(caption_, {m.caption_size}).width + 12;
    const Size inner{std::max(0.0f, available.width - 2 * kCardPadding),
                     std::max(0.0f, available.height - 2 * kCardPadding - header_height(ctx) - kCardGap)};
    const Size body = Widget::measure_content(ctx, inner);
    return {std::max(title_w + caption_w, body.width) + 2 * kCardPadding,
            header_height(ctx) + kCardGap + body.height + 2 * kCardPadding};
}

/// Places the body below the header, centered in the free height.
void Card::arrange_content(Context& ctx) {
    const Rect inner = bounds().inset(kCardPadding);
    const float top = header_height(ctx) + kCardGap;
    const Rect area{inner.x, inner.y + top, inner.width, std::max(0.0f, inner.height - top)};
    for (const auto& c : children()) {
        const Size s = c->measure(ctx, area.size());
        const float h = std::min(area.height, s.height);
        c->arrange(ctx, {area.x, area.y + (area.height - h) / 2, area.width, h});
    }
}

/// Paints the surface, the border and the header.
void Card::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect b = bounds();
    p.fill_rect(b, t.colors.surface, t.metrics.card_radius);
    p.stroke_rect(b, Stroke{t.colors.line, 1}, t.metrics.card_radius);
    const Rect inner = b.inset(kCardPadding);
    const TextRun& title = ctx.font().shape(title_, {t.metrics.heading_size, 700});
    p.draw_text(title, {inner.x, inner.y + title.ascent}, t.colors.text);
    if (!caption_.empty()) {
        const TextRun& cap = ctx.font().shape(caption_, {t.metrics.caption_size});
        p.draw_text(cap, {inner.right() - cap.width, inner.y + title.ascent}, t.colors.text_muted);
    }
}

}  // namespace dc::ui
