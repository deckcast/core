// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/day_log_page.hpp>

#include <deckcast/broadcast_ui/station_text.hpp>

#include <cstdlib>

namespace dc::broadcast_ui {

using broadcast::AsRunEntry;
using broadcast::AsRunState;
using ui::ColorToken;

namespace {

/// The width of the column with the summary.
constexpr f32 side_width = 320;

/// Gives the text for the last column: what a person must know about an entry.
std::string note_of(const AsRunEntry& entry) {
    std::string note = entry.state == AsRunState::played ? std::string() : capitalized(name_of(entry.state));
    const auto add = [&note](const std::string& text) { note += (note.empty() ? "" : ", ") + text; };
    if (entry.planned_ms == 0) {
        add(note.empty() ? "Not in the rundown" : "not in the rundown");
    }
    if (!entry.person.empty()) {
        add(note.empty() ? "By " + entry.person : "by " + entry.person);
    }
    return note;
}

/// Gives "27 of 28".
std::string part_text(usize part, usize all) {
    return std::to_string(part) + " of " + std::to_string(all);
}

/// Gives a warning color when a number is not as it should be.
std::optional<ColorToken> warn_if(bool wrong) {
    return wrong ? std::optional(ColorToken::meter_mid) : std::nullopt;
}

}  // namespace

/// Puts the summary on the right.
DayLogPage::DayLogPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options)
    : DayPage(root, column, std::move(post), link, options) {
    top().emplace<ui::Spacer>();
    filter_ = &top().emplace<ui::SegmentedControl>(std::vector<std::string>{"All items", "Only differences"});
    filter_->set_accessible_name("Filter");
    filter_->on_change([this](int index) { show_only_differences(index == 1); });

    auto& row = content().emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    row.set_flex(1);
    auto& log = add_panel(row, "As-run log", 1);
    table_ = &log.emplace<StateTable>(
        root, "As-run log",
        std::vector{fixed_column("Planned", 108, true), fixed_column("On air", 108, true),
                    fixed_column("Difference", 86, true), free_column("Item", 180), fixed_column("Kind", 96),
                    fixed_column("Aired", 96, true), fixed_column("Notes", 196)});
    table_->set_flex(1);
    note_ = &log.emplace<ui::Label>("", ui::TextRole::caption);

    auto& side = row.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
    side.set_fixed_size({side_width, 0});
    numbers_ = &add_panel(side, "Summary", 0)
                    .emplace<StateTable>(root, "Summary",
                                         std::vector{free_column("What", 150), fixed_column("Number", 96, true)});
    numbers_->set_fixed_size({0, 214});
    auto& scroll = add_panel(side, "Largest difference in each hour", 1).emplace<ui::ScrollView>();
    scroll.set_flex(1);
    drift_ = &scroll.set_content(std::make_unique<DriftChart>());
    start();
}

/// The filter stays when the day changes.
void DayLogPage::show_only_differences(bool only) {
    only_differences_ = only;
    filter_->set_selected(only ? 1 : 0);
    show_rows();
    relayout();
}

/// Makes the summary again, which needs less time than the picture of the page.
void DayLogPage::show_view() {
    DayPage::show_view();
    summary_ = broadcast::summarize(view().as_run, view().rundown, clock().zone());
    show_rows();
    const auto& s = summary_;
    numbers_->show(
        {{"Items on air", std::to_string(s.aired)},
         {"Not in the rundown", std::to_string(s.not_planned)},
         {"Skipped or failed", {std::to_string(s.not_aired), warn_if(s.not_aired > 0)}},
         {"Adverts aired", {part_text(s.adverts_aired, s.adverts), warn_if(s.adverts_aired < s.adverts)}},
         {"Hard starts on time",
          {part_text(s.hard_starts_on_time, s.hard_starts), warn_if(s.hard_starts_on_time < s.hard_starts)}}});
    std::vector<DriftBar> bars;
    for (const broadcast::HourDrift& hour : s.hours) {
        bars.push_back({clock().wall().time(hour.hour_ms), hour.drift_ms, clock().difference(hour.drift_ms),
                        std::llabs(hour.drift_ms) <= broadcast::on_time_ms});
    }
    drift_->show(std::move(bars));
}

/// Shows an entry with a problem in the color of its state.
void DayLogPage::show_rows() {
    std::vector<StateRow> rows;
    for (const AsRunEntry& entry : view().as_run) {
        if (only_differences_ && !broadcast::differs(entry)) {
            continue;
        }
        const auto difference = broadcast::difference_ms(entry);
        const bool aired = entry.state == AsRunState::played || entry.state == AsRunState::cut;
        const bool late = difference && std::llabs(*difference) > broadcast::on_time_ms;
        const std::optional<ColorToken> state =
            entry.state == AsRunState::failed    ? std::optional(ColorToken::meter_high)
            : entry.state == AsRunState::skipped ? std::optional(ColorToken::meter_mid)
                                                 : std::nullopt;
        rows.push_back({{entry.planned_ms != 0 ? clock().start(entry.planned_ms) : "-", ColorToken::text_muted},
                        {aired ? clock().start(entry.starts_ms) : "-"},
                        {difference ? clock().difference(*difference) : "-",
                         late ? ColorToken::meter_mid : ColorToken::text_muted},
                        {title_of(entry), state},
                        {kind_name(entry.kind), ColorToken::text_muted},
                        {aired ? clock().length(entry.ends_ms - entry.starts_ms) : "-"},
                        {note_of(entry), state ? state : std::optional(ColorToken::text_muted)}});
    }
    const bool empty = rows.empty();
    table_->show(std::move(rows));
    note_->set_text(view().as_run.empty() ? "Nothing played on this day." : "No differences on this day.");
    note_->set_visible(empty);
}

}  // namespace dc::broadcast_ui
