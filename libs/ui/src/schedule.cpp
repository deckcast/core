// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/schedule.hpp>

#include <deckcast/ui/icon.hpp>
#include <deckcast/ui/painter.hpp>
#include <deckcast/ui/path.hpp>
#include <deckcast/ui/root.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "draw_util.hpp"

namespace dc::ui {

// --- Dates ------------------------------------------------------------------------------

/// Gives the date for a number of days from 1970-01-01. This is the civil_from_days algorithm of Howard Hinnant.
Date Date::from_days(long long days) noexcept {
    const long long z = days + 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const long long doe = z - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    const long long d = doy - (153 * mp + 2) / 5 + 1;
    const long long m = mp < 10 ? mp + 3 : mp - 9;
    const long long y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    return Date{static_cast<int>(y), static_cast<int>(m), static_cast<int>(d)};
}

/// Gives the number of days from 1970-01-01. This is the days_from_civil algorithm of Howard Hinnant.
long long Date::to_days() const noexcept {
    const long long y = static_cast<long long>(year) - (month <= 2 ? 1 : 0);
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long m = month;
    const long long doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + day - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/// Gives the same day in another month, or the last day of that month when it is shorter.
Date Date::add_months(int months) const noexcept {
    const int index = year * 12 + (month - 1) + months;
    const int y = index >= 0 ? index / 12 : (index - 11) / 12;
    const int m = index - y * 12 + 1;
    return Date{y, m, std::min(day, days_in_month(y, m))};
}

/// Gives the day of the week, from 0 (Monday) to 6 (Sunday). 1970-01-01 was a Thursday.
int Date::weekday() const noexcept {
    const long long d = to_days();
    return static_cast<int>(((d % 7) + 7 + 3) % 7);
}

/// Tells if the month and the day are in range.
bool Date::valid() const noexcept {
    return month >= 1 && month <= 12 && day >= 1 && day <= days_in_month(year, month);
}

/// Gives the date in ISO 8601 form.
std::string Date::iso() const {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%04d-%02d-%02d", year, month, day);
    return buffer;
}

/// Gives the number of days in a month.
int Date::days_in_month(int year, int month) noexcept {
    static constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 0;
    }
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : days[month - 1];
}

/// Gives the English name of a month.
const char* month_name(int month) noexcept {
    static constexpr const char* names[] = {"January", "February", "March",     "April",   "May",      "June",
                                            "July",    "August",   "September", "October", "November", "December"};
    return month >= 1 && month <= 12 ? names[month - 1] : "";
}

/// Gives the short English name of a weekday.
const char* weekday_name(int weekday) noexcept {
    static constexpr const char* names[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    return weekday >= 0 && weekday <= 6 ? names[weekday] : "";
}

/// Gives a time of day as text, for example "18:05".
std::string time_text(int minutes) {
    char buffer[16];
    const int m = std::clamp(minutes, 0, 24 * 60);
    std::snprintf(buffer, sizeof buffer, "%02d:%02d", m / 60, m % 60);
    return buffer;
}

// --- Events and pills -------------------------------------------------------------------

/// Makes an event on a day, from start to end.
ScheduleEvent::ScheduleEvent(std::string name, Date on, int from, int to)
    : title(std::move(name)), date(on), start(from), end(std::max(from, to)) {}

/// Makes an event that takes all day.
ScheduleEvent::ScheduleEvent(std::string name, Date on)
    : title(std::move(name)), date(on), start(0), end(24 * 60), all_day(true) {}

namespace {

/// Gives the color of an event: its own color, or the product color.
Color event_color(const Theme& t, const ScheduleEvent& e) noexcept {
    return e.color.value_or(t.colors.accent);
}

/// Gives the text style of pills.
TextStyle pill_style(const Theme& t) noexcept {
    return {t.metrics.small_size, 500};
}

}  // namespace

/// Paints an event pill. A pill that is tall enough shows the title and the time range on two lines. A short pill
/// shows one line, with the start time first when show_time is true.
void paint_pill(Painter& painter, Context& ctx, const Rect& r, const ScheduleEvent& event, bool selected,
                bool show_time) {
    const Theme& t = ctx.theme();
    const Color c = event_color(t, event);
    const float radius = std::min(4.0f, r.height / 2);
    painter.fill_rect(r, c.with_alpha(selected ? 0.4f : 0.22f), radius);
    painter.push_clip(Rect{r.x, r.y, 3, r.height});
    painter.fill_rect(r, c, radius);
    painter.pop_clip();
    if (selected) {
        painter.stroke_rect(r.inset(0.5f), Stroke{c, 1}, radius);
    }
    const TextStyle style = pill_style(t);
    const TextStyle bold{style.size, 700};
    const float room = std::max(0.0f, r.width - 8 - 4);
    const float x = r.x + 8;
    painter.push_clip(r);
    if (r.height >= 34 && !event.all_day) {
        const TextRun& title = detail::shape_fitted(ctx.font(), event.title, bold, room);
        const float a = title.ascent;
        painter.draw_text(title, {x, r.y + 4 + a}, t.colors.text);
        const std::string range = time_text(event.start) + "–" + time_text(event.end);
        const TextRun& time = detail::shape_fitted(ctx.font(), range, style, room);
        painter.draw_text(time, {x, r.y + 4 + a + std::round(style.size * 1.3f)}, t.colors.text_muted);
    } else {
        std::string line = event.title;
        if (show_time && !event.all_day) {
            line = time_text(event.start) + " " + event.title;
        }
        const TextRun& run = detail::shape_fitted(ctx.font(), line, style, room);
        painter.draw_text(run, {x, detail::baseline_in(r, run)}, t.colors.text);
    }
    painter.pop_clip();
}

// --- MonthCalendar ----------------------------------------------------------------------

namespace {

constexpr float cell_height = 92;   ///< Height of a day cell.
constexpr float compact_cell = 34;  ///< Width and height of a compact day cell.
constexpr float compact_pad = 10;   ///< Space round a compact calendar, which is a popup.
constexpr float pill_height = 18;   ///< Height of a pill in a day cell.
constexpr float pill_gap = 3;       ///< Space between two pills.
constexpr float pill_top = 28;      ///< Space from the top of a cell to the first pill.
constexpr float nav_size = 28;      ///< Size of the month buttons.

/// Gives the background of popups: a raised control color in dark mode, and white in light mode.
Color raised_fill(const Theme& t) noexcept {
    return t.mode == Mode::dark ? t.colors.control : t.colors.surface;
}

}  // namespace

/// Makes a calendar that shows the month of a date and selects that date.
MonthCalendar::MonthCalendar(Date selected) : selected_(selected), month_(selected.first_of_month()) {}

/// Sets the events.
void MonthCalendar::set_events(std::vector<ScheduleEvent> events) {
    events_ = std::move(events);
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Selects a date and shows its month.
void MonthCalendar::set_selected(Date date) noexcept {
    selected_ = date;
    month_ = date.first_of_month();
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Shows the month of a date.
void MonthCalendar::show_month(Date date) noexcept {
    month_ = date.first_of_month();
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Gives the Monday on or before the first day of the month.
Date MonthCalendar::grid_start() const noexcept {
    return month_.add_days(-month_.weekday());
}

/// Gives the height of the header: the month name row and the weekday names.
float MonthCalendar::header_height() const noexcept {
    return compact_ ? 56.0f : 64.0f;  // The title row and the weekday row.
}

/// Gives the area of the day cells.
Rect MonthCalendar::grid_area() const noexcept {
    const Rect inner = compact_ ? bounds().inset(compact_pad) : bounds();
    const float top = header_height();
    return Rect{inner.x, inner.y + top, inner.width, std::max(0.0f, inner.height - top)};
}

/// Gives the rectangle of the previous month button.
Rect MonthCalendar::previous_button() const noexcept {
    const Rect inner = compact_ ? bounds().inset(compact_pad) : bounds();
    return Rect{inner.right() - 2 * nav_size - 4, inner.y + 2, nav_size, nav_size};
}

/// Gives the rectangle of the next month button.
Rect MonthCalendar::next_button() const noexcept {
    const Rect inner = compact_ ? bounds().inset(compact_pad) : bounds();
    return Rect{inner.right() - nav_size, inner.y + 2, nav_size, nav_size};
}

/// Gives the rectangle of the cell of a date, or an empty rectangle when the date does not show.
Rect MonthCalendar::cell_rect(Date date) const noexcept {
    const long long index = date.to_days() - grid_start().to_days();
    if (index < 0 || index >= 42) {
        return Rect{};
    }
    const Rect g = grid_area();
    const float w = g.width / 7;
    const float h = g.height / 6;
    const auto col = static_cast<float>(index % 7);
    const auto row = static_cast<float>(index / 7);
    return Rect{std::round(g.x + col * w), std::round(g.y + row * h),
                std::round(g.x + (col + 1) * w) - std::round(g.x + col * w),
                std::round(g.y + (row + 1) * h) - std::round(g.y + row * h)};
}

/// Gives the indexes of the events on a date: all-day events first, then by start time.
std::vector<std::size_t> MonthCalendar::events_on(Date date) const {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < events_.size(); ++i) {
        if (events_[i].date == date) {
            out.push_back(i);
        }
    }
    std::stable_sort(out.begin(), out.end(), [this](std::size_t a, std::size_t b) {
        const ScheduleEvent& x = events_[a];
        const ScheduleEvent& y = events_[b];
        if (x.all_day != y.all_day) {
            return x.all_day;
        }
        return x.start < y.start;
    });
    return out;
}

/// Gives the indexes of the events on each of the 42 days of the grid, in time order.
std::vector<std::vector<std::size_t>> MonthCalendar::events_by_cell() const {
    std::vector<std::vector<std::size_t>> cells(42);
    const long long start = grid_start().to_days();
    for (std::size_t i = 0; i < events_.size(); ++i) {
        const long long index = events_[i].date.to_days() - start;
        if (index >= 0 && index < 42) {
            cells[static_cast<std::size_t>(index)].push_back(i);
        }
    }
    for (auto& list : cells) {
        std::stable_sort(list.begin(), list.end(), [this](std::size_t a, std::size_t b) {
            const ScheduleEvent& x = events_[a];
            const ScheduleEvent& y = events_[b];
            if (x.all_day != y.all_day) {
                return x.all_day;
            }
            return x.start < y.start;
        });
    }
    return cells;
}

/// Gives the number of pill rows that fit in a cell.
std::size_t MonthCalendar::pill_rows(const Rect& cell) const noexcept {
    const float room = cell.height - pill_top - 4;
    return room <= pill_height ? (room >= pill_height ? 1 : 0)
                               : static_cast<std::size_t>((room + pill_gap) / (pill_height + pill_gap));
}

/// Gives the rectangle of the pill at a row of a cell.
Rect MonthCalendar::pill_rect(const Rect& cell, std::size_t row) const noexcept {
    return Rect{cell.x + 4, cell.y + pill_top + static_cast<float>(row) * (pill_height + pill_gap), cell.width - 8,
                pill_height};
}

/// Gives the size of the grid.
Size MonthCalendar::measure_content(Context&, Size available) {
    if (compact_) {
        return {7 * compact_cell + 2 * compact_pad, header_height() + 6 * compact_cell + 2 * compact_pad};
    }
    const float w = available.width > 0 ? std::max(available.width, 7 * 60.0f) : 7 * 100.0f;
    return {w, header_height() + 6 * cell_height};
}

/// Paints the header, the weekday names, the days and the pills. A compact calendar paints a popup frame round it,
/// and dots in place of pills.
void MonthCalendar::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect& b = bounds();
    if (compact_) {
        detail::paint_shadow(painter, b, 10);
        painter.fill_rect(b, raised_fill(t), 10);
        painter.stroke_rect(b.inset(0.5f), Stroke{c.line_strong, 1}, 10);
    }
    const Rect inner = compact_ ? b.inset(compact_pad) : b;

    // The month name and the buttons.
    const std::string title = std::string(month_name(month_.month)) + " " + std::to_string(month_.year);
    const TextStyle title_style{compact_ ? t.metrics.body_size : t.metrics.heading_size, 700};
    const TextRun& tr = ctx.font().shape(title, title_style);
    painter.draw_text(
        tr, {inner.x + (compact_ ? 4 : 0), detail::baseline_in(Rect{inner.x, inner.y, inner.width, nav_size + 4}, tr)},
        c.text);
    for (const auto& [rect, icon] :
         {std::pair{previous_button(), Icon::chevron_left}, std::pair{next_button(), Icon::chevron_right}}) {
        painter.stroke_rect(rect.inset(0.5f), Stroke{c.line_strong, 1}, t.metrics.radius);
        draw_icon(painter, icon, rect.inset(7), c.text_muted);
    }

    // The weekday names.
    const Rect g = grid_area();
    const TextStyle small{t.metrics.small_size, 500};
    for (int d = 0; d < 7; ++d) {
        const Rect cell = cell_rect(grid_start().add_days(d));
        const TextRun& run = ctx.font().shape(weekday_name(d), small);
        const float x = compact_ ? cell.x + (cell.width - run.width) / 2 : cell.x + 8;
        painter.draw_text(run, {x, g.y - 8}, c.text_muted);
    }

    // The days.
    if (!compact_) {
        painter.stroke_rect(g.inset(0.5f), Stroke{c.line, 1}, 0);
    }
    const TextStyle number{t.metrics.caption_size, 500, 100, true};
    const auto by_cell = events_by_cell();
    for (int i = 0; i < 42; ++i) {
        const Date day = grid_start().add_days(i);
        const Rect cell = cell_rect(day);
        const bool in_month = day.month == month_.month;
        const bool is_selected = day == selected_;
        const bool is_today = today_.has_value() && *today_ == day;
        if (!compact_) {
            if (i % 7 != 0) {
                painter.stroke_line({cell.x + 0.5f, cell.y}, {cell.x + 0.5f, cell.bottom()}, Stroke{c.line, 1});
            }
            if (i >= 7) {
                painter.stroke_line({cell.x, cell.y + 0.5f}, {cell.right(), cell.y + 0.5f}, Stroke{c.line, 1});
            }
            if (is_selected) {
                painter.fill_rect(cell.inset(1), c.accent.with_alpha(0.10f));
                painter.stroke_rect(cell.inset(1.5f), Stroke{c.accent, 1}, 2);
            }
        }
        const std::string text = std::to_string(day.day);
        const TextRun& run = ctx.font().shape(text, number);
        const Color fg = !in_month ? c.text_disabled : c.text;
        if (compact_) {
            const Point center = cell.center();
            const float radius = compact_cell / 2 - 3;
            Color color = fg;
            if (is_selected) {
                painter.fill_circle(center, radius, c.accent);
                color = c.on_accent;
            } else if (is_today) {
                painter.stroke_circle(center, radius - 0.5f, Stroke{c.accent, 1});
            }
            painter.draw_text(run, {center.x - run.width / 2, detail::baseline_in(cell, run)}, color);
            if (!by_cell[static_cast<std::size_t>(i)].empty() && !is_selected) {
                painter.fill_circle({center.x, cell.bottom() - 5}, 1.8f, c.accent);
            }
            continue;
        }
        // A large cell: the number in the top-left corner, in a circle for today.
        const Point at{cell.x + 8, cell.y + 6};
        if (is_today) {
            const float d = std::max(run.width + 10, run.height() + 4);
            painter.fill_rect(Rect{at.x - 4, at.y - 2, d, run.height() + 4}, c.accent, (run.height() + 4) / 2);
            painter.draw_text(run, {at.x - 4 + (d - run.width) / 2, at.y + run.ascent}, c.on_accent);
        } else {
            painter.draw_text(run, {at.x, at.y + run.ascent}, fg);
        }
        const auto& list = by_cell[static_cast<std::size_t>(i)];
        const std::size_t rows = pill_rows(cell);
        const bool more = list.size() > rows;
        const std::size_t shown = more ? (rows > 0 ? rows - 1 : 0) : list.size();
        for (std::size_t k = 0; k < shown; ++k) {
            paint_pill(painter, ctx, pill_rect(cell, k), events_[list[k]], false, true);
        }
        if (more && rows > 0) {
            const std::string label = "+" + std::to_string(list.size() - shown) + " more";
            const TextRun& m = ctx.font().shape(label, small);
            const Rect r = pill_rect(cell, shown);
            painter.draw_text(m, {r.x + 4, detail::baseline_in(r, m)}, c.text_muted);
        }
    }
}

/// Selects a date, shows its month and calls the select function.
void MonthCalendar::choose(Context& ctx, Date date) {
    selected_ = date;
    if (date.first_of_month() != month_) {
        month_ = date.first_of_month();
    }
    ctx.invalidate();
    if (on_select_) {
        on_select_(date);
    }
}

/// Changes the month with the header buttons, clicks pills, and selects the day under the pointer.
bool MonthCalendar::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type != PointerType::down || e.button != PointerButton::left) {
        return e.type == PointerType::up;
    }
    if (previous_button().contains(e.position)) {
        show_month(month_.add_months(-1));
        ctx.invalidate();
        return true;
    }
    if (next_button().contains(e.position)) {
        show_month(month_.add_months(1));
        ctx.invalidate();
        return true;
    }
    for (int i = 0; i < 42; ++i) {
        const Date day = grid_start().add_days(i);
        const Rect cell = cell_rect(day);
        if (!cell.contains(e.position)) {
            continue;
        }
        if (!compact_) {
            const auto list = events_on(day);
            const std::size_t rows = pill_rows(cell);
            const std::size_t shown = list.size() > rows ? (rows > 0 ? rows - 1 : 0) : list.size();
            for (std::size_t k = 0; k < shown; ++k) {
                if (pill_rect(cell, k).contains(e.position)) {
                    selected_ = day;
                    ctx.invalidate();
                    if (on_event_) {
                        on_event_(list[k]);
                    }
                    return true;
                }
            }
        }
        choose(ctx, day);
        return true;
    }
    return true;
}

/// Moves the selection with the arrows, Home, End, Page Up and Page Down, and selects with Enter or Space.
bool MonthCalendar::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    Date next = selected_;
    switch (e.key) {
        case Key::left: next = selected_.add_days(-1); break;
        case Key::right: next = selected_.add_days(1); break;
        case Key::up: next = selected_.add_days(-7); break;
        case Key::down: next = selected_.add_days(7); break;
        case Key::home: next = selected_.add_days(-selected_.weekday()); break;
        case Key::end: next = selected_.add_days(6 - selected_.weekday()); break;
        case Key::page_up: next = selected_.add_months(-1); break;
        case Key::page_down: next = selected_.add_months(1); break;
        case Key::enter:
        case Key::space: choose(ctx, selected_); return true;
        default: return false;
    }
    selected_ = next;
    month_ = next.first_of_month();
    ctx.invalidate();
    return true;
}

// --- DatePicker -------------------------------------------------------------------------

/// Makes a date picker.
DatePicker::DatePicker(Date date) : date_(date) {}

/// Closes the open calendar, so that its functions do not use the picker after it is freed.
DatePicker::~DatePicker() {
    if (calendar_ != nullptr && root() != nullptr) {
        root()->close_popup(calendar_);
    }
}

/// Changes the date.
void DatePicker::set_date(Date date) noexcept {
    date_ = date;
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Gives the date as text, for example "Tue 8 December 2026".
std::string DatePicker::format(Date date) {
    return std::string(weekday_name(date.weekday())) + " " + std::to_string(date.day) + " " + month_name(date.month) +
           " " + std::to_string(date.year);
}

/// Sets the date and calls the change function when it changed.
void DatePicker::choose(Date date) {
    if (date == date_) {
        return;
    }
    date_ = date;
    if (root() != nullptr) {
        root()->context().invalidate();
    }
    if (on_change_) {
        on_change_(date);
    }
}

/// Opens a compact calendar below the field. A click on a day picks it and closes the calendar.
void DatePicker::open_calendar(Context& ctx) {
    if (calendar_ != nullptr) {
        return;
    }
    auto cal = std::make_unique<MonthCalendar>(date_);
    cal->set_compact(true);
    if (today_) {
        cal->set_today(*today_);
    }
    cal->on_select([this](Date d) {
        choose(d);
        if (calendar_ != nullptr && root() != nullptr) {
            root()->close_popup(calendar_);
        }
    });
    PopupOptions options;
    options.anchor = bounds();
    options.on_close = [this] { calendar_ = nullptr; };
    calendar_ = &ctx.root().open_popup(std::move(cal), std::move(options));
    ctx.invalidate();
}

/// Gives the size of the longest date text plus the icon, and the field height.
Size DatePicker::measure_content(Context& ctx, Size) {
    const Theme& t = ctx.theme();
    const float w = ctx.font().shape("Wed 30 September 2026", TextStyle{t.metrics.body_size, 400}).width;
    return {std::ceil(w + 12 + 12 + 24), t.metrics.field_height};
}

/// Paints the field, the date and the calendar icon.
void DatePicker::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    painter.fill_rect(b, t.colors.field, t.metrics.radius);
    const Color edge = calendar_ != nullptr ? t.colors.accent : hovered() ? t.colors.cap_line : t.colors.line_strong;
    painter.stroke_rect(b.inset(t.metrics.border / 2), Stroke{edge, t.metrics.border}, t.metrics.radius);
    const TextStyle style{t.metrics.body_size, 400};
    const TextRun& run = detail::shape_fitted(ctx.font(), format(date_), style, b.width - 12 - 36);
    painter.draw_text(run, {b.x + 12, detail::baseline_in(b, run)}, enabled() ? t.colors.text : t.colors.text_disabled);
    draw_icon(painter, Icon::calendar, Rect{b.right() - 12 - 16, b.y + (b.height - 16) / 2, 16, 16},
              t.colors.text_muted);
}

/// Opens the calendar on a left press.
bool DatePicker::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type == PointerType::down && e.button == PointerButton::left) {
        open_calendar(ctx);
        return true;
    }
    return e.type == PointerType::up && e.button == PointerButton::left;
}

/// Opens the calendar with Space, Enter or Alt+Down, and moves one day with Up and Down.
bool DatePicker::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    switch (e.key) {
        case Key::space:
        case Key::enter: open_calendar(ctx); return true;
        case Key::down:
            if ((e.modifiers & mod_alt) != 0) {
                open_calendar(ctx);
            } else {
                choose(date_.add_days(1));
            }
            return true;
        case Key::up: choose(date_.add_days(-1)); return true;
        default: return false;
    }
}

// --- TimeGrid ---------------------------------------------------------------------------

namespace {

constexpr float hour_height = 44;  ///< The height of one hour in the measured size.
constexpr float day_width = 120;   ///< The width of one day in the measured size.

}  // namespace

/// Makes a grid of a number of days from a first day.
TimeGrid::TimeGrid(Date first, int days) : first_(first), days_(std::clamp(days, 1, 14)) {}

/// Sets the events.
void TimeGrid::set_events(std::vector<ScheduleEvent> events) {
    events_ = std::move(events);
    selected_ = -1;
    place_blocks();
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Changes the first day and the number of days.
void TimeGrid::set_days(Date first, int days) {
    first_ = first;
    days_ = std::clamp(days, 1, 14);
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
}

/// Sets the hours that show.
void TimeGrid::set_hours(int first_hour, int last_hour) noexcept {
    first_hour_ = std::clamp(first_hour, 0, 23);
    last_hour_ = std::clamp(last_hour, first_hour_ + 1, 24);
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
}

/// Sets the time of the now line.
void TimeGrid::set_now(std::optional<Date> day, int minute) noexcept {
    now_day_ = day;
    now_minute_ = minute;
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Gives the y position of a minute.
float TimeGrid::y_of(int minute) const noexcept {
    const Rect& b = bounds();
    const float hours = static_cast<float>(last_hour_ - first_hour_);
    const float hh = (b.height - head()) / hours;
    return b.y + head() + (static_cast<float>(minute) / 60.0f - static_cast<float>(first_hour_)) * hh;
}

/// Gives the rectangle of a day column.
Rect TimeGrid::day_rect(int column) const noexcept {
    const Rect& b = bounds();
    const float w = (b.width - gutter()) / static_cast<float>(days_);
    const float x0 = std::round(b.x + gutter() + static_cast<float>(column) * w);
    const float x1 = std::round(b.x + gutter() + static_cast<float>(column + 1) * w);
    return Rect{x0, b.y + head(), x1 - x0, b.height - head()};
}

/// Gives the rectangle of the block of an event.
Rect TimeGrid::event_rect(std::size_t index) const noexcept {
    return index < blocks_.size() ? blocks_[index] : Rect{};
}

/// Gives a height of 44 logical pixels for each hour and a width of 120 for each day.
Size TimeGrid::measure_content(Context&, Size available) {
    const float w = gutter() + day_width * static_cast<float>(days_);
    return {std::max(w, available.width), head() + hour_height * static_cast<float>(last_hour_ - first_hour_)};
}

/// Puts the event blocks.
void TimeGrid::arrange_content(Context&) {
    place_blocks();
}

/// Puts the timed events of each day in lanes. Events that overlap, directly or through a chain of other events,
/// form a group, and the group shares the width of the day between its lanes.
void TimeGrid::place_blocks() {
    blocks_.assign(events_.size(), Rect{});
    if (bounds().empty()) {
        return;
    }
    for (int col = 0; col < days_; ++col) {
        const Date day = first_.add_days(col);
        std::vector<std::size_t> list;
        for (std::size_t i = 0; i < events_.size(); ++i) {
            const ScheduleEvent& e = events_[i];
            if (e.date == day && !e.all_day && e.end > first_hour_ * 60 && e.start < last_hour_ * 60) {
                list.push_back(i);
            }
        }
        std::stable_sort(list.begin(), list.end(), [this](std::size_t a, std::size_t b) {
            return events_[a].start != events_[b].start ? events_[a].start < events_[b].start
                                                        : events_[a].end > events_[b].end;
        });
        const Rect column = day_rect(col);
        std::size_t g = 0;
        while (g < list.size()) {
            // Find the group: the events until one starts after all before it ended.
            std::vector<int> lane_end;
            std::vector<std::size_t> lane_of;
            int group_end = 0;
            std::size_t k = g;
            for (; k < list.size(); ++k) {
                const ScheduleEvent& e = events_[list[k]];
                if (k > g && e.start >= group_end) {
                    break;
                }
                group_end = std::max(group_end, e.end);
                std::size_t lane = 0;
                while (lane < lane_end.size() && lane_end[lane] > e.start) {
                    ++lane;
                }
                if (lane == lane_end.size()) {
                    lane_end.push_back(e.end);
                } else {
                    lane_end[lane] = e.end;
                }
                lane_of.push_back(lane);
            }
            const auto lanes = static_cast<float>(lane_end.size());
            const float w = (column.width - 6) / lanes;
            for (std::size_t j = g; j < k; ++j) {
                const ScheduleEvent& e = events_[list[j]];
                const float x = column.x + 3 + static_cast<float>(lane_of[j - g]) * w;
                const float y0 = std::round(y_of(std::max(e.start, first_hour_ * 60))) + 1;
                const float y1 = std::round(y_of(std::min(e.end, last_hour_ * 60))) - 1;
                blocks_[list[j]] = Rect{std::round(x), y0, std::round(w) - 2, std::max(18.0f, y1 - y0)};
            }
            g = k;
        }
    }
}

/// Paints the day names, the hour lines and labels, the blocks and the now line.
void TimeGrid::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect& b = bounds();
    const TextStyle small{t.metrics.small_size, 400, 100, true};
    const TextStyle day_style{t.metrics.caption_size, 600};

    // The day names, and the lines between the days.
    for (int col = 0; col < days_; ++col) {
        const Date day = first_.add_days(col);
        const Rect r = day_rect(col);
        const bool today = now_day_.has_value() && *now_day_ == day;
        const std::string name = std::string(weekday_name(day.weekday())) + " " + std::to_string(day.day);
        const TextRun& run = ctx.font().shape(name, day_style);
        painter.draw_text(run, {r.x + 8, detail::baseline_in(Rect{r.x, b.y, r.width, head()}, run)},
                          today ? c.accent : c.text);
        painter.stroke_line({r.x + 0.5f, b.y + head()}, {r.x + 0.5f, b.bottom()}, Stroke{c.line, 1});
    }
    const float right = b.right() - 0.5f;
    painter.stroke_line({right, b.y + head()}, {right, b.bottom()}, Stroke{c.line, 1});

    // The hour lines and labels.
    for (int h = first_hour_; h <= last_hour_; ++h) {
        const float y = std::round(y_of(h * 60)) + 0.5f;
        painter.stroke_line({b.x + gutter() - 4, y}, {b.right(), y}, Stroke{c.line, 1});
        if (h < last_hour_) {
            const TextRun& run = ctx.font().shape(time_text(h * 60), small);
            painter.draw_text(run, {b.x + gutter() - 10 - run.width, y + run.ascent + 3}, c.text_muted);
        }
    }

    // The blocks.
    for (std::size_t i = 0; i < events_.size(); ++i) {
        if (!blocks_[i].empty()) {
            paint_pill(painter, ctx, blocks_[i], events_[i], static_cast<int>(i) == selected_, true);
        }
    }

    // The now line, in red, across the column of today.
    if (now_day_.has_value()) {
        const long long col = now_day_->to_days() - first_.to_days();
        if (col >= 0 && col < days_ && now_minute_ >= first_hour_ * 60 && now_minute_ <= last_hour_ * 60) {
            const Rect r = day_rect(static_cast<int>(col));
            const float y = std::round(y_of(now_minute_)) + 0.5f;
            painter.stroke_line({r.x, y}, {r.right(), y}, Stroke{c.meter_high, 2});
            painter.fill_circle({r.x + 1, y}, 4, c.meter_high);
        }
    }
}

/// Clicks an event block, or an empty slot on the half hour before the pointer.
bool TimeGrid::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type != PointerType::down || e.button != PointerButton::left) {
        return e.type == PointerType::up;
    }
    for (std::size_t i = events_.size(); i-- > 0;) {
        if (blocks_[i].contains(e.position)) {
            selected_ = static_cast<int>(i);
            ctx.invalidate();
            if (on_event_) {
                on_event_(i);
            }
            return true;
        }
    }
    for (int col = 0; col < days_; ++col) {
        const Rect r = day_rect(col);
        if (r.contains(e.position)) {
            const float hh = r.height / static_cast<float>(last_hour_ - first_hour_);
            const float minutes = (e.position.y - r.y) / hh * 60.0f;
            const int slot = first_hour_ * 60 + static_cast<int>(std::floor(minutes / 30.0f)) * 30;
            selected_ = -1;
            ctx.invalidate();
            if (on_slot_) {
                on_slot_(first_.add_days(col), slot);
            }
            return true;
        }
    }
    return false;
}

// --- AgendaList -------------------------------------------------------------------------

namespace {

constexpr float heading_height = 30;  ///< The height of a day heading.
constexpr float agenda_row = 30;      ///< The height of an event row.

}  // namespace

/// Sets the events, sorted by date, then all-day events first, then by start time.
void AgendaList::set_events(std::vector<ScheduleEvent> events) {
    events_ = std::move(events);
    std::stable_sort(events_.begin(), events_.end(), [](const ScheduleEvent& a, const ScheduleEvent& b) {
        if (a.date != b.date) {
            return a.date < b.date;
        }
        if (a.all_day != b.all_day) {
            return a.all_day;
        }
        return a.start < b.start;
    });
    hover_ = -1;
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
}

/// Gives the text of a day heading.
std::string AgendaList::heading(Date date) const {
    const std::string full = DatePicker::format(date);
    if (today_.has_value()) {
        if (date == *today_) {
            return "Today · " + full;
        }
        if (date == today_->add_days(1)) {
            return "Tomorrow · " + full;
        }
    }
    return full;
}

/// Gives the height of the headings and the rows.
Size AgendaList::measure_content(Context&, Size available) {
    float h = 0;
    for (std::size_t i = 0; i < events_.size(); ++i) {
        if (i == 0 || events_[i].date != events_[i - 1].date) {
            h += heading_height;
        }
        h += agenda_row;
    }
    return {std::max(260.0f, available.width), h};
}

/// Puts the headings and the rows from the top.
void AgendaList::arrange_content(Context&) {
    rows_.clear();
    headings_.clear();
    const Rect& b = bounds();
    float y = b.y;
    for (std::size_t i = 0; i < events_.size(); ++i) {
        if (i == 0 || events_[i].date != events_[i - 1].date) {
            headings_.emplace_back(events_[i].date, y);
            y += heading_height;
        }
        rows_.push_back(Rect{b.x, y, b.width, agenda_row});
        y += agenda_row;
    }
}

/// Paints the day headings, and for each event the time, a color dot and the title.
void AgendaList::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect& b = bounds();
    const TextStyle head_style{t.metrics.caption_size, 700};
    const TextStyle time_style{t.metrics.caption_size, 400, 100, true};
    const TextStyle body{t.metrics.body_size, 400};
    for (const auto& [date, y] : headings_) {
        const Rect r{b.x, y, b.width, heading_height};
        const bool today = today_.has_value() && date == *today_;
        const TextRun& run = ctx.font().shape(heading(date), head_style);
        painter.draw_text(run, {b.x + 4, r.bottom() - 9}, today ? c.accent : c.text_muted);
    }
    const float time_w = ctx.font().shape("00:00–00:00", time_style).width;
    for (std::size_t i = 0; i < events_.size(); ++i) {
        const ScheduleEvent& e = events_[i];
        const Rect& r = rows_[i];
        if (hovered() && static_cast<int>(i) == hover_) {
            painter.fill_rect(r, c.control, 5);
        }
        const std::string when = e.all_day ? "All day" : time_text(e.start) + "–" + time_text(e.end);
        const TextRun& tr = ctx.font().shape(when, time_style);
        painter.draw_text(tr, {r.x + 8, detail::baseline_in(r, tr)}, c.text_muted);
        const float dot_x = r.x + 8 + time_w + 14;
        painter.fill_circle({dot_x, r.center().y}, 4, event_color(t, e));
        const float x = dot_x + 12;
        const TextRun& title = detail::shape_fitted(ctx.font(), e.title, body, std::max(0.0f, r.right() - 8 - x));
        painter.draw_text(title, {x, detail::baseline_in(r, title)}, c.text);
    }
}

/// Lights the row under the pointer, and clicks a row on a press.
bool AgendaList::on_pointer(Context& ctx, const PointerEvent& e) {
    int at = -1;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].contains(e.position)) {
            at = static_cast<int>(i);
        }
    }
    if (e.type == PointerType::move || e.type == PointerType::leave) {
        const int next = e.type == PointerType::leave ? -1 : at;
        if (next != hover_) {
            hover_ = next;
            ctx.invalidate();
        }
        return false;
    }
    if (e.type == PointerType::down && e.button == PointerButton::left && at >= 0) {
        if (on_event_) {
            on_event_(static_cast<std::size_t>(at));
        }
        return true;
    }
    return false;
}

}  // namespace dc::ui
