// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_page.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::venue_ui {

namespace {

using venue::BlockKind;
using venue::MomentKind;
using venue::NightId;
using venue::NightStore;

constexpr s64 minute_ms = 60'000;
constexpr s64 hour_ms = 60 * minute_ms;

/// The time that one click moves the rest of the night.
constexpr s64 move_ms = 5 * minute_ms;

/// The repeat rules that a person can select. The second part of the third rule is the number of the weekday in the
/// month.
constexpr std::array repeat_names{"Each week", "Every second week", "Each month, on the same weekday"};

/// Gives the names of all the values of an enumeration, from 0 to the last one.
template <class Enum>
std::vector<std::string> names_up_to(Enum last) {
    std::vector<std::string> names;
    for (int i = 0; i <= static_cast<int>(last); ++i) {
        names.emplace_back(name_of(static_cast<Enum>(i)));
    }
    return names;
}

/// The programs that a person can select for a block or a moment.
class AppChoice {
public:
    /// Adds the field to a form. A program that the kit does not know stays in the list.
    AppChoice(app::Form& form, std::string app) : apps_{"", "vox", "floor"} {
        if (std::ranges::find(apps_, app) == apps_.end()) {
            apps_.push_back(app);
        }
        std::vector<std::string> names;
        for (const std::string& a : apps_) {
            names.push_back(program_name(a));
        }
        const auto selected = static_cast<usize>(std::ranges::find(apps_, app) - apps_.begin());
        field_ = &form.add_choice("Program", std::move(names), selected);
    }

    /// Gives the selected program.
    [[nodiscard]] const std::string& value() const { return apps_[field_->selected()]; }

private:
    std::vector<std::string> apps_;
    ui::Dropdown* field_;
};

/// Gives the repeat rule of a choice, for a night that starts on a date.
std::string repeat_rule(usize choice, s64 day) {
    if (choice == 0) {
        return "FREQ=WEEKLY";
    }
    if (choice == 1) {
        return "FREQ=WEEKLY;INTERVAL=2";
    }
    // The fifth weekday is not in each month, so use the last one.
    static constexpr std::array days{"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
    const ui::Date date = ui::Date::from_days(day);
    const int number = (date.day - 1) / 7 + 1;
    return "FREQ=MONTHLY;BYDAY=" + std::string(number > 4 ? "-1" : std::to_string(number)) +
           days[static_cast<usize>(date.weekday())];
}

/// Gives an edit that does one change and keeps the night on the screen.
template <class Function>
NightLink::Edit keep_night(Function change) {
    return [change = std::move(change)](NightStore& store, NightId night) mutable -> Result<NightId> {
        auto done = change(store, night);
        return done ? Result<NightId>{night} : Result<NightId>{done.error()};
    };
}

/// Adds or changes a row. The two functions of the store have different results.
template <class Row, class Id>
NightLink::Edit save_row(Row row, Result<Id> (NightStore::*add)(const Row&),
                         Result<void> (NightStore::*update)(const Row&)) {
    return keep_night([row = std::move(row), add, update](NightStore& store, NightId night) mutable -> Result<void> {
        row.night = night;
        if (row.id != 0) {
            return (store.*update)(row);
        }
        auto added = (store.*add)(row);
        return added ? Result<void>{} : Result<void>{added.error()};
    });
}

constexpr const char* bad_time = "Type a time, for example 22:30.";

}  // namespace

/// Looks for the first later block of a different program.
HandoverStatus handover_status(const venue::NightPlan& plan, s64 now_ms, std::string_view app) {
    using Action = HandoverStatus::Action;
    HandoverStatus status;
    const auto block_of = [&](venue::BlockId id) {
        const auto found = std::ranges::find(plan.blocks, id, &venue::NightBlock::id);
        return found == plan.blocks.end() ? nullptr : &*found;
    };
    if (const venue::Handover* open = plan.open_handover()) {
        const venue::NightBlock* from = block_of(open->from);
        const venue::NightBlock* to = block_of(open->to);
        const std::string next = to == nullptr ? "The next program" : program_name(to->app);
        status = {Action::take_over, open->from, open->to, open->id, {}, "Start " + next + " now"};
        status.text = open->state == venue::HandoverState::released
                          ? next + " can start."
                          : (from == nullptr ? std::string("The program") : program_name(from->app)) +
                                " ends its song and fades. Then " + next + " starts.";
        return status;
    }
    const venue::NightBlock* current = plan.current_block(now_ms);
    if (current == nullptr) {
        status.text = "No block has the room now.";
        return status;
    }
    const venue::NightBlock* next = nullptr;
    for (const venue::NightBlock& b : plan.blocks) {
        const bool later =
            b.starts_ms > current->starts_ms || (b.starts_ms == current->starts_ms && b.id > current->id);
        if (later && !b.app.empty() && b.app != current->app) {
            next = &b;
            break;
        }
    }
    if (next == nullptr) {
        status.text = program_name(current->app) + " keeps the room until the end of the night.";
        return status;
    }
    const bool own = current->app.empty() || current->app == app;
    if (!own && next->app != app) {
        status.text = "This program has no block after " + title_of(*current) + ".";
        return status;
    }
    status.action = own ? Action::hand_over : Action::take_over;
    status.from = current->id;
    status.to = next->id;
    status.button =
        own ? "Hand over to " + program_name(next->app) : "Take the room from " + program_name(current->app);
    status.text = title_of(*next) + " in " + program_name(next->app) +
                  (next->starts_ms > now_ms ? " starts in " + duration_text(next->starts_ms - now_ms) + "."
                                            : " waits for " + title_of(*current) + ".");
    return status;
}

/// Requests the handover, and takes the room in the same transaction when that is the action.
NightLink::Edit handover_edit(const HandoverStatus& status, venue::HandoverStart start, std::string first_item,
                              s64 now_ms) {
    const bool take = status.action == HandoverStatus::Action::take_over;
    venue::Handover handover;
    handover.from = status.from;
    handover.to = status.to;
    handover.start = take ? venue::HandoverStart::now : start;
    handover.first_item = std::move(first_item);
    return keep_night(
        [handover, take, open = status.open, now_ms](NightStore& store, NightId night) mutable -> Result<void> {
            auto batch = db::Batch::begin(store.connection());
            if (!batch) {
                return batch.error();
            }
            if (open == 0) {
                handover.night = night;
                auto id = store.request_handover(handover, now_ms);
                if (!id) {
                    return id.error();
                }
                open = id.value();
            }
            if (take) {
                auto done = store.handover_event(night, open, venue::HandoverEvent::take_over, now_ms);
                if (!done) {
                    return done.error();
                }
            }
            return batch.value().commit();
        });
}

/// Builds the three panels. The link calls the page on the UI thread only.
NightPage::NightPage(ui::Root& root, ui::Stack& column, app::Post post, std::unique_ptr<venue::NightStore> store,
                     Options options)
    : Page(root, post), options_(std::move(options)), link_(std::move(store), std::move(post), options_.now) {
    column.set_gap(12);
    add_notices(column);
    build_head(column);
    auto& row = column.emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    row.set_flex(1);
    build_moments(row);
    build_handover(row);
    show_view({});

    link_.on_view([this](const NightView& view) { show_view(view); });
    link_.on_error(
        [this](const Error& error) { show_notice(ui::NoticeKind::error, "The change was not saved", error.message); });
    link_.on_connection([this](const std::string& problem) {
        show_notice(ui::NoticeKind::warning, problem.empty() ? "" : "No connection to the database", problem);
    });
}

/// Puts the buttons of the night below the time line.
void NightPage::build_head(ui::Stack& column) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    auto& top = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F).set_align(ui::Align::center);
    nights_ = &top.emplace<ui::Dropdown>(std::vector<std::string>{"No night"});
    nights_->set_accessible_name("Night");
    nights_->set_fixed_size({320, 0});
    nights_->on_change([this](usize index) {
        if (index < view_.choices.size()) {
            link_.show(view_.choices[index]);
        }
    });
    const auto night_button = [&](ui::Stack& row, const char* text, std::function<void()> action) {
        night_buttons_.push_back(&row.emplace<ui::Button>(text));
        night_buttons_.back()->on_click(std::move(action));
    };
    top.emplace<ui::Button>("New night").on_click([this] {
        const s64 start = options_.clock.next_hour(options_.now());
        edit_night({0, "", view_.plan.night.venue, start, start + 6 * hour_ms});
    });
    night_button(top, "Change the night", [this] { edit_night(view_.plan.night); });
    top.emplace<ui::Spacer>();
    night_button(top, "Add a block", [this] { edit_block(new_block()); });

    timeline_ = &body->emplace<NightTimeline>(options_.clock);
    timeline_->on_open([this](const venue::NightBlock& block) { edit_block(block); });

    auto& bottom = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F).set_align(ui::Align::center);
    status_ = &bottom.emplace<ui::Label>("", ui::TextRole::caption);
    status_->set_flex(1);
    night_button(bottom, "Move the rest by 5 min", [this] {
        link_.edit(keep_night(
            [now = options_.now()](NightStore& store, NightId night) { return store.move_rest(night, now, move_ms); }));
    });
    night_button(bottom, "Repeat this night", [this] { edit_repeat(); });
    column.emplace<ui::Panel>("Night").set_body(std::move(body));
}

/// Opens a moment with Enter or a double click.
void NightPage::build_moments(ui::Stack& row) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    moment_rows_ = std::make_shared<ui::StringTableModel>();
    // The order of the rows is the order of the plan, so the columns do not sort.
    std::vector<ui::Column> columns{{"Time", 84, 0, ui::TextAlign::left, true, false},
                                    {"What happens", 150, 1, ui::TextAlign::left, false, false},
                                    {"Where", 116, 0, ui::TextAlign::left, false, false},
                                    {"State", 76, 0, ui::TextAlign::left, false, false}};
    moments_ = &body->emplace<ui::Table>(std::move(columns), moment_rows_, ui::SelectionMode::single);
    moments_->set_accessible_name("Fixed moments");
    moments_->set_flex(1);
    moments_->on_activate([this](usize index) {
        if (index < view_.plan.moments.size()) {
            edit_moment(view_.plan.moments[index]);
        }
    });
    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    night_buttons_.push_back(&buttons.emplace<ui::Button>("Add a moment"));
    night_buttons_.back()->on_click([this] {
        venue::NightMoment moment;
        moment.kind = MomentKind::message;
        moment.at_ms = options_.clock.next_hour(std::max(options_.now(), view_.plan.night.starts_ms));
        edit_moment(moment);
    });
    auto& panel = row.emplace<ui::Panel>("Fixed moments");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// Shows the fields only while they have an effect.
void NightPage::build_handover(ui::Stack& row) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    handover_text_ = &body->emplace<ui::Label>("");
    handover_text_->set_wrap(true);
    auto& form = body->emplace<app::Form>();
    // The order of the options is the order of the enumeration HandoverStart.
    handover_start_ =
        &form.add_choice("Start", {"After the current song", "At the planned time", "Now, with a fade"}, 0);
    first_item_ = &form.add_text("First song", "", "The other program shows it");
    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    handover_button_ = &buttons.emplace<ui::Button>("", ui::ButtonKind::primary);
    handover_button_->on_click([this] { do_handover(); });
    cancel_button_ = &buttons.emplace<ui::Button>("Cancel the handover");
    cancel_button_->on_click([this] {
        const venue::Handover* open = view_.plan.open_handover();
        if (open == nullptr) {
            return;
        }
        link_.edit(keep_night([id = open->id, now = options_.now()](NightStore& store, NightId night) -> Result<void> {
            auto done = store.handover_event(night, id, venue::HandoverEvent::cancel, now);
            return done ? Result<void>{} : Result<void>{done.error()};
        }));
    });
    auto& panel = row.emplace<ui::Panel>("Handover");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// Polls first, because the answer comes later.
void NightPage::tick() {
    link_.poll();
    show_time();
}

/// Fills all the parts. A new problem of the plan shows one time, so that it does not hide a different notice again.
void NightPage::show_view(const NightView& view) {
    view_ = view;
    const venue::NightPlan& plan = view_.plan;
    const bool has_night = plan.night.id != 0;

    std::vector<std::string> names;
    usize selected = view_.choices.size();
    for (usize i = 0; i < view_.choices.size(); ++i) {
        const NightChoice& c = view_.choices[i];
        names.push_back(options_.clock.date(c.starts_ms) + "  " + c.title);
        if (has_night && c.night == plan.night.id) {
            selected = i;
        }
    }
    if (selected == names.size()) {
        // A night that is over is not in the choices.
        names.push_back(has_night ? options_.clock.date(plan.night.starts_ms) + "  " + plan.night.title : "No night");
    }
    nights_->set_options(std::move(names));
    nights_->set_selected(selected);
    nights_->set_enabled(!view_.choices.empty());
    for (ui::Button* button : night_buttons_) {
        button->set_enabled(has_night);
    }

    timeline_->set_plan(plan);
    std::vector<std::vector<std::string>> rows;
    for (const venue::NightMoment& m : plan.moments) {
        rows.push_back({options_.clock.time(m.at_ms), m.title.empty() ? name_of(m.kind) : m.title, program_name(m.app),
                        name_of(m.state)});
    }
    moment_rows_->set_rows(std::move(rows));
    moments_->rows_changed(root_.context());

    const std::string problem = has_night ? problem_text(plan, options_.clock) : std::string();
    if (problem != problem_) {
        problem_ = problem;
        show_notice(ui::NoticeKind::warning, problem.empty() ? "" : "Check the plan", problem);
    }
    show_time();
    relayout();
}

/// Asks for a new layout only when a text changed, because this occurs each second.
void NightPage::show_time() {
    const s64 now = options_.now();
    timeline_->set_now(now);
    root_.context().invalidate();

    const bool has_night = view_.plan.night.id != 0;
    const std::string status =
        has_night ? status_text(view_.plan, now, options_.clock) : "Select New night to plan a night.";
    HandoverStatus handover;
    handover.text = "No night is open.";
    if (has_night) {
        handover = handover_status(view_.plan, now, options_.app);
    }
    const bool request = handover.action == HandoverStatus::Action::hand_over;
    if (status == status_->text() && handover.text == handover_text_->text() &&
        handover.button == handover_button_->text() && cancel_button_->visible() == (handover.open != 0)) {
        return;
    }
    status_->set_text(status);
    handover_text_->set_text(handover.text);
    handover_start_->set_enabled(request);
    first_item_->set_enabled(request);
    handover_button_->set_text(handover.button);
    handover_button_->set_visible(!handover.button.empty());
    cancel_button_->set_visible(handover.open != 0);
    relayout();
}

/// Reads the state again, because the time moved since the last tick.
void NightPage::do_handover() {
    const s64 now = options_.now();
    const HandoverStatus status = handover_status(view_.plan, now, options_.app);
    if (status.action != HandoverStatus::Action::none) {
        link_.edit(handover_edit(status, static_cast<venue::HandoverStart>(handover_start_->selected()),
                                 first_item_->text(), now));
    }
}

/// Shows the dialog above the window.
void NightPage::open(std::unique_ptr<app::FormDialog> dialog) {
    ui::Dialog::show(root_.context(), std::move(dialog));
    relayout();
}

/// Uses the program that did not play the last block.
venue::NightBlock NightPage::new_block() const {
    venue::NightBlock block;
    block.starts_ms = view_.plan.night.starts_ms;
    for (const venue::NightBlock& b : view_.plan.blocks) {
        block.starts_ms = std::max(block.starts_ms, b.ends_ms);
    }
    block.ends_ms = block.starts_ms < view_.plan.night.ends_ms ? view_.plan.night.ends_ms : block.starts_ms + hour_ms;
    block.app = options_.app;
    block.kind = options_.app == "floor" ? BlockKind::dj_set : BlockKind::karaoke;
    return block;
}

/// Reads the date and two times. The end can be on the next date.
void NightPage::edit_night(venue::Night night) {
    auto dialog = std::make_unique<app::FormDialog>(night.id == 0 ? "New night" : "Change the night");
    app::Form& form = dialog->form();
    auto& title = form.add_text("Name", night.title, "Friday Night Karaoke");
    auto& place = form.add_text("Venue", night.venue);
    auto& date = form.add_field<ui::DatePicker>("Date", ui::Date::from_days(options_.clock.day(night.starts_ms)));
    auto& from = form.add_text("Doors open", options_.clock.time(night.starts_ms));
    auto& to = form.add_text("Close", options_.clock.time(night.ends_ms));
    dialog->on_save([=, this, &title, &place, &date, &from, &to]() mutable -> std::string {
        const auto start = options_.clock.parse(from.text(), date.date().to_days());
        const auto end = start ? options_.clock.parse_after(to.text(), *start + 1) : std::nullopt;
        if (title.text().empty()) {
            return "Type a name.";
        }
        if (!end) {
            return bad_time;
        }
        night.title = title.text();
        night.venue = place.text();
        night.starts_ms = *start;
        night.ends_ms = *end;
        link_.edit([night](NightStore& store, NightId) -> Result<NightId> {
            if (night.id == 0) {
                return store.add_night(night);
            }
            auto done = store.update_night(night);
            return done ? Result<NightId>{night.id} : Result<NightId>{done.error()};
        });
        return {};
    });
    open(std::move(dialog));
}

/// Finds the two times from the start of the night, so that a block after midnight needs no date.
void NightPage::edit_block(venue::NightBlock block) {
    auto dialog = std::make_unique<app::FormDialog>(block.id == 0 ? "New block" : "Change the block");
    app::Form& form = dialog->form();
    auto& kind = form.add_choice("Kind", names_up_to(BlockKind::pause), static_cast<usize>(block.kind));
    const AppChoice app(form, block.app);
    auto& title = form.add_text("Name", block.title, "The name of the kind");
    auto& person = form.add_text("Host or DJ", block.person);
    auto& from = form.add_text("Start", options_.clock.time(block.starts_ms));
    auto& to = form.add_text("End", options_.clock.time(block.ends_ms));
    dialog->on_save([=, this, &kind, &title, &person, &from, &to]() mutable -> std::string {
        const auto start = options_.clock.parse_after(from.text(), view_.plan.night.starts_ms);
        const auto end = start ? options_.clock.parse_after(to.text(), *start + 1) : std::nullopt;
        if (!end) {
            return bad_time;
        }
        block.kind = static_cast<BlockKind>(kind.selected());
        block.app = app.value();
        block.title = title.text();
        block.person = person.text();
        block.starts_ms = *start;
        block.ends_ms = *end;
        link_.edit(save_row(block, &NightStore::add_block, &NightStore::update_block));
        return {};
    });
    if (block.id != 0) {
        app::FormDialog* shown = dialog.get();
        dialog->add_left_button("Remove", [this, shown, id = block.id] {
            link_.edit(keep_night([id](NightStore& store, NightId night) { return store.remove_block(night, id); }));
            shown->close();
        });
    }
    open(std::move(dialog));
}

/// Works as edit_block, with one time.
void NightPage::edit_moment(venue::NightMoment moment) {
    auto dialog = std::make_unique<app::FormDialog>(moment.id == 0 ? "New moment" : "Change the moment");
    app::Form& form = dialog->form();
    auto& kind =
        form.add_choice("What happens", names_up_to(MomentKind::house_lights), static_cast<usize>(moment.kind));
    auto& title = form.add_text("Text", moment.title, "The text of a message or a note");
    const AppChoice app(form, moment.app);
    auto& at = form.add_text("Time", options_.clock.time(moment.at_ms));
    dialog->on_save([=, this, &kind, &title, &at]() mutable -> std::string {
        const auto time = options_.clock.parse_after(at.text(), view_.plan.night.starts_ms);
        if (!time) {
            return bad_time;
        }
        moment.kind = static_cast<MomentKind>(kind.selected());
        if (moment.kind == MomentKind::message && title.text().empty()) {
            return "Type the message.";
        }
        // A new time makes a moment that is done wait again.
        moment.state = moment.at_ms == *time ? moment.state : venue::MomentState::waiting;
        moment.title = title.text();
        moment.app = app.value();
        moment.at_ms = *time;
        link_.edit(save_row(moment, &NightStore::add_moment, &NightStore::update_moment));
        return {};
    });
    if (moment.id != 0) {
        app::FormDialog* shown = dialog.get();
        dialog->add_left_button("Remove", [this, shown, id = moment.id] {
            link_.edit(keep_night([id](NightStore& store, NightId night) { return store.remove_moment(night, id); }));
            shown->close();
        });
    }
    open(std::move(dialog));
}

/// Makes a series from the night on the screen.
void NightPage::edit_repeat() {
    auto dialog = std::make_unique<app::FormDialog>("Repeat this night", 520.0F, "Repeat");
    app::Form& form = dialog->form();
    auto& rule = form.add_choice("Repeat", {repeat_names.begin(), repeat_names.end()}, 0);
    form.add_note("The new nights copy the blocks and the moments of this night. You can change each night.")
        .set_wrap(true);
    dialog->on_save([this, &rule]() -> std::string {
        link_.edit(keep_night([zone = options_.clock.zone().name(),
                               text = repeat_rule(rule.selected(), options_.clock.day(view_.plan.night.starts_ms))](
                                  NightStore& store, NightId night) -> Result<void> {
            auto added = store.add_series(night, zone, text);
            return added ? Result<void>{} : Result<void>{added.error()};
        }));
        return {};
    });
    open(std::move(dialog));
}

}  // namespace dc::venue_ui
