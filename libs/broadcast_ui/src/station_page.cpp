// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/station_page.hpp>

#include <deckcast/base/time_zone.hpp>

#include <algorithm>
#include <array>

namespace dc::broadcast_ui {

using broadcast::Channel;
using broadcast::ChannelKind;
using broadcast::TickRate;

namespace {

/// A frame rate that a person can select.
struct RateChoice {
    const char* name;
    TickRate rate;
};

/// The usual frame rates of TV. The first one is for a new channel.
constexpr std::array<RateChoice, 8> rates = {{
    {"25 frames per second", {25, 1}},
    {"29.97 frames per second", {30'000, 1001}},
    {"50 frames per second", {50, 1}},
    {"59.94 frames per second", {60'000, 1001}},
    {"23.976 frames per second", {24'000, 1001}},
    {"24 frames per second", {24, 1}},
    {"30 frames per second", {30, 1}},
    {"60 frames per second", {60, 1}},
}};

}  // namespace

/// Puts the notices at the top, so that they stay visible.
StationPage::StationPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options)
    : Page(root, std::move(post)), options_(options), link_(link) {
    column.set_gap(12);
    add_notices(column);
    top_ = &add_row(column);
    channels_ = &top_->emplace<ui::Dropdown>(std::vector<std::string>{"No channel"});
    channels_->set_accessible_name("Channel");
    channels_->set_fixed_size({190, 0});
    // The last option makes a new channel.
    channels_->on_change([this](usize index) {
        if (index < view_.channels.size()) {
            link_.show_channel(view_.channels[index].id);
        } else {
            channels_->set_selected(shown_channel_);
            edit_channel({.id = 0, .kind = options_.kind, .name = {}, .time_zone = {}});
        }
    });
    change_channel_ = &add_button(*top_, "Change", [this] { edit_channel(view_.plan.channel); });
    change_channel_->set_accessible_name("Change the channel");
    no_channel_ = &column.emplace<ui::Label>("There is no channel. Select New channel to make the first one.");
    content_ = &column.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
    content_->set_flex(1);
}

/// The link gives the first view later, on the UI thread.
void StationPage::start() {
    show_station({});
    link_.on_view([this](const StationView& view) { show_station(view); });
    link_.on_connection([this](const std::string& problem) {
        show_notice(ui::NoticeKind::warning, problem.empty() ? "" : "No connection to the database", problem);
    });
}

/// Polls first, because the answer comes later.
void StationPage::tick() {
    link_.poll();
    if (view_.has_channel()) {
        show_time(link_.now());
    }
}

/// Most of the pages have a part that shows the time.
void StationPage::show_time(s64 /*now_ms*/) {}

/// Fills the list of the channels, then the content.
void StationPage::show_station(const StationView& view) {
    view_ = view;
    clock_ = ChannelClock(view_.plan.channel, view_.plan.rules.rate, options_.hours_24);
    const bool has_channel = view_.has_channel();
    std::vector<std::string> names;
    shown_channel_ = 0;
    if (!has_channel) {
        names.emplace_back("No channel");
    }
    for (const Channel& c : view_.channels) {
        if (c.id == view_.plan.channel.id) {
            shown_channel_ = names.size();
        }
        names.push_back(c.name);
    }
    names.emplace_back("New channel");
    channels_->set_options(std::move(names));
    channels_->set_selected(shown_channel_);
    change_channel_->set_visible(has_channel);
    no_channel_->set_visible(!has_channel);
    content_->set_visible(has_channel);
    for (const auto& child : top_->children()) {
        if (child.get() != channels_) {
            child->set_visible(has_channel);
        }
    }
    if (view_.zone_known != zone_known_) {
        zone_known_ = view_.zone_known;
        show_notice(ui::NoticeKind::warning, zone_known_ ? "" : "This computer does not know the time zone",
                    "The page shows UTC and not " + view_.plan.channel.time_zone + ".");
    }
    if (has_channel) {
        show_view();
        show_time(link_.now());
    }
    relayout();
}

/// Hides the error of the change before it.
void StationPage::edit(StationLink::Edit change) {
    show_notice(ui::NoticeKind::error, "");
    link_.edit(std::move(change), failed());
}

/// The page lives longer than the work of the link.
StationLink::OnError StationPage::failed() {
    return [this](const Error& error) {
        change_failed();
        show_notice(ui::NoticeKind::error, "The change was not saved", error.message);
    };
}

/// The database removes the rows below the row.
void StationPage::remove(broadcast::PlanPart part, s64 id) {
    edit([part, id](Station& station, StationSelection&) { return station.plans->remove(part, id); });
}

/// Connects the button.
ui::Button& StationPage::add_button(ui::Stack& row, const char* text, std::function<void()> action,
                                    ui::ButtonKind kind) {
    auto& button = row.emplace<ui::Button>(text, kind);
    button.on_click(std::move(action));
    return button;
}

/// Puts the buttons on one line.
ui::Stack& StationPage::add_row(ui::Stack& column) {
    return column.emplace<ui::Stack>(ui::Axis::horizontal, 8.0F).set_align(ui::Align::center);
}

/// The panel owns the column.
ui::Stack& StationPage::add_panel(ui::Stack& parent, const char* title, f32 flex) {
    auto& panel = parent.emplace<ui::Panel>(title);
    panel.set_flex(flex);
    return panel.set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F));
}

/// The frame rate is a part of the settings for the automation, so a TV channel saves two rows.
void StationPage::edit_channel(Channel channel) {
    auto dialog = std::make_unique<app::FormDialog>(channel.id == 0 ? "New channel" : "Change the channel");
    app::Form& form = dialog->form();
    auto& name = form.add_text("Name", channel.name, "Station 1");
    auto& kind = form.add_choice("Kind", {"Radio", "TV"}, channel.kind == ChannelKind::tv ? 1 : 0);
    auto& zone = form.add_text("Time zone", channel.time_zone, "Europe/London");
    broadcast::ChannelRules rules = channel.id == 0 ? broadcast::ChannelRules{} : view_.plan.rules;
    std::vector<std::string> names;
    std::vector<TickRate> values;
    for (const RateChoice& choice : rates) {
        names.emplace_back(choice.name);
        values.push_back(choice.rate);
    }
    usize selected = 0;
    if (rules.rate != TickRate{}) {
        selected = static_cast<usize>(std::ranges::find(values, rules.rate) - values.begin());
        if (selected == values.size()) {
            names.push_back(std::to_string(rules.rate.num) + "/" + std::to_string(rules.rate.den));
            values.push_back(rules.rate);
        }
    }
    auto& rate = form.add_choice("Frame rate", std::move(names), selected);
    rate.set_enabled(channel.kind == ChannelKind::tv);
    kind.on_change([&rate](usize index) { rate.set_enabled(index == 1); });
    dialog->on_save([this, channel, rules, values, &name, &kind, &zone, &rate]() mutable -> std::string {
        channel.name = name.text();
        channel.kind = kind.selected() == 1 ? ChannelKind::tv : ChannelKind::radio;
        channel.time_zone = zone.text();
        if (channel.name.empty()) {
            return "Type a name.";
        }
        if (!TimeZone::find(channel.time_zone)) {
            return "Type a time zone, for example Europe/London or UTC.";
        }
        rules.rate = channel.kind == ChannelKind::tv ? values[rate.selected()] : TickRate{};
        edit([channel, rules](Station& station, StationSelection& selection) mutable -> Result<void> {
            const auto id = station.plans->save(channel);
            if (!id) {
                return id.error();
            }
            rules.channel = id.value();
            selection.channel = id.value();
            const auto saved = station.plans->save(rules);
            return saved ? Result<void>{} : Result<void>{saved.error()};
        });
        return {};
    });
    open_dialog(std::move(dialog));
}

/// Puts the date after the list of the channels.
DayPage::DayPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options)
    : StationPage(root, column, std::move(post), link, options), steps_(&top().emplace<DateSteps>("day")) {
    steps_->on_step([this](int by) { this->link().show_day(by == 0 ? std::nullopt : std::optional(view().day + by)); });
}

/// Uses the noon of the day, because a change of the clocks is near midnight.
void DayPage::show_view() {
    constexpr s64 noon_ms = 12 * 3'600'000;
    steps_->set_text(clock().wall().date(view().from_ms + noon_ms));
}

}  // namespace dc::broadcast_ui
