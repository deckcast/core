// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/table.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>

#include <deckcast/ui/context.hpp>
#include <deckcast/ui/painter.hpp>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

/// The space on the left and right of a cell.
constexpr float kCellPadX = 10;
/// The space above and below the header text.
constexpr float kHeaderPadY = 8;
/// The width of the accent bar on the left of a selected row.
constexpr float kSelectBar = 3;
/// The smallest width that a drag gives a column.
constexpr float kMinColumn = 40;
/// The distance from a column edge that starts a resize.
constexpr float kEdgeGrab = 4;
/// The width of the sort arrow and the space before it.
constexpr float kSortArrow = 8;
constexpr float kSortGap = 6;

/// Reads a cell as a number: digits with an optional sign, decimal point and a minutes:seconds form. Gives nothing
/// for other text.
std::optional<double> as_number(std::string_view s) {
    while (!s.empty() && s.front() == ' ') {
        s.remove_prefix(1);
    }
    if (s.empty()) {
        return std::nullopt;
    }
    // Times such as 6:12 or 1:04:12 sort by their seconds.
    if (s.find(':') != std::string_view::npos) {
        double total = 0;
        std::size_t start = 0;
        while (start <= s.size()) {
            const std::size_t end = std::min(s.find(':', start), s.size());
            int part = 0;
            const auto [ptr, ec] = std::from_chars(s.data() + start, s.data() + end, part);
            if (ec != std::errc{} || ptr != s.data() + end) {
                return std::nullopt;
            }
            total = total * 60 + part;
            start = end + 1;
        }
        return total;
    }
    // A percentage such as 42% sorts by its number.
    if (s.back() == '%') {
        s.remove_suffix(1);
        if (s.empty()) {
            return std::nullopt;
        }
    }
    // std::from_chars for double is missing from some standard libraries, so use strtod on a copy.
    const std::string copy(s);
    char* end = nullptr;
    const double v = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size()) {
        return std::nullopt;
    }
    return v;
}

}  // namespace

// --- TableModel -------------------------------------------------------------------------

/// Gives no special color.
std::optional<Color> TableModel::cell_color(std::size_t, std::size_t) const {
    return std::nullopt;
}

/// Gives no progress.
std::optional<float> TableModel::cell_progress(std::size_t, std::size_t) const {
    return std::nullopt;
}

/// Does not sort.
void TableModel::sort(std::size_t, bool) {}

// --- StringTableModel -------------------------------------------------------------------

/// Sets one text color for all cells of a column.
void StringTableModel::set_column_color(std::size_t column, Color color) {
    if (colors_.size() <= column) {
        colors_.resize(column + 1);
    }
    colors_[column] = color;
}

/// Shows the cells of a column as progress bars, or as text again.
void StringTableModel::set_progress_column(std::size_t column, bool progress) {
    if (progress_.size() <= column) {
        progress_.resize(column + 1, false);
    }
    progress_[column] = progress;
}

/// Gives the progress of a cell in a progress column: its number in percent, from 0 to 1.
std::optional<float> StringTableModel::cell_progress(std::size_t row, std::size_t column) const {
    if (column >= progress_.size() || !progress_[column] || column >= rows_[row].size()) {
        return std::nullopt;
    }
    const std::string_view text = rows_[row][column];
    if (text.find(':') != std::string_view::npos) {
        return std::nullopt;
    }
    const auto n = as_number(text);
    if (!n) {
        return std::nullopt;
    }
    return std::clamp(static_cast<float>(*n / 100.0), 0.0f, 1.0f);
}

/// Gives the text of a cell, or an empty text for a short row.
std::string_view StringTableModel::cell(std::size_t row, std::size_t column) const {
    const auto& r = rows_[row];
    return column < r.size() ? std::string_view(r[column]) : std::string_view{};
}

/// Gives the color of the column, if it has one.
std::optional<Color> StringTableModel::cell_color(std::size_t, std::size_t column) const {
    return column < colors_.size() ? colors_[column] : std::nullopt;
}

/// Sorts the rows by a column: numbers by value before text, text without case. The keys are made once, so a
/// comparison does not parse or copy text.
void StringTableModel::sort(std::size_t column, bool ascending) {
    struct SortKey {
        bool is_number;
        double number;
        std::string text;
        std::size_t index;
    };
    std::vector<SortKey> keys;
    keys.reserve(rows_.size());
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const std::string_view cell =
            column < rows_[i].size() ? std::string_view(rows_[i][column]) : std::string_view{};
        const auto n = as_number(cell);
        std::string lower;
        if (!n) {
            lower.reserve(cell.size());
            for (char ch : cell) {
                lower += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
        }
        keys.push_back({n.has_value(), n.value_or(0), std::move(lower), i});
    }
    const auto less = [](const SortKey& a, const SortKey& b) {
        if (a.is_number != b.is_number) {
            return a.is_number;
        }
        return a.is_number ? a.number < b.number : a.text < b.text;
    };
    std::stable_sort(keys.begin(), keys.end(),
                     [&](const SortKey& a, const SortKey& b) { return ascending ? less(a, b) : less(b, a); });
    std::vector<std::vector<std::string>> sorted;
    sorted.reserve(rows_.size());
    for (const SortKey& k : keys) {
        sorted.push_back(std::move(rows_[k.index]));
    }
    rows_ = std::move(sorted);
}

// --- Table ------------------------------------------------------------------------------

/// Makes a table with columns and a model.
Table::Table(std::vector<Column> columns, std::shared_ptr<TableModel> model, SelectionMode mode)
    : RowList(mode), columns_(std::move(columns)), model_(std::move(model)) {}

/// Replaces the model and clears the selection.
void Table::set_model(Context& ctx, std::shared_ptr<TableModel> model) {
    model_ = std::move(model);
    sort_column_.reset();
    select(ctx, no_row);
    rows_changed(ctx);
}

/// Sorts the model by a column, clears the selection and calls the sort function.
void Table::sort_by(Context& ctx, std::size_t column, bool ascending) {
    if (column >= columns_.size()) {
        return;
    }
    sort_column_ = column;
    sort_ascending_ = ascending;
    model_->sort(column, ascending);
    select(ctx, no_row);
    ctx.invalidate();
    if (on_sort_) {
        on_sort_(column, ascending);
    }
}

/// Gives the left edge and the width of each column. Flex columns share the free width, and are at least their
/// width.
std::vector<std::pair<float, float>> Table::column_spans() const {
    const float total = content_width();
    float fixed = 0;
    float flex = 0;
    for (const Column& c : columns_) {
        fixed += c.width;
        flex += c.flex;
    }
    const float free = std::max(0.0f, total - fixed);
    std::vector<std::pair<float, float>> spans;
    spans.reserve(columns_.size());
    float x = bounds().x;
    for (const Column& c : columns_) {
        const float w = c.width + (flex > 0 ? free * c.flex / flex : 0);
        spans.emplace_back(x, w);
        x += w;
    }
    return spans;
}

/// Gives the sum of the column widths, and the height of RowList.
Size Table::measure_content(Context& ctx, Size available) {
    float w = 0;
    for (const Column& c : columns_) {
        w += c.width;
    }
    const Size base = RowList::measure_content(ctx, available);
    return {std::max(w, std::min(available.width, w)), base.height};
}

/// Gives the caption text with padding.
float Table::header_height(const Theme& theme) const noexcept {
    return std::round(theme.metrics.caption_size * 1.2f + 2 * kHeaderPadY);
}

/// Paints the titles in muted semi-bold caption text, the sort arrow and the line below.
void Table::paint_header(Painter& p, Context& ctx, const Rect& r) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const TextStyle style{t.metrics.caption_size, 600};
    const auto spans = column_spans();
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        const Column& col = columns_[i];
        const auto [x, w] = spans[i];
        const bool sorted = sort_column_ == i;
        const float arrow = sorted ? kSortArrow + kSortGap : 0;
        const float room = std::max(0.0f, w - 2 * kCellPadX - arrow);
        const TextRun& run = detail::shape_fitted(ctx.font(), col.title, style, room);
        const float tx = col.align == TextAlign::right    ? x + w - kCellPadX - run.width
                         : col.align == TextAlign::center ? x + (w - run.width) / 2
                                                          : x + kCellPadX;
        p.draw_text(run, {tx, detail::baseline_in(r, run)}, sorted ? c.text : c.text_muted);
        if (sorted) {
            // The arrow goes after the title, or before it in a right-aligned column.
            const float ax = col.align == TextAlign::right ? tx - kSortGap - kSortArrow : tx + run.width + kSortGap;
            const float cy = r.y + r.height / 2;
            Path tri;
            if (sort_ascending_) {
                tri.move_to({ax, cy + 2}).line_to({ax + kSortArrow / 2, cy - 2}).line_to({ax + kSortArrow, cy + 2});
            } else {
                tri.move_to({ax, cy - 2}).line_to({ax + kSortArrow / 2, cy + 2}).line_to({ax + kSortArrow, cy - 2});
            }
            p.stroke_path(tri, Stroke{c.text, 1.5f, LineCap::round});
        }
    }
    if (grid_lines_ == GridLines::vertical || grid_lines_ == GridLines::both) {
        paint_column_lines(p, c, r.y, r.bottom() - 1);
    }
    p.fill_rect({r.x, r.bottom() - 1, r.width, 1}, c.line_strong, 0);
}

/// Paints a 1-pixel line in the line color at the right edge of each column but the last.
void Table::paint_column_lines(Painter& p, const Palette& c, float top, float bottom) const {
    const auto spans = column_spans();
    for (std::size_t i = 0; i + 1 < spans.size(); ++i) {
        const float edge = std::round(spans[i].first + spans[i].second) - 1;
        p.fill_rect({edge, top, 1, bottom - top}, c.line, 0);
    }
}

/// Gives the fixed-width column whose right edge is within a few pixels of x.
std::optional<std::size_t> Table::edge_at(float x) const {
    const auto spans = column_spans();
    for (std::size_t i = 0; i < spans.size(); ++i) {
        const float edge = spans[i].first + spans[i].second;
        if (columns_[i].flex == 0 && std::abs(x - edge) <= kEdgeGrab) {
            return i;
        }
    }
    return std::nullopt;
}

/// Starts a resize on a column edge, or sorts on a click on a sortable title.
bool Table::on_header_pointer(Context& ctx, const PointerEvent& e, const Rect&) {
    if (e.type == PointerType::move) {
        if (!resizing_) {
            return false;
        }
        Column& col = columns_[*resizing_];
        col.width = std::max(kMinColumn, resize_start_width_ + e.position.x - resize_start_x_);
        ctx.invalidate();
        return true;
    }
    if (e.type == PointerType::up) {
        const bool used = resizing_.has_value();
        resizing_.reset();
        return used;
    }
    if (e.type != PointerType::down || e.button != PointerButton::left) {
        return false;
    }
    if (const auto edge = edge_at(e.position.x)) {
        resizing_ = edge;
        resize_start_x_ = e.position.x;
        resize_start_width_ = columns_[*edge].width;
        return true;
    }
    const auto spans = column_spans();
    for (std::size_t i = 0; i < spans.size(); ++i) {
        if (e.position.x >= spans[i].first && e.position.x < spans[i].first + spans[i].second) {
            if (columns_[i].sortable) {
                sort_by(ctx, i, sort_column_ == i ? !sort_ascending_ : true);
            }
            return true;
        }
    }
    return true;
}

/// Paints the row background, the grid lines and the cells. A selected row gets the accent tint and a bar on the
/// left.
void Table::paint_row(Painter& p, Context& ctx, std::size_t row, const Rect& r, RowState s) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const bool on = enabled();
    if (s.selected) {
        p.fill_rect(r, Color::mix(c.surface, on ? c.accent : c.line_strong, 0.22f), 0);
        p.fill_rect({r.x, r.y, kSelectBar, r.height}, on ? c.accent : c.line_strong, 0);
    } else if (s.hovered && on) {
        p.fill_rect(r, c.control, 0);
    }
    if (grid_lines_ == GridLines::horizontal || grid_lines_ == GridLines::both) {
        p.fill_rect({r.x, r.bottom() - 1, r.width, 1}, c.line, 0);
    }
    if (grid_lines_ == GridLines::vertical || grid_lines_ == GridLines::both) {
        paint_column_lines(p, c, r.y, r.bottom());
    }
    if (s.cursor) {
        p.stroke_rect(r, Stroke{c.focus, 1}, 0);
    }
    const auto spans = column_spans();
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        const Column& col = columns_[i];
        const auto [x, w] = spans[i];
        const TextStyle style{t.metrics.body_size, 400, 100, col.numeric};
        if (const auto progress = model_->cell_progress(row, i)) {
            paint_progress_cell(p, ctx, row, i, {x, r.y, w, r.height}, *progress);
            continue;
        }
        const TextRun& run =
            detail::shape_fitted(ctx.font(), model_->cell(row, i), style, std::max(0.0f, w - 2 * kCellPadX));
        const float tx = col.align == TextAlign::right    ? x + w - kCellPadX - run.width
                         : col.align == TextAlign::center ? x + (w - run.width) / 2
                                                          : x + kCellPadX;
        Color color = c.text;
        if (const auto special = model_->cell_color(row, i)) {
            color = *special;
        }
        p.draw_text(run, {tx, detail::baseline_in(r, run)}, on ? color : c.text_disabled);
    }
}

/// Paints a progress bar in a cell: a track and a fill, and the cell text on the right in tabular digits.
void Table::paint_progress_cell(Painter& p, Context& ctx, std::size_t row, std::size_t column, const Rect& cell,
                                float progress) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const bool on = enabled();
    const TextStyle style{t.metrics.caption_size, 400, 100, true};
    const float inner = std::max(0.0f, cell.width - 2 * kCellPadX);
    const std::string_view text = model_->cell(row, column);
    float text_width = 0;
    if (!text.empty()) {
        // The text gets at least the width of "100%", so that the bars of all rows end at the same place.
        text_width = ctx.font().shape("100%", style).width;
        const TextRun& run = detail::shape_fitted(ctx.font(), text, style, inner);
        text_width = std::max(text_width, run.width);
        const float tx = cell.right() - kCellPadX - run.width;
        p.draw_text(run, {tx, detail::baseline_in(cell, run)}, on ? c.text_muted : c.text_disabled);
    }
    const float gap = text.empty() ? 0.0f : 8.0f;
    const float bar_width = inner - text_width - gap;
    if (bar_width < 8) {
        return;  // No room for a bar next to the text.
    }
    constexpr float bar_height = 6;
    const Rect track{cell.x + kCellPadX, cell.y + std::round((cell.height - bar_height) / 2), bar_width, bar_height};
    p.fill_rect(track, c.control, bar_height / 2);
    if (progress > 0) {
        Color fill = c.accent;
        if (const auto special = model_->cell_color(row, column)) {
            fill = *special;
        }
        // The fill is at least as wide as it is high, so that a small progress shows a round dot.
        const float fw = std::max(bar_height, bar_width * progress);
        p.fill_rect({track.x, track.y, fw, bar_height}, on ? fill : c.line_strong, bar_height / 2);
    }
}

}  // namespace dc::ui
