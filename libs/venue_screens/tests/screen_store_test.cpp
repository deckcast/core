// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_screens/screen_store.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <utility>

#include "db_test_util.hpp"

namespace dc::venue_screens {
namespace {

/// Opens the store on a file.
std::unique_ptr<ScreenStore> open(const db::test::TempDatabase& file) {
    auto store = ScreenStore::open(std::move(db::Connection::open(file.config())).value(), "vox");
    EXPECT_TRUE(store.ok()) << (store.ok() ? "" : store.error().message);
    return store.ok() ? std::move(store).value() : nullptr;
}

/// The choices and the settings of the room are the same after a restart.
TEST(ScreenStore, KeepsTheChoices) {
    const db::test::TempDatabase file{"venue_screens"};
    ScreenChoice bar{ScreenShow::song, {}};
    bar.karaoke.layout = client::KaraokeLayout::side_by_side;
    bar.karaoke.corner = client::ZoneAnchor::top_left;
    bar.karaoke.window_width = 0.45;
    const RoomSettings room{"The Blue Note", "udp://239.1.1.1:5000", "loop.mp4"};
    {
        const auto store = open(file);
        ASSERT_TRUE(store);
        EXPECT_TRUE(store->choices().value().empty());
        EXPECT_EQ(store->room().value(), RoomSettings{});
        ASSERT_TRUE(store->save("Bar", {ScreenShow::black, {}}).ok());
        ASSERT_TRUE(store->save("Bar", bar).ok());
        ASSERT_TRUE(store->save("Stage", {ScreenShow::lyrics, {}}).ok());
        ASSERT_TRUE(store->forget("Stage").ok());
        EXPECT_TRUE(store->forget("No such screen").ok());
        ASSERT_TRUE(store->save_room({"Old name", "", ""}).ok());
        ASSERT_TRUE(store->save_room(room).ok());
    }
    const auto store = open(file);
    ASSERT_TRUE(store);
    EXPECT_EQ(store->choices().value(), (ScreenChoices{{"Bar", bar}}));
    EXPECT_EQ(store->room().value(), room);
}

/// A value from a newer version gives the default, not an error.
TEST(ScreenStore, AcceptsUnknownValues) {
    const db::test::TempDatabase file{"venue_screens"};
    const auto store = open(file);
    ASSERT_TRUE(store);
    ASSERT_TRUE(store->connection()
                    .run("INSERT INTO venue_screen (screen_name, show_kind, layout_name, corner_name, window_percent) "
                         "VALUES ('Bar', 99, 'spiral', 'middle', 35)",
                         {})
                    .ok());
    EXPECT_EQ(store->choices().value(), (ScreenChoices{{"Bar", ScreenChoice{}}}));
}

/// No connection is an error.
TEST(ScreenStore, NeedsAConnection) {
    EXPECT_FALSE(ScreenStore::open(nullptr, "vox").ok());
}

}  // namespace
}  // namespace dc::venue_screens
