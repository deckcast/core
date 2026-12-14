// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/library.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "library_test_util.hpp"

namespace {

using dc::library::TrackId;
using dc::library::test::add;
using dc::library::test::open_memory;

/// Sorts IDs, for results whose order does not matter.
std::vector<TrackId> sorted(std::vector<TrackId> ids) {
    std::sort(ids.begin(), ids.end());
    return ids;
}

/// Checks words, prefixes, case, accents and fields.
TEST(Search, Words) {
    auto lib = open_memory();
    ASSERT_TRUE(lib);
    const TrackId a = add(*lib, "/a.mp3", "Halo", "Beyoncé");
    const TrackId b = add(*lib, "/b.mp3", "Strings of Life", "Rhythim Is Rhythim");
    const TrackId c = add(*lib, "/c.mp3", "Life on Mars", "David Bowie");

    EXPECT_EQ(lib->search("beyonce").value(), std::vector<TrackId>{a});
    EXPECT_EQ(lib->search("BEYONCÉ").value(), std::vector<TrackId>{a});
    EXPECT_EQ(sorted(lib->search("life").value()), (std::vector<TrackId>{b, c}));
    EXPECT_EQ(lib->search("life rhyth").value(), std::vector<TrackId>{b});
    EXPECT_EQ(lib->search("  str  ").value(), std::vector<TrackId>{b});
    EXPECT_TRUE(lib->search("nothing").value().empty());
    EXPECT_TRUE(lib->search("").value().empty());
    EXPECT_TRUE(lib->search(" - ").value().empty());

    dc::library::SearchOptions one;
    one.limit = 1;
    EXPECT_EQ(lib->search("life", one).value().size(), 1u);
}

/// Checks that characters with a meaning in FTS5 syntax are only text.
TEST(Search, SpecialCharacters) {
    auto lib = open_memory();
    ASSERT_TRUE(lib);
    const TrackId a = add(*lib, "/a.mp3", "Don't \"Stop\" (Remix)", "AND OR NOT");
    for (const char* text : {"don't", "\"stop", "(remix)", "AND", "NOT OR", "stop*", "remix:", "-stop", "NEAR("}) {
        const auto r = lib->search(text);
        ASSERT_TRUE(r.ok()) << text << ": " << r.error().message;
    }
    EXPECT_EQ(lib->search("\"stop\"").value(), std::vector<TrackId>{a});
    EXPECT_EQ(lib->search("(remix)").value(), std::vector<TrackId>{a});
}

/// Checks that an update and a removal change the search index.
TEST(Search, FollowsChanges) {
    auto lib = open_memory();
    ASSERT_TRUE(lib);
    const TrackId a = add(*lib, "/a.mp3", "Before", "Someone");
    auto t = *lib->find_track(a).value();
    t.title = "After";
    t.genre = "Techno";
    ASSERT_TRUE(lib->update_track(t).ok());
    EXPECT_TRUE(lib->search("before").value().empty());
    EXPECT_EQ(lib->search("after techno").value(), std::vector<TrackId>{a});

    // A change to a field outside the index does not touch it.
    t.rating = 3;
    ASSERT_TRUE(lib->update_track(t).ok());
    dc::library::PlayRecord play;
    play.app = dc::library::apps::floor;
    play.track = a;
    play.played_at_ms = 1;
    ASSERT_TRUE(lib->record_play(play).ok());
    EXPECT_EQ(lib->search("after").value(), std::vector<TrackId>{a});

    ASSERT_TRUE(lib->remove_track(a).ok());
    EXPECT_TRUE(lib->search("after").value().empty());
}

/// Runs the search tests that hold for all back ends.
class SearchAll : public dc::library::test::BackendTest {};

/// Checks the search rules of all back ends: all words must occur, case does not count, and
/// characters with a meaning in LIKE or FTS5 are text.
TEST_P(SearchAll, Words) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const TrackId a = add(*lib, "/a.mp3", "Strobe", "Deadmau5");
    const TrackId b = add(*lib, "/b.mp3", "Strings of Life", "Rhythim Is Rhythim");
    const TrackId c = add(*lib, "/c.mp3", "Life on Mars", "David Bowie");
    const TrackId d = add(*lib, "/d.mp3", "100% Pure_Love [Remix]", "Crystal Waters");
    EXPECT_EQ(lib->search("strobe").value(), std::vector<TrackId>{a});
    EXPECT_EQ(lib->search("STROBE deadmau5").value(), std::vector<TrackId>{a});
    EXPECT_EQ(sorted(lib->search("life").value()), (std::vector<TrackId>{b, c}));
    EXPECT_EQ(lib->search("life rhythim").value(), std::vector<TrackId>{b});
    EXPECT_TRUE(lib->search("strobe nothing").value().empty());
    EXPECT_TRUE(lib->search("   ").value().empty());
    EXPECT_EQ(lib->search("100% pure_love").value(), std::vector<TrackId>{d});
    EXPECT_EQ(lib->search("[remix]").value(), std::vector<TrackId>{d});
    dc::library::SearchOptions one;
    one.limit = 1;
    EXPECT_EQ(lib->search("life", one).value().size(), 1U);
}

INSTANTIATE_TEST_SUITE_P(Backends, SearchAll, dc::library::test::all_backends(), dc::library::test::backend_name);

}  // namespace
