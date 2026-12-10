// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/path.hpp>

#if defined(DC_ASSETS_TEST_WITH_LIBRARY)
#include <deckcast/library/library.hpp>
#endif

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "assets_test_util.hpp"

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// Runs the adoption tests on a SQLite file that the store and the library share.
class Adopt : public ::testing::Test {
protected:
    /// Opens the store and the library on one file, and makes a host with one online mount.
    void SetUp() override {
        config_.file = folder_.path() / "station.db";
        auto store = AssetStore::open(config_, "test");
        ASSERT_TRUE(store.ok()) << store.error().message;
        store_ = std::move(store).value();
#if defined(DC_ASSETS_TEST_WITH_LIBRARY)
        auto library = dc::library::Library::open(config_, "test");
        ASSERT_TRUE(library.ok()) << library.error().message;
        library_ = std::move(library).value();
#else
        // The columns of the table "track" of dc_library that adopt_tracks() reads.
        ASSERT_TRUE(store_->connection()
                        .execute("CREATE TABLE track (id INTEGER PRIMARY KEY, path TEXT NOT NULL UNIQUE, "
                                 "title TEXT NOT NULL DEFAULT '', length_ms INTEGER NOT NULL DEFAULT 0)")
                        .ok());
#endif
        host_ = add_host(*store_, "Studio");
        nas_ = add_storage(*store_, "NAS");
        std::filesystem::create_directories(nas_root());
        ASSERT_TRUE(store_->prepare_root(nas_, nas_root()).ok());
        ASSERT_TRUE(store_->set_mount(Mount{host_, nas_, dc::path_to_utf8(nas_root())}).ok());
    }

    /// Adds a track to the library and gives its ID.
    TrackId add_track(const std::filesystem::path& path, const std::string& title) {
#if defined(DC_ASSETS_TEST_WITH_LIBRARY)
        dc::library::Track track;
        track.path = path;
        track.title = title;
        track.length_ms = 1000;
        auto id = library_->add_track(track);
        EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
        return id.ok() ? id.value() : 0;
#else
        auto ran = store_->connection().run("INSERT INTO track (path, title, length_ms) VALUES (?, ?, 1000)",
                                            {dc::path_to_utf8(path), title});
        EXPECT_TRUE(ran.ok());
        return store_->connection().last_insert_id();
#endif
    }

    /// Removes a track from the library.
    void remove_track(TrackId id) {
#if defined(DC_ASSETS_TEST_WITH_LIBRARY)
        ASSERT_TRUE(library_->remove_track(id).ok());
#else
        ASSERT_TRUE(store_->connection().run("DELETE FROM track WHERE id = ?", {id}).ok());
#endif
    }

    /// Gives the root of the NAS.
    [[nodiscard]] std::filesystem::path nas_root() const { return folder_.path() / "nas"; }

    TempFolder folder_;                  ///< The folder of the database and the NAS.
    dc::db::Config config_;              ///< The SQLite file.
    std::unique_ptr<AssetStore> store_;  ///< The store.
#if defined(DC_ASSETS_TEST_WITH_LIBRARY)
    std::unique_ptr<dc::library::Library> library_;  ///< The library.
#endif
    HostId host_{0};    ///< The host.
    StorageId nas_{0};  ///< The NAS.
};

/// A track below the mount gets an asset, a track outside does not, a track at the path of a
/// replica gets the asset of that replica, and a link of a removed track goes.
TEST_F(Adopt, Tracks) {
    // A scan registers Four.flac before the other files come.
    write_file(nas_root(), "Music/Four.flac", "four");
    ScanOptions register_new;
    register_new.register_new = true;
    ASSERT_TRUE(scan_storage(*store_, nas_, host_, register_new).ok());
    write_file(nas_root(), "Music/One.flac", "one");
    write_file(nas_root(), "Music/Two.mp3", "two!");
    write_file(folder_.path(), "elsewhere/Three.flac");
    auto four_replica = store_->find_replica(nas_, "Music/Four.flac");
    ASSERT_TRUE(four_replica.ok() && four_replica.value());
    auto four_file = store_->find_file(four_replica.value()->file);
    ASSERT_TRUE(four_file.ok() && four_file.value());

    const TrackId one = add_track(nas_root() / "Music" / "One.flac", "Song One");
    const TrackId two = add_track(nas_root() / "Music" / "Two.mp3", "");
    const TrackId three = add_track(folder_.path() / "elsewhere" / "Three.flac", "Three");
    const TrackId four = add_track(nas_root() / "Music" / "Four.flac", "Four");
    const TrackId gone = add_track(nas_root() / "Music" / "Gone.flac", "Gone");

    AdoptOptions options;
    options.hash = true;
    auto report = adopt_tracks(*store_, host_, options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().tracks, 5);
    EXPECT_EQ(report.value().adopted, 2);
    EXPECT_EQ(report.value().linked, 1);
    EXPECT_EQ(report.value().outside, 1);
    EXPECT_EQ(report.value().warnings.size(), 1U);

    auto one_asset = store_->track_asset(one);
    ASSERT_TRUE(one_asset.ok() && one_asset.value());
    auto asset = store_->find_asset(*one_asset.value());
    ASSERT_TRUE(asset.ok() && asset.value());
    EXPECT_EQ(asset.value()->title, "Song One");
    auto one_file = store_->find_file(*one_asset.value(), FileRole::original);
    ASSERT_TRUE(one_file.ok() && one_file.value());
    EXPECT_EQ(one_file.value()->duration_ms, 1000);
    EXPECT_EQ(one_file.value()->size, 3);
    EXPECT_FALSE(one_file.value()->content_hash.empty());
    auto resolved = store_->resolve(one_file.value()->id, host_);
    ASSERT_TRUE(resolved.ok()) << resolved.error().message;
    EXPECT_TRUE(std::filesystem::equivalent(resolved.value().path, nas_root() / "Music" / "One.flac"));

    auto two_asset = store_->track_asset(two);
    ASSERT_TRUE(two_asset.ok() && two_asset.value());
    auto two_row = store_->find_asset(*two_asset.value());
    ASSERT_TRUE(two_row.ok() && two_row.value());
    EXPECT_EQ(two_row.value()->title, "Two");

    auto three_asset = store_->track_asset(three);
    ASSERT_TRUE(three_asset.ok());
    EXPECT_FALSE(three_asset.value());
    auto four_asset = store_->track_asset(four);
    ASSERT_TRUE(four_asset.ok() && four_asset.value());
    EXPECT_EQ(*four_asset.value(), four_file.value()->asset);
    auto gone_asset = store_->track_asset(gone);
    ASSERT_TRUE(gone_asset.ok());
    EXPECT_FALSE(gone_asset.value());

    remove_track(two);
    auto again = adopt_tracks(*store_, host_);
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value().already_linked, 2);
    EXPECT_EQ(again.value().adopted, 0);
    EXPECT_EQ(again.value().links_removed, 1);
    auto links = store_->linked_track_count();
    ASSERT_TRUE(links.ok());
    EXPECT_EQ(links.value(), 2);
}

/// link_track() replaces the old link, needs an asset that exists, and the link goes with the asset.
TEST_F(Adopt, Links) {
    auto a = store_->add_asset(Asset{0, {}, AssetKind::audio, "A", AssetState::active, 0, 0});
    auto b = store_->add_asset(Asset{0, {}, AssetKind::audio, "B", AssetState::active, 0, 0});
    ASSERT_TRUE(a.ok() && b.ok());
    ASSERT_TRUE(store_->link_track(7, a.value()).ok());
    ASSERT_TRUE(store_->link_track(8, a.value()).ok());
    ASSERT_TRUE(store_->link_track(7, b.value()).ok());
    auto of_a = store_->asset_tracks(a.value());
    ASSERT_TRUE(of_a.ok());
    EXPECT_EQ(of_a.value(), (std::vector<TrackId>{8}));
    auto missing = store_->link_track(9, 12345);
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);
    ASSERT_TRUE(store_->remove_asset(a.value()).ok());
    auto eight = store_->track_asset(8);
    ASSERT_TRUE(eight.ok());
    EXPECT_FALSE(eight.value());
    ASSERT_TRUE(store_->unlink_track(7).ok());
    ASSERT_TRUE(store_->unlink_track(7).ok());
    auto count = store_->linked_track_count();
    ASSERT_TRUE(count.ok());
    EXPECT_EQ(count.value(), 0);
}

/// A database with no table "track" gives ErrorCode::not_found.
TEST(AdoptNoLibrary, NoTrackTable) {
    auto store = AssetStore::open(dc::db::Config{}, "test");
    ASSERT_TRUE(store.ok());
    const HostId host = add_host(*store.value(), "Host");
    auto report = adopt_tracks(*store.value(), host);
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::not_found);
}

}  // namespace
