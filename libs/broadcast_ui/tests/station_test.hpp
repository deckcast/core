// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of the page tests: a database with the sample station, and a second connection to it.

#include "db_test_util.hpp"
#include "sample_station.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace dc::broadcast_ui::test {

/// A test with one page on the sample station, on Friday at 14:20.
template <class PageType>
class StationPageTest : public testing::Test {
protected:
    /// Saves the station and opens the page.
    StationPageTest()
        : other(std::move(Station::open(file_.config(), "other")).value()),
          channel(add_channel(*other->plans, broadcast::ChannelKind::radio)),
          window(file_.config(), 14 * hour + 20 * minute, ui::Theme::make(ui::Product::air, ui::Mode::dark)) {
        window.tick();
    }

    /// Saves short items for Friday from 14:10: Z, A, B, C (live, hard, 14:25), a graphic over C, D and E. Each is 5
    /// minutes long.
    void save_items() {
        broadcast::Rundown day;
        day.from_ms = friday;
        day.to_ms = friday + 24 * hour;
        s64 at = 14 * hour + 5 * minute;
        for (const char* title : {"Z", "A", "B", "C", "D", "E"}) {
            broadcast::RundownItem item;
            item.title = title;
            item.starts_ms = friday + (at += 5 * minute);
            item.ends_ms = item.starts_ms + 5 * minute;
            day.items.push_back(item);
        }
        day.items[3].start = broadcast::StartMode::hard;
        day.items[3].kind = broadcast::ItemKind::live;
        day.items[3].source = "Studio 1";
        broadcast::RundownItem graphic = day.items[3];
        graphic.kind = broadcast::ItemKind::graphic;
        graphic.start = broadcast::StartMode::soft;
        graphic.source = "Name";
        graphic.title.clear();
        day.items.insert(day.items.begin() + 4, graphic);
        ASSERT_TRUE(other->log->save(channel, day).ok());
        window.tick();
    }

    /// Gives the plan in the database.
    broadcast::ChannelPlan plan() { return other->plans->plan(channel).value(); }

    /// Gives the rundown of Friday in the database.
    std::vector<broadcast::RundownItem> items() {
        return other->log->rundown(channel, friday, friday + 24 * hour).value();
    }

private:
    db::test::TempDatabase file_{"broadcast_ui"};

protected:
    std::unique_ptr<Station> other;
    broadcast::ChannelId channel;
    PageWindow<PageType> window;
};

}  // namespace dc::broadcast_ui::test
