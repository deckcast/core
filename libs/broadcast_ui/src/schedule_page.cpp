// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/schedule_page.hpp>

#include <deckcast/app/repeat_choice.hpp>
#include <deckcast/base/civil.hpp>
#include <deckcast/broadcast_ui/station_text.hpp>

#include <algorithm>
#include <array>
#include <memory>

namespace dc::broadcast_ui {

using app::Repeat;
using broadcast::PlanPart;
using broadcast::ShowChange;
using broadcast::ShowChangeKind;
using broadcast::ShowInstance;
using broadcast::ShowTime;

namespace {

constexpr s64 day_s = 86'400;
constexpr s64 minute_s = 60;
constexpr int day_minutes = 1440;

/// The width of the column with the details.
constexpr f32 side_width = 340;

/// A color of a show that a person can select.
struct ColorChoice {
    const char* name;
    u32 color;
};

/// The first one is the color of the program.
constexpr std::array<ColorChoice, 8> colors = {{
    {"Color of the program", 0},
    {"Red", 0xE5484D},
    {"Orange", 0xF76B15},
    {"Yellow", 0xE2A336},
    {"Green", 0x30A46C},
    {"Blue", 0x3E8EED},
    {"Purple", 0x8E4EC6},
    {"Gray", 0x8B8D98},
}};

/// All the repeat rules of the list are useful for a station.
std::vector<Repeat> all_repeats() {
    return {Repeat::once,   Repeat::daily,         Repeat::workdays,       Repeat::weekends,
            Repeat::weekly, Repeat::every_2_weeks, Repeat::monthly_weekday};
}

/// Gives a clock that shows a local time as it is, because a plan keeps local times.
app::WallClock local_clock(bool hours_24) {
    return app::WallClock(TimeZone::utc(), hours_24);
}

/// The fields for a date, a start and an end on the clock.
class TimeFields {
public:
    /// Adds the fields to a form. The end is only a time of day, so a length of more than one day stays until a person
    /// types a different time.
    TimeFields(app::Form& form, s64 starts_local_s, s64 length_s, bool hours_24)
        : clock_(local_clock(hours_24)),
          length_s_(length_s),
          old_from_(clock_.time(starts_local_s * 1000)),
          old_to_(clock_.time((starts_local_s + length_s) * 1000)),
          date_(&form.add_field<ui::DatePicker>("Date", ui::Date::from_days(civil::floor_div(starts_local_s, day_s)))),
          from_(&form.add_text("Start", old_from_)),
          to_(&form.add_text("End", old_to_)) {}

    /// The values of the fields.
    struct Values {
        s64 starts_local_s;  ///< The start, as local time.
        s64 length_s;        ///< The length on the clock.
    };

    /// Reads the fields. A text that is not a time gives nothing.
    [[nodiscard]] std::optional<Values> read() const {
        const auto start = clock_.parse(from_->text(), day());
        const auto end = start ? clock_.parse_after(to_->text(), *start + 1) : std::nullopt;
        if (!end) {
            return std::nullopt;
        }
        const bool same = from_->text() == old_from_ && to_->text() == old_to_;
        return Values{*start / 1000, same ? length_s_ : (*end - *start) / 1000};
    }

    /// Gives the date, in days since 1970.
    [[nodiscard]] s64 day() const { return date_->date().to_days(); }

    /// The text for the person when read() gives nothing.
    static constexpr const char* problem = "Type a time, for example 07:30.";

private:
    app::WallClock clock_;
    s64 length_s_;
    std::string old_from_;
    std::string old_to_;
    ui::DatePicker* date_;
    ui::TextField* from_;
    ui::TextField* to_;
};

/// The fields for a show.
class ShowFields {
public:
    /// Adds the fields to a form.
    ShowFields(app::Form& form, broadcast::Show show, const std::vector<broadcast::Clockwheel>& wheels)
        : show_(std::move(show)),
          title_(&form.add_text("Name", show_.title, "Breakfast")),
          host_(&form.add_text("Host", show_.host)),
          description_(&form.add_text("Text for guests", show_.description)) {
        std::vector<std::string> wheel_names{"That of the channel"};
        for (const broadcast::Clockwheel& wheel : wheels) {
            wheel_names.push_back(wheel.name);
            wheels_.push_back(wheel.id);
        }
        const auto wheel = static_cast<usize>(std::ranges::find(wheels_, show_.clockwheel) - wheels_.begin());
        wheel_ = &form.add_choice("Clockwheel", std::move(wheel_names), wheel < wheels_.size() ? wheel : 0);
        std::vector<std::string> color_names;
        for (const ColorChoice& c : colors) {
            color_names.emplace_back(c.name);
            colors_.push_back(c.color);
        }
        if (std::ranges::find(colors_, show_.color) == colors_.end()) {
            color_names.emplace_back("Special color");
            colors_.push_back(show_.color);
        }
        const auto color = static_cast<usize>(std::ranges::find(colors_, show_.color) - colors_.begin());
        color_ = &form.add_choice("Color", std::move(color_names), color);
    }

    /// Reads the fields. A show without a name gives nothing.
    [[nodiscard]] std::optional<broadcast::Show> read() const {
        broadcast::Show show = show_;
        show.title = title_->text();
        show.host = host_->text();
        show.description = description_->text();
        show.clockwheel = wheels_[wheel_->selected()];
        show.color = colors_[color_->selected()];
        return show.title.empty() ? std::nullopt : std::optional(show);
    }

    /// The text for the person when read() gives nothing.
    static constexpr const char* problem = "Type a name.";

private:
    broadcast::Show show_;
    std::vector<broadcast::ClockwheelId> wheels_{0};
    std::vector<u32> colors_;
    ui::TextField* title_;
    ui::TextField* host_;
    ui::TextField* description_;
    ui::Dropdown* wheel_{nullptr};
    ui::Dropdown* color_{nullptr};
};

/// The text of the check box for the priority.
constexpr const char* on_top_text = "On air when a different show has the same time";

}  // namespace

/// Puts the calendar on the left, and the details and the list on the right.
SchedulePage::SchedulePage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options)
    : StationPage(root, column, std::move(post), link, options) {
    steps_ = &top().emplace<DateSteps>("range");
    steps_->on_step([this](int by) {
        const auto [first, count] = days();
        if (by == 0) {
            day_.reset();
        } else if (range_ == ScheduleRange::month) {
            day_ = ui::Date::from_days(day_.value_or(clock().day(this->link().now()))).add_months(by).to_days();
        } else {
            day_ = day_.value_or(clock().day(this->link().now())) + s64{by} * count;
        }
        show_view();
        relayout();
    });
    top().emplace<ui::Spacer>();
    // The order of the options is the order of ScheduleRange.
    ranges_ = &top().emplace<ui::SegmentedControl>(std::vector<std::string>{"Day", "Week", "Month"}, 1);
    ranges_->set_accessible_name("Range");
    ranges_->on_change([this](int index) {
        range_ = static_cast<ScheduleRange>(index);
        show_view();
        relayout();
    });
    add_button(
        top(), "New show", [this] { new_show(day_.value_or(clock().day(this->link().now())), 12 * 60); },
        ui::ButtonKind::primary);

    auto& row = content().emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    row.set_flex(1);
    build_calendar(row);
    auto& side = row.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
    side.set_fixed_size({side_width, 0});
    build_details(side);
    build_checks(side);
    start();
}

/// The grid shows all 24 hours, because a station has no night. Only one of the two calendars is visible.
void SchedulePage::build_calendar(ui::Stack& row) {
    auto& body = add_panel(row, "Schedule", 1);
    grid_ = &body.emplace<ui::TimeGrid>(ui::Date{});
    grid_->set_accessible_name("Schedule");
    grid_->set_hours(0, 24);
    grid_->set_flex(1);
    grid_->on_event([this](usize event) { select(event_instance_[event]); });
    grid_->on_slot([this](ui::Date date, int minute) { new_show(date.to_days(), minute); });
    month_ = &body.emplace<ui::MonthCalendar>(ui::Date{});
    month_->set_accessible_name("Schedule");
    month_->set_flex(1);
    month_->on_event([this](usize event) { select(event_instance_[event]); });
    month_->on_move([this](ui::Date first) {
        const ui::Date moved = month_->selected();
        const ui::Date shown = moved.first_of_month() == first ? moved : first;
        day_ = shown.to_days();
        show_view();
        relayout();
    });
    month_->on_select([this](ui::Date date) {
        day_ = date.to_days();
        show_view();
    });
}

/// The buttons are visible only for a selected event.
void SchedulePage::build_details(ui::Stack& side) {
    auto& body = add_panel(side, "Show", 0);
    title_ = &body.emplace<ui::Label>("", ui::TextRole::heading);
    details_ = &body.emplace<ui::Label>("", ui::TextRole::caption);
    details_->set_wrap(true);
    event_buttons_ = &body.emplace<ui::Stack>(ui::Axis::vertical, 8.0F);
    auto& open = add_row(*event_buttons_);
    add_button(
        open, "Open the rundown",
        [this] {
            if (const ShowInstance* event = selected()) {
                link().show_day(clock().day(event->starts_ms));
                if (on_open_rundown_) {
                    on_open_rundown_();
                }
            }
        },
        ui::ButtonKind::primary);
    add_button(open, "Change the show", [this] {
        const ShowInstance* event = selected();
        const broadcast::Show* show = event != nullptr ? view().show(event->show) : nullptr;
        if (show != nullptr) {
            edit_show(*show);
        }
    });
    auto& times = add_row(*event_buttons_);
    add_button(times, "Change the time", [this] {
        const ShowInstance* event = selected();
        if (const ShowTime* time = event != nullptr ? time_of(event->show_time) : nullptr) {
            edit_time(*time);
        }
    });
    add_button(times, "Add a time", [this] {
        const ShowInstance* event = selected();
        if (const ShowTime* time = event != nullptr ? time_of(event->show_time) : nullptr) {
            ShowTime added = *time;
            added.id = 0;
            edit_time(added);
        }
    });
    auto& one = add_row(*event_buttons_);
    add_button(one, "Change only this one", [this] {
        if (const ShowInstance* event = selected()) {
            edit_event(ShowInstance(*event));
        }
    });
    add_button(one, "Cancel this one", [this] {
        if (const ShowInstance* event = selected()) {
            save(ShowChange{.id = event->change,
                            .show_time = event->show_time,
                            .original_local_s = event->original_local_s,
                            .kind = ShowChangeKind::cancelled,
                            .title = {},
                            .host = {}});
            selected_.reset();
        }
    });
    restore_ = &add_button(*event_buttons_, "Use the usual time and texts again", [this] {
        if (const ShowInstance* event = selected(); event != nullptr && event->change != 0) {
            remove(PlanPart::show_change, event->change);
        }
    });
}

/// A double click goes to the day.
void SchedulePage::build_checks(ui::Stack& side) {
    auto& body = add_panel(side, "To check", 1);
    check_table_ = &body.emplace<StateTable>(root_, "To check",
                                             std::vector{fixed_column("When", 112, true), free_column("What", 150)});
    check_table_->set_flex(1);
    check_table_->on_activate([this](usize row) { show_range(range_, clock().day(checks_[row].at_ms)); });
    check_table_->on_selection_change([this] {
        const auto row = check_table_->row();
        put_back_->set_enabled(row && *row < checks_.size() && checks_[*row].change != 0);
    });
    put_back_ = &add_button(add_row(body), "Put back the usual show", [this] {
        if (const auto row = check_table_->row()) {
            remove(PlanPart::show_change, checks_[*row].change);
        }
    });
    put_back_->set_enabled(false);
}

/// Keeps the selection when the event is still on the screen.
void SchedulePage::show_range(ScheduleRange range, s64 day) {
    range_ = range;
    day_ = day;
    ranges_->set_selected(static_cast<int>(range));
    show_view();
    relayout();
}

/// Keeps the name of the event and not its number, because the numbers change with the range.
void SchedulePage::select(std::optional<usize> index) {
    selected_.reset();
    if (index && *index < instances_.size()) {
        selected_ = {instances_[*index].show_time, instances_[*index].original_local_s};
    }
    show_details();
    relayout();
}

/// A week starts on Monday. A month starts on the Monday before its first day.
std::pair<s64, int> SchedulePage::days() const {
    const s64 day = day_.value_or(clock().day(link().now()));
    const ui::Date date = ui::Date::from_days(day);
    const ui::Date first = date.first_of_month();
    switch (range_) {
        case ScheduleRange::day: return {day, 1};
        case ScheduleRange::week: return {day - date.weekday(), 7};
        case ScheduleRange::month: break;
    }
    return {first.to_days() - first.weekday(), 42};
}

/// Finds the events from the plan. This needs no database.
void SchedulePage::show_view() {
    if (!view().has_channel()) {
        return;
    }
    const auto [first, count] = days();
    auto found = view().plan.instances(clock().day_start(first), clock().day_start(first + count));
    const std::string error = found ? std::string() : found.error().message;
    if (error != error_) {
        error_ = error;
        show_notice(ui::NoticeKind::warning, error.empty() ? "" : "The schedule cannot be shown", error);
    }
    instances_ = found ? std::move(found).value() : std::vector<ShowInstance>{};

    const s64 day = day_.value_or(clock().day(link().now()));
    const ui::Date date = ui::Date::from_days(day);
    const auto text = [](s64 d) { return ui::DatePicker::format(ui::Date::from_days(d)); };
    steps_->set_text(range_ == ScheduleRange::day ? text(day)
                     : range_ == ScheduleRange::week
                         ? text(first) + " to " + text(first + count - 1)
                         : std::string(ui::month_name(date.month)) + " " + std::to_string(date.year));
    const bool month = range_ == ScheduleRange::month;
    grid_->set_visible(!month);
    month_->set_visible(month);
    if (month) {
        month_->set_selected(date);
    } else {
        grid_->set_days(ui::Date::from_days(first), count);
    }
    show_events();
    show_checks();
    show_details();
}

/// Cuts each event at midnight, because the calendars have one column or one cell for each day.
void SchedulePage::show_events() {
    std::vector<ui::ScheduleEvent> events;
    event_instance_.clear();
    const auto [first, count] = days();
    for (usize i = 0; i < instances_.size(); ++i) {
        const ShowInstance& instance = instances_[i];
        const broadcast::Show* show = view().show(instance.show);
        const s64 from = clock().zone().to_local_s(civil::floor_div(instance.starts_ms, 1000)) / minute_s;
        // An event of the night when the clocks go back can end before its start on the clock.
        const s64 to = std::max(from + (instance.ends_ms > instance.starts_ms ? 1 : 0),
                                clock().zone().to_local_s(civil::floor_div(instance.ends_ms, 1000)) / minute_s);
        for (s64 day = from / day_minutes; day * day_minutes < to; ++day) {
            if (day < first || day >= first + count) {
                continue;
            }
            const s64 midnight = day * day_minutes;
            ui::ScheduleEvent event(instance.title, ui::Date::from_days(day),
                                    static_cast<int>(std::max<s64>(0, from - midnight)),
                                    static_cast<int>(std::min<s64>(day_minutes, to - midnight)));
            if (show != nullptr && show->color != 0) {
                event.color = ui::Color::hex(show->color);
            }
            events.push_back(std::move(event));
            event_instance_.push_back(i);
        }
    }
    if (range_ == ScheduleRange::month) {
        month_->set_events(std::move(events));
    } else {
        grid_->set_events(std::move(events));
    }
}

/// Marks all the parts of the selected event that the grid can mark: the first one.
void SchedulePage::show_details() {
    const ShowInstance* event = selected();
    int marked = -1;
    if (event != nullptr) {
        const auto index = static_cast<usize>(event - instances_.data());
        const auto part = std::ranges::find(event_instance_, index);
        marked = part == event_instance_.end() ? -1 : static_cast<int>(part - event_instance_.begin());
    }
    grid_->select_event(marked);
    event_buttons_->set_visible(event != nullptr);
    if (event == nullptr) {
        title_->set_text("No show is selected");
        details_->set_text("Select a show, or click an empty time to add one.");
        return;
    }
    title_->set_text(event->title);
    const app::WallClock& wall = clock().wall();
    std::string text =
        wall.date(event->starts_ms) + ", " + wall.time(event->starts_ms) + " to " + wall.time(event->ends_ms) + "\n";
    if (!event->host.empty()) {
        text += "Host: " + event->host + "\n";
    }
    if (const ShowTime* time = time_of(event->show_time)) {
        text += "Repeats: " + app::repeat_name(time->rule, civil::floor_div(time->starts_local_s, day_s)) + "\n";
    }
    const broadcast::Show* show = view().show(event->show);
    const broadcast::Clockwheel* wheel =
        view().clockwheel(show != nullptr && show->clockwheel != 0 ? show->clockwheel : view().plan.rules.clockwheel);
    text += "Clockwheel: " + (wheel != nullptr ? wheel->name : std::string("none"));
    if (event->change != 0) {
        text += "\nThis one is different from the usual show.";
    }
    details_->set_text(text);
    restore_->set_visible(event->change != 0);
}

/// Shows the overlaps of the range, and all the changes that cancel an event of the range or that have no event.
void SchedulePage::show_checks() {
    const auto [first, count] = days();
    const s64 from_ms = clock().day_start(first);
    const s64 to_ms = clock().day_start(first + count);
    checks_.clear();
    for (const auto& problem : broadcast::find_problems(instances_, from_ms, to_ms)) {
        // The automation fills a gap.
        if (problem.kind == broadcast::ProblemKind::overlap) {
            const std::string text =
                title_of_time(problem.first) + ", " + title_of_time(problem.second) + ": same time";
            checks_.push_back({problem.from_ms, {"", {text, ui::ColorToken::meter_mid}}, 0});
        }
    }
    for (const ShowChange& change : view().plan.changes) {
        const s64 at_ms = clock().zone().to_utc_s(change.original_local_s) * 1000;
        if (change.kind == ShowChangeKind::cancelled && at_ms >= from_ms && at_ms < to_ms) {
            checks_.push_back({at_ms, {"", title_of_time(change.show_time) + ": cancelled"}, change.id});
        }
    }
    if (const auto lost = view().plan.lost_changes()) {
        for (const ShowChange& change : lost.value()) {
            const s64 at_ms = clock().zone().to_utc_s(change.original_local_s) * 1000;
            const auto same = std::ranges::find(checks_, change.id, &Check::change);
            const StateCell text(title_of_time(change.show_time) + ": lost change", ui::ColorToken::meter_mid);
            if (same != checks_.end()) {
                same->row[1] = text;
            } else {
                checks_.push_back({at_ms, {"", text}, change.id});
            }
        }
    }
    std::ranges::stable_sort(checks_, {}, &Check::at_ms);
    std::vector<StateRow> rows;
    for (Check& check : checks_) {
        check.row[0] = local_text(clock().zone().to_local_s(civil::floor_div(check.at_ms, 1000)));
        rows.push_back(check.row);
    }
    check_table_->show(std::move(rows));
}

/// Moves the line in the grid, and the mark of the present day in the month.
void SchedulePage::show_time(s64 now_ms) {
    const s64 local_s = clock().zone().to_local_s(civil::floor_div(now_ms, 1000));
    const auto [day, seconds] = civil::split_seconds(local_s);
    grid_->set_now(ui::Date::from_days(day), static_cast<int>(seconds / minute_s));
    month_->set_today(ui::Date::from_days(day));
}

/// Looks for the show time and the original start.
const ShowInstance* SchedulePage::selected() const {
    const auto found = std::ranges::find_if(instances_, [this](const ShowInstance& i) {
        return selected_ && i.show_time == selected_->first && i.original_local_s == selected_->second;
    });
    return found == instances_.end() ? nullptr : &*found;
}

/// Looks in the plan.
const ShowTime* SchedulePage::time_of(broadcast::ShowTimeId id) const {
    const auto found = std::ranges::find(view().plan.times, id, &ShowTime::id);
    return found == view().plan.times.end() ? nullptr : &*found;
}

/// Uses the show of the show time.
std::string SchedulePage::title_of_time(broadcast::ShowTimeId id) const {
    const ShowTime* time = time_of(id);
    const broadcast::Show* show = time != nullptr ? view().show(time->show) : nullptr;
    return show != nullptr ? show->title : "A show";
}

/// Has a short month name and no weekday, because the list is narrow.
std::string SchedulePage::local_text(s64 local_s) const {
    const ui::Date date = ui::Date::from_days(civil::floor_div(local_s, day_s));
    return std::to_string(date.day) + " " + std::string(ui::month_name(date.month)).substr(0, 3) + " " +
           local_clock(options().hours_24).time(local_s * 1000);
}

/// Saves the show and its first time in one change.
void SchedulePage::new_show(s64 day, int minute) {
    auto dialog = std::make_unique<app::FormDialog>("New show");
    app::Form& form = dialog->form();
    const ShowFields fields(form, {.channel = view().plan.channel.id, .title = {}, .host = {}, .description = {}},
                            view().plan.clockwheels);
    const s64 start = day * day_s + minute * minute_s;
    const TimeFields time(form, start, 3600, options().hours_24);
    const app::RepeatField repeat(form, all_repeats(), "", day);
    dialog->on_save([this, fields, time, repeat]() -> std::string {
        const auto show = fields.read();
        const auto times = time.read();
        if (!show || !times) {
            return show ? TimeFields::problem : ShowFields::problem;
        }
        ShowTime first{
            .starts_local_s = times->starts_local_s, .length_s = times->length_s, .rule = repeat.rule(time.day())};
        edit([show = *show, first](Station& station, StationSelection&) mutable -> Result<void> {
            const auto id = station.plans->save(show);
            if (!id) {
                return id.error();
            }
            first.show = id.value();
            const auto saved = station.plans->save(first);
            return saved ? Result<void>{} : Result<void>{saved.error()};
        });
        return {};
    });
    open_dialog(std::move(dialog));
}

/// Remove also removes all the times, and the button says so with a note.
void SchedulePage::edit_show(broadcast::Show show) {
    auto dialog = std::make_unique<app::FormDialog>("Change the show");
    const s64 id = show.id;
    const ShowFields fields(dialog->form(), std::move(show), view().plan.clockwheels);
    dialog->form().add_note("Remove takes the show out of the schedule with all its times. The log of the past stays.");
    dialog->on_save([this, fields]() -> std::string {
        const auto changed = fields.read();
        if (!changed) {
            return ShowFields::problem;
        }
        save(*changed);
        return {};
    });
    dialog->on_remove([this, id] { remove(PlanPart::show, id); });
    open_dialog(std::move(dialog));
}

/// The rule can need the date, for example the second Tuesday.
void SchedulePage::edit_time(ShowTime time) {
    auto dialog = std::make_unique<app::FormDialog>(time.id == 0 ? "New time" : "Change the time");
    app::Form& form = dialog->form();
    form.add_note(title_of_time(time.id != 0 ? time.id : (selected() != nullptr ? selected()->show_time : 0)));
    const TimeFields fields(form, time.starts_local_s, time.length_s, options().hours_24);
    const app::RepeatField repeat(form, all_repeats(), time.rule, fields.day());
    auto& on_top = form.add_check(on_top_text, time.priority > 0);
    dialog->on_save([this, time, fields, repeat, &on_top]() mutable -> std::string {
        const auto values = fields.read();
        if (!values) {
            return TimeFields::problem;
        }
        time.starts_local_s = values->starts_local_s;
        time.length_s = values->length_s;
        time.rule = repeat.rule(fields.day());
        time.priority = on_top.checked() ? std::max(1, time.priority) : std::min(0, time.priority);
        save(time);
        return {};
    });
    if (time.id != 0) {
        dialog->on_remove([this, id = time.id] { remove(PlanPart::show_time, id); });
    }
    open_dialog(std::move(dialog));
}

/// Empty texts keep the texts of the show.
void SchedulePage::edit_event(const ShowInstance& event) {
    auto dialog = std::make_unique<app::FormDialog>("Change only this one");
    app::Form& form = dialog->form();
    const broadcast::Show* show = view().show(event.show);
    const std::string usual_title = show != nullptr ? show->title : "";
    const std::string usual_host = show != nullptr ? show->host : "";
    auto& title = form.add_text("Name", event.title == usual_title ? "" : event.title, usual_title);
    auto& host = form.add_text("Host", event.host == usual_host ? "" : event.host, usual_host);
    const s64 start = clock().zone().to_local_s(civil::floor_div(event.starts_ms, 1000));
    const s64 end = clock().zone().to_local_s(civil::floor_div(event.ends_ms, 1000));
    const TimeFields fields(form, start, std::max(minute_s, end - start), options().hours_24);
    dialog->on_save([this, event, fields, &title, &host]() -> std::string {
        const auto values = fields.read();
        if (!values) {
            return TimeFields::problem;
        }
        save(ShowChange{.id = event.change,
                        .show_time = event.show_time,
                        .original_local_s = event.original_local_s,
                        .kind = ShowChangeKind::changed,
                        .starts_local_s = values->starts_local_s,
                        .length_s = values->length_s,
                        .title = title.text(),
                        .host = host.text()});
        return {};
    });
    open_dialog(std::move(dialog));
}

}  // namespace dc::broadcast_ui
