// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/library.hpp>

#include <gtest/gtest.h>

#include <vector>

#include "library_test_util.hpp"

namespace {

using dc::ErrorCode;
using dc::library::TrackId;
using dc::library::test::add;

/// Runs the playlists tests on each back end.
class Playlists : public dc::library::test::BackendTest {};

/// Runs the crates tests on each back end.
class Crates : public dc::library::test::BackendTest {};

/// Checks the order of a playlist after inserts, a move and a removal, with one track two times.
TEST_P(Playlists, Order) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const TrackId a = add(*lib, "/a.mp3");
    const TrackId b = add(*lib, "/b.mp3");
    const TrackId c = add(*lib, "/c.mp3");
    const auto p = lib->create_playlist("Warm-up");
    ASSERT_TRUE(p.ok()) << p.error().message;

    const TrackId first[] = {a, b};
    ASSERT_TRUE(lib->insert_into_playlist(p.value(), first).ok());
    const TrackId more[] = {c, a};
    ASSERT_TRUE(lib->insert_into_playlist(p.value(), more, 1).ok());
    EXPECT_EQ(lib->playlist_tracks(p.value()).value(), (std::vector<TrackId>{a, c, a, b}));

    ASSERT_TRUE(lib->move_in_playlist(p.value(), 3, 0).ok());
    EXPECT_EQ(lib->playlist_tracks(p.value()).value(), (std::vector<TrackId>{b, a, c, a}));

    ASSERT_TRUE(lib->remove_from_playlist(p.value(), 1).ok());
    EXPECT_EQ(lib->playlist_tracks(p.value()).value(), (std::vector<TrackId>{b, c, a}));

    // Removing a track from the library removes its entries.
    ASSERT_TRUE(lib->remove_track(c).ok());
    EXPECT_EQ(lib->playlist_tracks(p.value()).value(), (std::vector<TrackId>{b, a}));

    EXPECT_EQ(lib->remove_from_playlist(p.value(), 5).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(lib->move_in_playlist(p.value(), 0, 2).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(lib->insert_into_playlist(p.value(), first, 3).error().code, ErrorCode::invalid_argument);
    const TrackId unknown[] = {999};
    EXPECT_EQ(lib->insert_into_playlist(p.value(), unknown).error().code, ErrorCode::conflict);
    EXPECT_EQ(lib->playlist_tracks(p.value()).value().size(), 2u);
}

/// Checks folders: their order, that they hold no tracks, and that removing one removes its playlists.
TEST_P(Playlists, Folders) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto folder = lib->create_playlist("Gigs", {}, true);
    ASSERT_TRUE(folder.ok());
    const auto first = lib->create_playlist("Friday", folder.value());
    const auto second = lib->create_playlist("Saturday", folder.value());
    const auto top = lib->create_playlist("Top level");
    ASSERT_TRUE(first.ok() && second.ok() && top.ok());
    ASSERT_TRUE(lib->rename_playlist(second.value(), "Saturday night").ok());

    const auto all = lib->playlists().value();
    ASSERT_EQ(all.size(), 4u);
    EXPECT_EQ(all[0].name, "Gigs");
    EXPECT_TRUE(all[0].is_folder);
    EXPECT_EQ(all[1].name, "Top level");
    EXPECT_EQ(all[1].position, 1);
    EXPECT_EQ(all[2].name, "Friday");
    EXPECT_EQ(all[2].parent, folder.value());
    EXPECT_EQ(all[3].name, "Saturday night");
    EXPECT_EQ(all[3].position, 1);

    const TrackId a[] = {add(*lib, "/a.mp3")};
    EXPECT_EQ(lib->insert_into_playlist(folder.value(), a).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(lib->create_playlist("x", top.value()).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(lib->playlist_tracks(12345).error().code, ErrorCode::not_found);

    ASSERT_TRUE(lib->remove_playlist(folder.value()).ok());
    EXPECT_EQ(lib->playlists().value().size(), 1u);
    EXPECT_EQ(lib->remove_playlist(folder.value()).error().code, ErrorCode::not_found);
}

/// Checks that a caller transaction holds library changes, and that a rollback removes them.
TEST_P(Playlists, CallerTransaction) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto p = lib->create_playlist("P");
    ASSERT_TRUE(p.ok());
    {
        auto t = dc::db::Transaction::begin(lib->connection());
        ASSERT_TRUE(t.ok());
        const TrackId tracks[] = {add(*lib, "/a.mp3"), add(*lib, "/b.mp3")};
        ASSERT_TRUE(lib->insert_into_playlist(p.value(), tracks).ok());
        EXPECT_TRUE(lib->connection().in_transaction());
    }
    EXPECT_EQ(lib->track_count().value(), 0);
    EXPECT_TRUE(lib->playlist_tracks(p.value()).value().empty());
}

/// Checks crates: nesting, no duplicate entries, removal of entries and of crates.
TEST_P(Crates, Entries) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const TrackId a = add(*lib, "/a.mp3");
    const TrackId b = add(*lib, "/b.mp3");
    const auto techno = lib->create_crate("Techno");
    const auto dub = lib->create_crate("Dub techno", techno.value());
    ASSERT_TRUE(techno.ok() && dub.ok());

    const TrackId both[] = {b, a, b};
    ASSERT_TRUE(lib->add_to_crate(techno.value(), both).ok());
    EXPECT_EQ(lib->crate_tracks(techno.value()).value(), (std::vector<TrackId>{a, b}));
    const TrackId just_a[] = {a};
    ASSERT_TRUE(lib->add_to_crate(dub.value(), just_a).ok());
    ASSERT_TRUE(lib->remove_from_crate(techno.value(), just_a).ok());
    EXPECT_EQ(lib->crate_tracks(techno.value()).value(), (std::vector<TrackId>{b}));

    ASSERT_TRUE(lib->rename_crate(dub.value(), "Dub").ok());
    const auto all = lib->crates().value();
    ASSERT_EQ(all.size(), 2u);
    EXPECT_EQ(all[0].name, "Dub");
    EXPECT_EQ(all[0].parent, techno.value());

    ASSERT_TRUE(lib->remove_crate(techno.value()).ok());
    EXPECT_TRUE(lib->crates().value().empty());
    EXPECT_EQ(lib->crate_tracks(dub.value()).error().code, ErrorCode::not_found);
    EXPECT_EQ(lib->track_count().value(), 2);
}

INSTANTIATE_TEST_SUITE_P(Backends, Playlists, dc::library::test::all_backends(), dc::library::test::backend_name);
INSTANTIATE_TEST_SUITE_P(Backends, Crates, dc::library::test::all_backends(), dc::library::test::backend_name);

}  // namespace
