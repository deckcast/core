// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/filler_page.hpp>

#include "setting_fields.hpp"

#include <deckcast/venue_ui/night_text.hpp>

#include <memory>
#include <utility>

namespace dc::venue_ui {

/// A value outside the range gives the default.
void FillerOptions::bind(SettingsMap& map) {
    map.bind("filler.on", on)
        .bind("filler.lower_db", lower_db, {0, 60})
        .bind("filler.come_back_ms", come_back_ms, {0, 60'000});
    times.bind(map, "filler");
    limits.bind(map, "filler");
}

/// Tells the first reason for the silence that a person can change.
std::string filler_text(const FillerView& view, const FillerOptions& options) {
    if (view.song) {
        return view.state.nobody ? "Filler plays full songs, because no singer waits."
                                 : "Filler plays between singers.";
    }
    if (!options.on) {
        return "Filler is off.";
    }
    if (view.pool_songs == 0) {
        return "The list has no songs. Select a different list.";
    }
    if (view.state.play) {
        return "Filler starts now.";
    }
    if (view.state.nobody && !options.times.when_nobody_waits) {
        return "No singer waits. Filler does not play then.";
    }
    return "No filler now. It starts after the singer.";
}

/// Builds the page from the settings.
FillerPage::FillerPage(ui::Root& root, ui::Stack& column, app::Post post, FillerOptions options, Actions actions)
    : Page(root, std::move(post)), options_(std::move(options)), actions_(std::move(actions)) {
    column.set_gap(12);
    add_notices(column);
    build_state(column);
    auto& row = column.emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    row.set_flex(1);
    build_settings(row);
    refresh();
}

/// Puts the song in large letters, because the host reads it from the stage.
void FillerPage::build_state(ui::Stack& column) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    status_ = &body->emplace<ui::Label>("", ui::TextRole::caption);
    song_ = &body->emplace<ui::Label>("", ui::TextRole::heading);
    next_ = &body->emplace<ui::Label>("");
    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    skip_button_ = &buttons.emplace<ui::Button>("Next filler song", ui::ButtonKind::primary);
    skip_button_->on_click([this] { actions_.skip(); });
    on_button_ = &buttons.emplace<ui::Button>("");
    on_button_->on_click([this] {
        options_.on = !options_.on;
        actions_.save(options_);
        refresh();
    });
    column.emplace<ui::Panel>("Between the singers").set_body(std::move(body));
}

/// Each field saves at once, because the host has no time for a Save button.
void FillerPage::build_settings(ui::Stack& row) {
    const auto changed = [this] {
        actions_.save(options_);
        refresh();
    };
    const auto add_panel = [&](const char* title) -> app::Form& {
        auto form = std::make_unique<app::Form>();
        app::Form& result = *form;
        auto& panel = row.emplace<ui::Panel>(title);
        panel.set_body(std::move(form));
        panel.set_flex(1);
        return result;
    };
    const std::function<std::string(s64)> seconds = [](s64 ms) { return std::to_string(ms / 1000) + " s"; };

    detail::SettingFields rules(add_panel("Rules"), changed);
    rules.check("Play between two singers", options_.times.between_singers);
    rules.choice<s64>("Start filler", options_.times.after_song_ms,
                      {{0, "At the end of the song"}, {2000, "2 seconds later"}, {5000, "5 seconds later"}},
                      [&](s64 ms) { return seconds(ms) + " later"; });
    rules.limits(options_.limits);

    app::Form& talk_form = add_panel("Host and empty list");
    detail::SettingFields talk(talk_form, changed);
    talk_form.add_heading("When the host talks");
    talk.choice<s64>("Lower by", options_.lower_db, {{6, "6 dB"}, {12, "12 dB"}, {18, "18 dB"}, {24, "24 dB"}},
                     [](s64 db) { return std::to_string(db) + " dB"; });
    talk.choice<s64>("Come back after", options_.come_back_ms,
                     {{1000, "1 second"}, {2000, "2 seconds"}, {4000, "4 seconds"}}, seconds);
    talk_form.add_heading("When no singer waits");
    talk.check("Play filler as full songs", options_.times.when_nobody_waits);
    talk.choice<s64>(
        "Tell the host", options_.times.tell_host_after_ms,
        {{0, "Never"}, {5 * detail::minute_ms, "After 5 minutes"}, {10 * detail::minute_ms, "After 10 minutes"}},
        [](s64 ms) { return "After " + duration_text(ms); });
}

/// Keeps the view for a change of a setting.
void FillerPage::show(const FillerView& view) {
    view_ = view;
    refresh();
}

/// The notice for the host shows one time for each quiet period.
void FillerPage::refresh() {
    const std::string rest =
        view_.rest_ms > 0 ? "  " + ui::format_time(static_cast<f64>(view_.rest_ms) / 1000.0) : std::string();
    status_->set_text(filler_text(view_, options_));
    song_->set_text(view_.song ? detail::song_text(*view_.song) + rest : "No filler song");
    next_->set_text(view_.next_singer.empty() ? "No singer waits" : "Next singer: " + view_.next_singer);
    skip_button_->set_enabled(view_.song.has_value());
    on_button_->set_text(options_.on ? "No filler now" : "Turn on filler");
    if (view_.state.tell_host != told_host_) {
        told_host_ = view_.state.tell_host;
        show_notice(ui::NoticeKind::warning, told_host_ ? "No singer is in the list" : "",
                    "Ask the guests if a person wants to sing.");
    }
    relayout();
}

}  // namespace dc::venue_ui
