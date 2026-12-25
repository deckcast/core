// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_timeline.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace dc::venue_ui {

namespace {

constexpr f32 now_height = 18;     ///< The line of text above the blocks.
constexpr f32 block_height = 58;   ///< The blocks.
constexpr f32 hours_height = 20;   ///< The line of text below the blocks.
constexpr f32 block_gap = 3;       ///< The space between two blocks.
constexpr f32 block_padding = 10;  ///< The space on the left of the text in a block.
constexpr f32 hour_space = 12;     ///< The smallest space between the texts of two hours.
constexpr s64 hour_ms = 3'600'000;

/// Gives the color of a block: the color of the program, or a color of the kind for a block with no program.
ui::Color color_of(const ui::Theme& theme, const venue::NightBlock& block) noexcept {
    if (block.kind == venue::BlockKind::quiz) {
        return theme.colors.meter_mid;
    }
    if (block.app == "vox") {
        return ui::product_color(ui::Product::vox, theme.mode);
    }
    if (block.app == "floor") {
        return ui::product_color(ui::Product::floor, theme.mode);
    }
    return theme.colors.line_strong;
}

/// Gives black or white, whichever is easier to read on a color.
ui::Color text_on(ui::Color back) noexcept {
    constexpr ui::Color black = ui::Color::hex(0x0E0F13);
    constexpr ui::Color white = ui::Color::hex(0xFFFFFF);
    return ui::contrast_ratio(black, back) >= ui::contrast_ratio(white, back) ? black : white;
}

}  // namespace

/// Keeps the clock.
NightTimeline::NightTimeline(VenueClock clock) : clock_(std::move(clock)) {
    set_accessible_name("Time line of the night");
}

/// Makes the time line long enough for blocks that are outside the night.
void NightTimeline::set_plan(const venue::NightPlan& plan) {
    plan_ = plan;
    starts_ms_ = plan.night.starts_ms;
    ends_ms_ = plan.night.ends_ms;
    for (const venue::NightBlock& b : plan.blocks) {
        starts_ms_ = std::min(starts_ms_, b.starts_ms);
        ends_ms_ = std::max(ends_ms_, b.ends_ms);
    }
    ends_ms_ = std::max(ends_ms_, starts_ms_ + 1);
    if (selected() == nullptr) {
        selected_ = 0;
    }
}

/// Finds the block by its ID.
const venue::NightBlock* NightTimeline::selected() const noexcept {
    const auto found = std::ranges::find(plan_.blocks, selected_, &venue::NightBlock::id);
    return found == plan_.blocks.end() ? nullptr : &*found;
}

/// Puts the lane between the two lines of text.
ui::Rect NightTimeline::lane() const noexcept {
    return {bounds().x, bounds().y + now_height, bounds().width, block_height};
}

/// Uses f64, because a time in milliseconds needs more digits than an f32 has.
f32 NightTimeline::x_of(s64 time_ms) const noexcept {
    const f64 part = static_cast<f64>(time_ms - starts_ms_) / static_cast<f64>(ends_ms_ - starts_ms_);
    return bounds().x + static_cast<f32>(part * static_cast<f64>(bounds().width));
}

/// Keeps a gap on the right. A short block stays visible.
ui::Rect NightTimeline::block_rect(usize index) const noexcept {
    const venue::NightBlock& b = plan_.blocks[index];
    const f32 left = x_of(b.starts_ms);
    const ui::Rect all = lane();
    return {left, all.y, std::max(2.0F, x_of(b.ends_ms) - left - block_gap), all.height};
}

/// Writes the block as one line.
std::string NightTimeline::accessible_value() const {
    const venue::NightBlock* b = selected();
    return b == nullptr ? std::to_string(plan_.blocks.size()) + " blocks"
                        : title_of(*b) + ", " + program_name(b->app) + ", " + clock_.time(b->starts_ms) + " to " +
                              clock_.time(b->ends_ms);
}

/// Has a fixed height.
ui::Size NightTimeline::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return {available.width, now_height + block_height + hours_height};
}

/// Paints the present time last, over the blocks.
void NightTimeline::paint(ui::Painter& painter, ui::Context& ctx) const {
    painter.fill_rect(lane(), ctx.theme().colors.field, ctx.theme().metrics.radius);
    for (usize i = 0; i < plan_.blocks.size(); ++i) {
        paint_block(painter, ctx, i);
    }
    paint_hours(painter, ctx);
    paint_now(painter, ctx);
}

/// Cuts the text at the edge of the block.
void NightTimeline::paint_block(ui::Painter& painter, ui::Context& ctx, usize index) const {
    const ui::Theme& theme = ctx.theme();
    const venue::NightBlock& block = plan_.blocks[index];
    const ui::Rect r = block_rect(index);
    const ui::Color back = color_of(theme, block);
    const ui::Color ink = text_on(back);
    painter.fill_rect(r, back, theme.metrics.radius);
    painter.push_clip(r.inset(ui::Insets{0, 0, 4, 0}));
    const f32 x = r.x + block_padding;
    const ui::TextRun& title = ctx.font().shape(title_of(block), {theme.metrics.body_size, 800});
    const f32 baseline = r.y + 10 + title.ascent;
    painter.draw_text(title, {x, baseline}, ink);
    const std::string detail =
        block.app.empty() ? block.person : program_name(block.app) + (block.person.empty() ? "" : " · " + block.person);
    painter.draw_text(ctx.font().shape(detail, {theme.metrics.small_size}), {x, baseline + 19}, ink);
    painter.pop_clip();
    if (block.id == selected_) {
        painter.stroke_rect(r, {theme.colors.text, 2}, theme.metrics.radius);
    }
}

/// Keeps the text of an hour inside the widget.
void NightTimeline::paint_hours(ui::Painter& painter, ui::Context& ctx) const {
    const ui::Theme& theme = ctx.theme();
    const ui::TextStyle style{theme.metrics.small_size, 400, 100, true};
    f32 free_from = bounds().x;
    for (s64 at = clock_.next_hour(starts_ms_); at <= ends_ms_; at += hour_ms) {
        const ui::TextRun& run = ctx.font().shape(clock_.time(at), style);
        const f32 last = bounds().right() - run.width;
        const f32 x = std::clamp(x_of(at) - run.width / 2, bounds().x, std::max(bounds().x, last));
        if (x < free_from) {
            continue;
        }
        painter.draw_text(run, {x, lane().bottom() + 4 + run.ascent}, theme.colors.text_muted);
        free_from = x + run.width + hour_space;
    }
}

/// Paints nothing before the start and after the end.
void NightTimeline::paint_now(ui::Painter& painter, ui::Context& ctx) const {
    if (now_ms_ < starts_ms_ || now_ms_ > ends_ms_) {
        return;
    }
    const ui::Theme& theme = ctx.theme();
    const f32 x = std::round(x_of(now_ms_));
    painter.fill_rect({x - 1, bounds().y + now_height - 4, 2, block_height + 8}, theme.colors.text);
    const ui::TextRun& run =
        ctx.font().shape("Now " + clock_.time(now_ms_), {theme.metrics.small_size, 700, 100, true});
    const f32 last = std::max(bounds().x, bounds().right() - run.width);
    painter.draw_text(run, {std::clamp(x - run.width / 2, bounds().x, last), bounds().y + run.ascent},
                      theme.colors.text);
}

/// Looks from the last block to the first, because a later block is on top.
bool NightTimeline::on_pointer(ui::Context& ctx, const ui::PointerEvent& event) {
    if (event.type != ui::PointerType::down || event.button != ui::PointerButton::left) {
        return false;
    }
    for (usize i = plan_.blocks.size(); i-- > 0;) {
        if (block_rect(i).contains(event.position)) {
            selected_ = plan_.blocks[i].id;
            ctx.invalidate();
            if (event.clicks == 2 && on_open_) {
                on_open_(venue::NightBlock(plan_.blocks[i]));
            }
            return true;
        }
    }
    return false;
}

/// Starts at the first block when no block is selected.
bool NightTimeline::on_key(ui::Context& ctx, const ui::KeyEvent& event) {
    if (plan_.blocks.empty()) {
        return false;
    }
    const venue::NightBlock* now = selected();
    if (event.key == ui::Key::enter) {
        if (now == nullptr || !on_open_) {
            return false;
        }
        on_open_(venue::NightBlock(*now));
        return true;
    }
    if (event.key != ui::Key::left && event.key != ui::Key::right) {
        return false;
    }
    usize index =
        now == nullptr ? 0 : static_cast<usize>(std::distance<const venue::NightBlock*>(plan_.blocks.data(), now));
    if (now != nullptr && event.key == ui::Key::left && index > 0) {
        --index;
    } else if (now != nullptr && event.key == ui::Key::right && index + 1 < plan_.blocks.size()) {
        ++index;
    }
    selected_ = plan_.blocks[index].id;
    ctx.invalidate();
    return true;
}

}  // namespace dc::venue_ui
