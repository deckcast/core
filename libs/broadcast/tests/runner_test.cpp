// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/runner.hpp>

#include "station.hpp"

#include <deckcast/broadcast/local_plan_store.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::s64;
using dc::usize;

/// A player that writes what it must do.
class TestRunner : public RundownRunner {
public:
    /// Uses a rate.
    explicit TestRunner(TickRate rate = {}) : RundownRunner({rate, 10'000, 1'000}) {}

    std::vector<std::string> calls;    ///< The calls, as text.
    std::vector<AsRunEntry> entries;   ///< The log.
    std::string broken;                ///< The title of an item that fails.
    std::optional<RundownItem> extra;  ///< The item for an open time.

    /// Gives the calls and removes them.
    std::vector<std::string> take() { return std::exchange(calls, {}); }

    /// Gives the log as "title state start-end" with times after monday, and removes it.
    std::vector<std::string> take_log() {
        std::vector<std::string> out;
        for (const AsRunEntry& e : std::exchange(entries, {})) {
            out.push_back(e.title + " " + std::string(name_of(e.state)) + " " + std::to_string(e.starts_ms - monday) +
                          "-" + std::to_string(e.ends_ms - monday));
        }
        return out;
    }

protected:
    /// Writes "prepare".
    void prepare(const RundownItem& item) override { calls.push_back("prepare " + item.title); }

    /// Writes "start" with the time, and the part that is past.
    [[nodiscard]] dc::Result<void> start(const RundownItem& item, const ItemStart& how) override {
        if (item.title == broken) {
            return dc::fail(ErrorCode::io, "No file.");
        }
        calls.push_back("start " + item.title + " " + std::to_string(how.at_ms - monday) +
                        (how.skip_ms > 0 ? " skip " + std::to_string(how.skip_ms) : "") + (how.cuts ? " cuts" : ""));
        return {};
    }

    /// Writes "stop" with the time.
    void stop(const RundownItem& item, s64 at_ms, bool cut) override {
        calls.push_back((cut ? "cut " : "end ") + item.title + " " + std::to_string(at_ms - monday));
    }

    /// Gives the extra item.
    [[nodiscard]] std::optional<RundownItem> fill(s64 /*from_ms*/, std::optional<s64> /*until_ms*/) override {
        return extra;
    }

    /// Keeps the entry.
    void log(const AsRunEntry& entry) override { entries.push_back(entry); }
};

/// Makes an item with times after monday.
RundownItem item(const char* title, s64 starts, s64 ends, StartMode mode = StartMode::soft) {
    RundownItem i;
    i.title = title;
    i.start = mode;
    i.starts_ms = monday + starts;
    i.ends_ms = monday + ends;
    return i;
}

using Texts = std::vector<std::string>;

/// Soft items follow each other at the exact times, also when the calls are late.
TEST(Runner, SoftItemsFollow) {
    TestRunner r;
    r.load({item("A", 0, 20'000), item("B", 20'000, 40'000)});
    r.advance(monday - 20'000);
    EXPECT_TRUE(r.calls.empty());
    r.advance(monday - 10'000);
    EXPECT_EQ(r.take(), Texts{"prepare A"});
    r.advance(monday + 7);
    EXPECT_EQ(r.take(), Texts{"start A 0"});
    r.advance(monday + 10'000);
    r.advance(monday + 10'020);
    EXPECT_EQ(r.take(), Texts{"prepare B"});
    r.advance(monday + 20'300);
    EXPECT_EQ(r.take(), (Texts{"end A 20000", "start B 20000"}));
    EXPECT_EQ(r.current()->title, "B");
    r.advance(monday + 40'000);
    EXPECT_EQ(r.current(), nullptr);
    EXPECT_EQ(r.take_log(), (Texts{"A played 0-20000", "B played 20000-40000"}));
}

/// A hard item cuts the item on air, and the soft items before it are skipped.
TEST(Runner, HardStartCuts) {
    TestRunner r;
    r.load({item("A", 0, 50'000), item("B", 50'000, 58'000), item("News", 60'000, 90'000, StartMode::hard)});
    r.advance(monday);
    r.play_next(monday + 30'000, "Sam");  // B starts early.
    r.insert(0, item("C", 0, 60'000));
    EXPECT_EQ(r.spare_ms(monday + 30'000), -38'000);
    r.advance(monday + 38'000);
    r.insert(0, item("D", 0, 5'000));
    r.take();
    r.advance(monday + 60'010);
    EXPECT_EQ(r.take(), (Texts{"cut C 60000", "prepare News", "start News 60000 cuts"}));
    EXPECT_EQ(r.take_log(),
              (Texts{"A cut 0-30000", "B played 30000-38000", "C cut 38000-60000", "D skipped 60010-60010"}));
}

/// The log has the person who made a change, and the planned start.
TEST(Runner, PersonAndPlan) {
    TestRunner r;
    r.load({item("A", 0, 50'000), item("B", 50'000, 58'000), item("C", 58'000, 60'000)});
    r.advance(monday);
    r.remove(1, monday + 1'000, "Kim");
    r.remove(7, monday + 1'000, "Kim");
    r.play_next(monday + 2'000, "Sam");
    r.advance(monday + 10'000);
    ASSERT_EQ(r.entries.size(), 3U);
    EXPECT_EQ(r.entries[0].title, "C");
    EXPECT_EQ(r.entries[0].state, AsRunState::skipped);
    EXPECT_EQ(r.entries[0].person, "Kim");
    EXPECT_EQ(r.entries[1].person, "Sam");
    EXPECT_EQ(r.entries[2].title, "B");
    EXPECT_EQ(r.entries[2].person, "Sam");
    EXPECT_EQ(r.entries[2].planned_ms, monday + 50'000);
    r.play_next(monday + 11'000, "Sam");  // Nothing waits.
    EXPECT_EQ(r.entries.size(), 3U);
}

/// After a restart, the runner joins the item that is due now. The items before it are in the log as skipped.
TEST(Runner, JoinsAfterRestart) {
    TestRunner r;
    r.load({item("A", 0, 50'000), item("News", 50'000, 90'000, StartMode::hard), item("B", 90'000, 200'000)});
    r.advance(monday + 60'000);
    EXPECT_EQ(r.take(), (Texts{"prepare News", "start News 60000 skip 10000"}));
    r.advance(monday + 90'000);
    EXPECT_EQ(r.take_log(), (Texts{"A skipped 60000-60000", "News played 60000-90000"}));

    TestRunner late;
    late.load({item("News", 0, 10'000, StartMode::hard), item("A", 10'000, 50'000), item("B", 50'000, 90'000)});
    late.advance(monday + 60'000);
    EXPECT_EQ(late.take(), (Texts{"prepare B", "start B 60000 skip 10000"}));
    EXPECT_EQ(late.entries.size(), 2U);
}

/// An item that fails is in the log, and the next one starts at the same time.
TEST(Runner, FailedItem) {
    TestRunner r;
    r.broken = "B";
    r.load({item("A", 0, 10'000), item("B", 10'000, 20'000), item("C", 20'000, 30'000)});
    r.advance(monday);
    r.advance(monday + 10'000);
    EXPECT_EQ(r.current()->title, "C");
    EXPECT_EQ(r.current()->starts_ms, monday + 10'000);
    EXPECT_EQ(r.take_log(), (Texts{"A played 0-10000", "B failed 10000-10000"}));
}

/// Auto DJ fills an open time until the next hard start.
TEST(Runner, FillsOpenTime) {
    TestRunner r;
    r.extra = item("Extra", 0, 25'000);
    r.load({item("A", 0, 10'000), item("News", 60'000, 90'000, StartMode::hard)});
    for (s64 t = 0; t <= 60'000; t += 100) {
        r.advance(monday + t);
    }
    EXPECT_EQ(r.take_log(), (Texts{"A played 0-10000", "Extra played 10000-35000", "Extra played 35000-60000"}));
    EXPECT_EQ(r.current()->title, "News");
    r.load({});
    r.advance(monday + 95'500);  // Later than the largest delay.
    EXPECT_EQ(r.current()->starts_ms, monday + 95'500);
    r.advance(monday + 130'000);
    EXPECT_EQ(r.entries.at(1).planned_ms, 0);
}

/// A live item with an open end continues until the program ends it, or until a hard start.
TEST(Runner, OpenEnd) {
    TestRunner r;
    r.load({item("Live", 0, 0), item("A", 0, 10'000), item("Link", 60'000, 60'000), item("B", 60'000, 70'000),
            item("News", 90'000, 95'000, StartMode::hard)});
    // The planned start of A is not after the start of Live, but it is behind it in the list.
    r.advance(monday);
    r.advance(monday + 40'000);
    EXPECT_EQ(r.current()->title, "Live");
    r.ended(monday + 45'000);
    r.advance(monday + 45'010);
    EXPECT_EQ(r.current()->title, "A");
    r.advance(monday + 55'000);
    EXPECT_EQ(r.current()->title, "Link");
    r.advance(monday + 90'000);
    EXPECT_EQ(r.current()->title, "News");
    EXPECT_EQ(r.take_log(), (Texts{"Live played 0-45000", "A played 45000-55000", "Link played 55000-90000",
                                   "B skipped 90000-90000"}));
}

/// A new rundown replaces the items that wait, and does not repeat the items before them.
TEST(Runner, LoadAgain) {
    TestRunner r;
    const std::vector<RundownItem> plan{item("A", 0, 10'000), item("B", 10'000, 20'000), item("C", 20'000, 30'000)};
    r.load(plan);
    r.advance(monday);
    r.advance(monday + 5'000);
    r.take();
    r.load(plan);
    ASSERT_EQ(r.waiting().size(), 2U);
    r.advance(monday + 6'000);
    EXPECT_TRUE(r.calls.empty());  // B is already prepared.
    r.load({plan[0], item("X", 10'000, 20'000)});
    r.advance(monday + 10'000);
    EXPECT_EQ(r.take(), (Texts{"end A 10000", "prepare X", "start X 10000"}));
}

/// The forecast has the real times after a change.
TEST(Runner, Forecast) {
    TestRunner r;
    r.load({item("A", 0, 20'000), item("B", 20'000, 40'000), item("C", 40'000, 60'000),
            item("News", 60'000, 70'000, StartMode::hard)});
    r.advance(monday);
    EXPECT_EQ(r.spare_ms(monday), 0);
    r.insert(0, item("X", 0, 45'000));
    const auto f = r.forecast(monday + 1'000);
    ASSERT_EQ(f.size(), 2U);  // B and C have no time.
    EXPECT_EQ(f[0].title, "X");
    EXPECT_EQ(f[0].starts_ms, monday + 20'000);
    EXPECT_EQ(f[0].ends_ms, monday + 60'000);
    EXPECT_EQ(f[1].starts_ms, monday + 60'000);
    EXPECT_EQ(r.spare_ms(monday), -45'000);
    r.load({});
    EXPECT_FALSE(r.spare_ms(monday).has_value());
}

/// A TV rundown with graphics is exact to the frame, also after a manual start.
TEST(Runner, FramesAndGraphics) {
    const TickRate ntsc{30'000, 1001};
    const s64 first = ntsc.to_tick(monday);
    const auto at = [&](s64 frame) { return ntsc.to_ms(first + frame) - monday; };
    RundownItem name = item("Name", at(150), at(270));
    name.kind = ItemKind::graphic;
    RundownItem logo = item("Logo", at(600), at(899));
    logo.kind = ItemKind::graphic;
    TestRunner r(ntsc);
    r.load({item("Clip", at(0), at(899)), name, logo, item("Next", at(899), at(1798))});
    for (s64 frame = 0; frame <= 900; ++frame) {
        r.advance(monday + at(frame) + 3);
    }
    ASSERT_EQ(r.entries.size(), 3U);
    EXPECT_EQ(ntsc.to_tick(r.entries[0].starts_ms) - first, 150);
    EXPECT_EQ(ntsc.to_tick(r.entries[0].ends_ms) - first, 270);
    EXPECT_EQ(r.entries[1].title, "Logo");
    EXPECT_EQ(r.entries[1].state, AsRunState::played);
    EXPECT_EQ(ntsc.to_tick(r.entries[2].ends_ms) - first, 899);
    EXPECT_EQ(ntsc.to_tick(r.current()->starts_ms) - first, 899);
}

/// Plays one day of a station. The log is the same as the rundown.
TEST(Runner, DayOfAStation) {
    auto store = std::move(LocalPlanStore::open(dc::db::Config{}, "air")).value();
    RundownMaker maker(store->plan(save_station(*store)).value(), library());
    const Rundown plan = maker.make(monday, monday + day).value();
    TestRunner r;
    r.load(plan.items);
    for (s64 t = monday; t < monday + day; t += 200) {
        r.advance(t);
    }
    r.advance(monday + day);
    usize n = 0;
    for (const AsRunEntry& e : r.entries) {
        const RundownItem& i = plan.items.at(n++);
        ASSERT_EQ(e.media, i.media);
        ASSERT_EQ(e.starts_ms, i.starts_ms);
        ASSERT_EQ(e.planned_ms, i.starts_ms);
        ASSERT_EQ(e.ends_ms, i.ends_ms);
    }
    EXPECT_GE(n + 1, plan.items.size());
}

}  // namespace
