// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A sample station and its windows for the tests and the benchmarks of dc_broadcast_ui.

#include <deckcast/broadcast_ui/clockwheel_page.hpp>
#include <deckcast/broadcast_ui/day_log_page.hpp>
#include <deckcast/broadcast_ui/rundown_page.hpp>
#include <deckcast/broadcast_ui/schedule_page.hpp>

#include "test_window.hpp"

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dc::broadcast_ui::test {

inline constexpr s64 second = 1000;
inline constexpr s64 minute = 60 * second;
inline constexpr s64 hour = 60 * minute;

/// 2026-12-25 00:00 UTC, a Friday.
inline constexpr s64 friday = 1'798'156'800'000;
inline constexpr s64 friday_day = friday / (24 * hour);  ///< The same date, in days since 1970.

/// Makes the library of the sample station: songs in three categories, jingles, adverts and the news.
inline Library sample_library(int songs = 120) {
    constexpr std::array words{"Northbound", "Cold Open", "Halfway House", "Tidewater",  "Paper Satellites",
                               "Long Field", "Night Bus", "Glass Hotel",   "Low Season", "Second Sun"};
    constexpr std::array artists{"The Field Notes", "The Rafters", "Juno Park", "Hollis & Grey", "Mira Okon"};
    constexpr std::array categories{"Gold", "Current", "Current", "Recurrent"};
    auto out = std::make_shared<std::vector<broadcast::MediaItem>>();
    for (int i = 0; i < songs; ++i) {
        const auto n = static_cast<usize>(i);
        const std::string number = n < words.size() ? "" : " " + std::to_string(n / words.size() + 1);
        out->push_back({i + 1, broadcast::ItemKind::song, words[n % words.size()] + number,
                        std::string(artists[n % artists.size()]) + (n < 40 ? "" : " " + std::to_string(n / 40 + 1)), "",
                        categories[n % categories.size()], (170 + i * 37 % 90) * second});
    }
    for (int i = 0; i < 4; ++i) {
        const std::string number = std::to_string(i + 1);
        out->push_back(
            {10'000 + i, broadcast::ItemKind::jingle, "Station ID " + number, "", "", "Jingles", 8 * second});
        out->push_back({20'000 + i, broadcast::ItemKind::advert, "Advert " + number, "", "", "Adverts", 30 * second});
    }
    out->push_back({30'000, broadcast::ItemKind::program, "News on the hour", "", "", "", 3 * minute});
    return out;
}

/// Makes the hour of the sample station.
inline std::vector<broadcast::ClockSlot> sample_slots() {
    using broadcast::ClockSlot;
    using broadcast::SlotKind;
    using broadcast::StartMode;
    ClockSlot news;
    news.kind = SlotKind::item;
    news.start = StartMode::hard;
    news.media = 30'000;
    news.length_ms = 3 * minute;
    std::vector<ClockSlot> slots{news};
    const auto pick = [&slots](const char* category, s64 length_ms) {
        ClockSlot slot;
        slot.category = category;
        slot.length_ms = length_ms;
        slots.push_back(slot);
    };
    const auto adverts = [&slots](s64 offset_ms) {
        ClockSlot slot;
        slot.kind = SlotKind::fill;
        slot.start = StartMode::hard;
        slot.offset_ms = offset_ms;
        slot.length_ms = 2 * minute;
        slot.category = "Adverts";
        slots.push_back(slot);
    };
    for (const s64 half : {1, 2}) {
        pick("Jingles", 8 * second);
        for (int i = 0; i < 6; ++i) {
            pick(i % 3 == 2 ? "Gold" : "Current", 210 * second);
        }
        adverts((half * 30 - 5) * minute);
    }
    return slots;
}

/// Saves a channel with shows and clockwheels, and gives its key.
inline broadcast::ChannelId add_channel(broadcast::PlanStore& plans, broadcast::ChannelKind kind,
                                        broadcast::TickRate rate = {}) {
    using broadcast::ShowChangeKind;
    const bool tv = kind == broadcast::ChannelKind::tv;
    const auto channel = plans.save(broadcast::Channel{0, kind, tv ? "TV 1" : "Station 1", "UTC"}).value();
    const auto daytime = plans.save(broadcast::Clockwheel{0, channel, "Daytime", sample_slots()}).value();
    broadcast::ChannelRules rules;
    rules.channel = channel;
    rules.rate = rate;
    rules.clockwheel = daytime;
    rules.weights = {{"Current", 5}, {"Recurrent", 3}, {"Gold", 2}};
    (void)plans.save(rules);

    const s64 monday_s = (friday - 4 * 24 * hour) / 1000;
    const auto show = [&](const char* title, const char* host, u32 color, s64 day, s64 from_hour, s64 hours,
                          const char* rule, int priority = 0) {
        const auto id = plans.save(broadcast::Show{0, channel, title, host, "", color, 0}).value();
        return plans
            .save(broadcast::ShowTime{0, id, monday_s + day * 86'400 + from_hour * 3600, hours * 3600, rule, priority})
            .value();
    };
    const auto breakfast = show("Breakfast", "Sam and Alex", 0x3E8EED, 0, 6, 4, "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR");
    (void)show("Midday", "Jo", 0, 0, 11, 3, "FREQ=DAILY");
    (void)show("Drive", "Robin", 0x30A46C, 0, 16, 3, "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR");
    (void)show("Late night", "", 0x8E4EC6, 4, 22, 4, "FREQ=WEEKLY");
    (void)show("Holiday special", "Kim", 0xE5484D, 4, 12, 1, "", 1);
    (void)show("Football", "Pat", 0xE2A336, 5, 13, 3, "FREQ=WEEKLY");
    (void)plans.save(broadcast::ShowChange{.id = 0,
                                           .show_time = breakfast,
                                           .original_local_s = friday / 1000 + 6 * 3600,
                                           .kind = ShowChangeKind::cancelled,
                                           .title = {},
                                           .host = {}});
    return channel;
}

/// Writes a log for the items of a rundown that end before a time: most of them on time, some late, one that failed and
/// one that was not in the rundown.
inline std::vector<broadcast::AsRunEntry> play(const std::vector<broadcast::RundownItem>& items, s64 until_ms) {
    std::vector<broadcast::AsRunEntry> log;
    s64 late_ms = 0;
    for (const broadcast::RundownItem& item : items) {
        if (item.ends_ms > until_ms) {
            break;
        }
        const usize n = log.size();
        broadcast::AsRunEntry entry;
        entry.kind = item.kind;
        entry.planned_ms = item.starts_ms;
        late_ms = item.start == broadcast::StartMode::hard ? 0
                  : n % 4 == 1                             ? static_cast<s64>(n * 7 % 13) * second - 4 * second
                                                           : late_ms;
        entry.starts_ms = item.starts_ms + late_ms;
        entry.ends_ms = item.ends_ms + late_ms;
        entry.media = item.media;
        entry.title = item.title;
        entry.artist = item.artist;
        if (item.kind == broadcast::ItemKind::advert && n > 40 && n < 50) {
            entry.state = broadcast::AsRunState::failed;
        }
        log.push_back(entry);
        if (n == 12) {
            entry.planned_ms = 0;
            entry.starts_ms = entry.ends_ms;
            entry.ends_ms += 8 * second;
            entry.kind = broadcast::ItemKind::jingle;
            entry.title = "Station ID 1";
            entry.artist.clear();
            entry.person = "Sam";
            log.push_back(entry);
        }
    }
    return log;
}

/// A window with one page on a database.
template <class PageType>
class PageWindow : public app::test::TestWindow {
public:
    /// Opens the page at a time after the start of Friday.
    PageWindow(const db::Config& config, s64 after_ms, ui::Theme theme, PageOptions options = {},
               Library media = sample_library(), ui::Size size = {1280, 760})
        : TestWindow(std::move(theme), size),
          now(friday + after_ms),
          library(std::move(media)),
          page_link(std::make_unique<StationLink>(
              std::move(Station::open(config, "test")).value(), queue.post(), [this] { return now; },
              [this] { return library; })),
          page(root, column, queue.post(), *page_link, options) {}
    /// Stops the link before the page.
    ~PageWindow() override { page_link.reset(); }

    /// Does what the program does each second, and waits for the answer of the database.
    void tick() {
        page.tick();
        settle();
    }

    /// Waits for the edits, and shows them.
    void settle() override {
        queue.settle(*page_link);
        layout();
    }

    /// Selects a row of a table.
    void select(const char* table, usize row) {
        find<StateTable>(table)->select(root.context(), row);
        layout();
    }

    /// Types a text in a field of the dialog.
    void type(const char* field, std::string text) { find<ui::TextField>(field)->set_text(std::move(text)); }

    /// Selects an option of a field.
    void choose(const char* field, usize option) {
        auto* list = find<ui::Dropdown>(field);
        root.set_focus(list);
        const auto press = [this](ui::Key key) {
            ui::KeyEvent event;
            event.key = key;
            (void)root.dispatch(event);
            settle();
        };
        for (usize from = list->selected(); from != option; from += from < option ? 1 : static_cast<usize>(-1)) {
            press(from < option ? ui::Key::down : ui::Key::up);
        }
    }

    s64 now;
    Library library;
    std::unique_ptr<StationLink> page_link;
    PageType page;
};

}  // namespace dc::broadcast_ui::test
