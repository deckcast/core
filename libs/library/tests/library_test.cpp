// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/migrate.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/library/library.hpp>
#include <deckcast/tags/tags.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <system_error>

#include "library_test_util.hpp"
#include "schema.hpp"

using dc::f64;

namespace {

using dc::ErrorCode;
using dc::library::Library;
using dc::library::Track;
using dc::library::test::add;
using dc::library::test::make_track;
using dc::library::test::open_memory;

/// Runs the tracks tests on each back end.
class Tracks : public dc::library::test::BackendTest {};

/// Makes a track with a value in each field.
Track full_track() {
    Track t;
    t.path = "/music/House/Artist - Title.flac";
    t.file_size = 123456;
    t.file_mtime = 1700000000;
    t.title = "Tëst Títle";
    t.artist = "Artist";
    t.album = "Album";
    t.album_artist = "Various";
    t.genre = "House";
    t.composer = "Composer";
    t.comment = "Comment";
    t.grouping = "Peak";
    t.label = "Label";
    t.isrc = "USRC17607839";
    t.catalog_number = "CAT-1";
    t.barcode = "0123456789012";
    t.key = "8A";
    t.date = "2024-05-17";
    t.track_number = 3;
    t.track_total = 12;
    t.disc_number = 1;
    t.disc_total = 2;
    t.bpm = 124.5;
    t.replay_gain_track = -6.2;
    t.replay_gain_album = -7.5;
    t.length_ms = 361000;
    t.bitrate_kbps = 1411;
    t.sample_rate = 44100;
    t.channels = 2;
    t.bits_per_sample = 16;
    t.rating = 4;
    t.color = 0xff8800;
    t.play_count = 7;
    t.last_played_ms = 1700000123456;
    t.date_added_ms = 1690000000000;
    return t;
}

/// Checks that all the fields of a track come back after add_track().
TEST_P(Tracks, AddAndFind) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const Track in = full_track();
    auto id = lib->add_track(in);
    ASSERT_TRUE(id.ok()) << id.error().message;

    auto found = lib->find_track(id.value());
    ASSERT_TRUE(found.ok());
    ASSERT_TRUE(found.value().has_value());
    Track expected = in;
    expected.id = id.value();
    EXPECT_EQ(*found.value(), expected);

    auto by_path = lib->find_track_by_path("/music/House/./Artist - Title.flac");
    ASSERT_TRUE(by_path.ok());
    ASSERT_TRUE(by_path.value().has_value());
    EXPECT_EQ(by_path.value()->id, id.value());

    EXPECT_FALSE(lib->find_track(999).value().has_value());
    EXPECT_FALSE(lib->find_track_by_path("/none.mp3").value().has_value());
    EXPECT_EQ(lib->track_count().value(), 1);
}

/// Checks that empty optional fields stay empty, and that date_added_ms gets a value.
TEST_P(Tracks, Defaults) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto id = add(*lib, "/a.mp3");
    const Track t = *lib->find_track(id).value();
    EXPECT_FALSE(t.bpm);
    EXPECT_FALSE(t.color);
    EXPECT_FALSE(t.last_played_ms);
    EXPECT_FALSE(t.track_number);
    EXPECT_GT(t.date_added_ms, 1'600'000'000'000);
}

/// Checks the errors: a path that is there, a missing ID and a rating out of range.
TEST_P(Tracks, Errors) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    add(*lib, "/a.mp3");
    const auto twice = lib->add_track(make_track("/a.mp3", "x", "y"));
    ASSERT_FALSE(twice.ok());
    EXPECT_EQ(twice.error().code, ErrorCode::conflict);

    Track missing = make_track("/b.mp3", "x", "y");
    missing.id = 42;
    EXPECT_EQ(lib->update_track(missing).error().code, ErrorCode::not_found);
    EXPECT_EQ(lib->remove_track(42).error().code, ErrorCode::not_found);

    Track bad = make_track("/c.mp3", "x", "y");
    bad.rating = 6;
    EXPECT_EQ(lib->add_track(bad).error().code, ErrorCode::conflict);
}

/// Checks that a back end that is not in the build gives "unsupported".
TEST(Library, MissingBackend) {
    for (const auto backend :
         {dc::db::Backend::mysql, dc::db::Backend::postgresql, dc::db::Backend::sqlserver, dc::db::Backend::firebird}) {
        if (dc::db::has_backend(backend)) {
            continue;
        }
        dc::db::Config server;
        server.backend = backend;
        EXPECT_EQ(Library::open(server).error().code, ErrorCode::unsupported) << dc::db::to_string(backend);
    }
}

/// Checks update_track() and remove_track().
TEST_P(Tracks, UpdateAndRemove) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto id = add(*lib, "/a.mp3", "Old");
    Track t = *lib->find_track(id).value();
    t.title = "New";
    t.rating = 5;
    ASSERT_TRUE(lib->update_track(t).ok());
    EXPECT_EQ(lib->find_track(id).value()->title, "New");
    EXPECT_EQ(lib->find_track(id).value()->rating, 5);

    ASSERT_TRUE(lib->remove_track(id).ok());
    EXPECT_FALSE(lib->find_track(id).value().has_value());
    EXPECT_EQ(lib->track_count().value(), 0);
}

/// Checks that cue points, loops and the beat grid go in and come back, that set_cues() replaces
/// the old cues, and that removing the track removes them.
TEST_P(Tracks, CuesAndBeatGrid) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto id = add(*lib, "/cues.mp3", "Cues");
    using dc::library::Cue;
    using dc::library::CueKind;
    const Cue cues[] = {
        {CueKind::hot, 0, 1234.5, std::nullopt, "Drop", 0xFF0000U},
        {CueKind::loop, 1, 2000.0, 4000.25, "Intro loop", std::nullopt},
        {CueKind::memory, -1, 500.0, std::nullopt, "", 0x00FF00U},
    };
    ASSERT_TRUE(lib->set_cues(id, cues).ok());
    auto got = lib->cues(id);
    ASSERT_TRUE(got.ok()) << got.error().message;
    ASSERT_EQ(got.value().size(), 3U);
    EXPECT_EQ(got.value()[0], cues[2]);  // In the order of the positions.
    EXPECT_EQ(got.value()[1], cues[0]);
    EXPECT_EQ(got.value()[2], cues[1]);

    const Cue one[] = {{CueKind::load, -1, 10.0, std::nullopt, "", std::nullopt}};
    ASSERT_TRUE(lib->set_cues(id, one).ok());
    EXPECT_EQ(lib->cues(id).value().size(), 1U);

    const dc::library::BeatMarker grid[] = {{25.5, 128.0, 1}, {60025.5, 126.5, 3}};
    ASSERT_TRUE(lib->set_beat_grid(id, grid).ok());
    auto markers = lib->beat_grid(id);
    ASSERT_TRUE(markers.ok()) << markers.error().message;
    ASSERT_EQ(markers.value().size(), 2U);
    EXPECT_EQ(markers.value()[0], grid[0]);
    EXPECT_EQ(markers.value()[1], grid[1]);

    EXPECT_EQ(lib->set_cues(id + 100, one).error().code, ErrorCode::not_found);
    EXPECT_EQ(lib->beat_grid(id + 100).error().code, ErrorCode::not_found);
    ASSERT_TRUE(lib->remove_track(id).ok());
    const auto again = add(*lib, "/cues.mp3", "Cues");
    EXPECT_TRUE(lib->cues(again).value().empty());
    EXPECT_TRUE(lib->beat_grid(again).value().empty());
}

/// Checks play counts, the last play and the history order.
TEST_P(Tracks, History) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto a = add(*lib, "/a.mp3");
    const auto b = add(*lib, "/b.mp3");
    ASSERT_TRUE(lib->record_play(a, 1000, "floor:deck1").ok());
    ASSERT_TRUE(lib->record_play(b, 2000, "floor:deck2").ok());
    ASSERT_TRUE(lib->record_play(a, 3000).ok());
    // A play with an older time does not move the last play back.
    ASSERT_TRUE(lib->record_play(a, 500).ok());
    EXPECT_EQ(lib->record_play(99, 1).error().code, ErrorCode::not_found);

    const Track ta = *lib->find_track(a).value();
    EXPECT_EQ(ta.play_count, 3);
    EXPECT_EQ(ta.last_played_ms, 3000);

    const auto h = lib->history(3).value();
    ASSERT_EQ(h.size(), 3u);
    EXPECT_EQ(h[0], (dc::library::HistoryEntry{a, 3000, ""}));
    EXPECT_EQ(h[1], (dc::library::HistoryEntry{b, 2000, "floor:deck2"}));
    EXPECT_EQ(h[2], (dc::library::HistoryEntry{a, 1000, "floor:deck1"}));

    ASSERT_TRUE(lib->remove_track(a).ok());
    EXPECT_EQ(lib->history().value().size(), 1u);
}

/// Checks that the library keeps its data in a file and opens it again without a second migration.
TEST(Library, ReopenFile) {
    const auto file = std::filesystem::temp_directory_path() / "dc_library_test_reopen.sqlite";
    std::error_code ec;
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::filesystem::remove(file.string() + suffix, ec);
    }
    dc::db::Config config;
    config.file = file;
    {
        auto lib = Library::open(config);
        ASSERT_TRUE(lib.ok()) << lib.error().message;
        add(*lib.value(), "/kept.mp3");
    }
    {
        auto lib = Library::open(config);
        ASSERT_TRUE(lib.ok()) << lib.error().message;
        EXPECT_EQ(lib.value()->track_count().value(), 1);
    }
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::filesystem::remove(file.string() + suffix, ec);
    }
}

/// Checks the migration of a version 1 SQLite library: the playlist positions stay.
TEST(Library, MigrateVersion1) {
    const auto file = std::filesystem::temp_directory_path() / "dc_library_test_v1.sqlite";
    std::error_code ec;
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::filesystem::remove(file.string() + suffix, ec);
    }
    dc::db::Config config;
    config.file = file;
    {
        auto db = dc::db::Connection::open(config);
        ASSERT_TRUE(db.ok()) << db.error().message;
        auto migrated = dc::db::migrate(*db.value(), dc::library::detail::sqlite_schema().first(1));
        ASSERT_TRUE(migrated.ok()) << migrated.error().message;
        ASSERT_TRUE(db.value()->run("INSERT INTO playlist (name, position) VALUES ('Old', 7)").ok());
    }
    {
        auto lib = Library::open(config);
        ASSERT_TRUE(lib.ok()) << lib.error().message;
        auto lists = lib.value()->playlists();
        ASSERT_TRUE(lists.ok()) << lists.error().message;
        ASSERT_EQ(lists.value().size(), 1U);
        EXPECT_EQ(lists.value()[0].name, "Old");
        EXPECT_EQ(lists.value()[0].position, 7);
    }
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::filesystem::remove(file.string() + suffix, ec);
    }
}

/// Checks that two programs that share one database file see the changes of each other through the
/// change log, and that the library has its own module version.
TEST(Library, SharedDatabaseChanges) {
    const auto file = std::filesystem::temp_directory_path() / "dc_library_test_shared.sqlite";
    std::error_code ec;
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::filesystem::remove(file.string() + suffix, ec);
    }
    dc::db::Config config;
    config.file = file;
    {
        auto ripper = Library::open(config, "ripper");
        ASSERT_TRUE(ripper.ok()) << ripper.error().message;
        auto floor = Library::open(config, "floor");
        ASSERT_TRUE(floor.ok()) << floor.error().message;
        EXPECT_EQ(dc::db::schema_version(floor.value()->connection(), dc::library::module).value(),
                  dc::library::schema_version);

        dc::db::ChangeReader reader(dc::db::latest_change_id(floor.value()->connection()).value());
        auto id = ripper.value()->add_track(make_track("/music/new.flac", "New", "Artist"));
        ASSERT_TRUE(id.ok()) << id.error().message;
        auto playlist = ripper.value()->create_playlist("Tonight");
        ASSERT_TRUE(playlist.ok());
        const dc::library::TrackId ids[] = {id.value()};
        ASSERT_TRUE(ripper.value()->insert_into_playlist(playlist.value(), ids).ok());
        ASSERT_TRUE(ripper.value()->remove_track(id.value()).ok());

        auto batch = reader.poll(floor.value()->connection());
        ASSERT_TRUE(batch.ok()) << batch.error().message;
        const auto& c = batch.value().changes;
        ASSERT_EQ(c.size(), 4U);
        EXPECT_EQ(c[0].entity, "track");
        EXPECT_EQ(c[0].entity_id, id.value());
        EXPECT_EQ(c[0].type, dc::db::ChangeType::insert);
        EXPECT_EQ(c[0].origin, "ripper");
        EXPECT_EQ(c[0].module, "library");
        EXPECT_EQ(c[1].entity, "playlist");
        EXPECT_EQ(c[1].type, dc::db::ChangeType::insert);
        EXPECT_EQ(c[2].entity, "playlist");
        EXPECT_EQ(c[2].type, dc::db::ChangeType::update);
        EXPECT_EQ(c[3].type, dc::db::ChangeType::remove);

        // A failed change records nothing.
        EXPECT_FALSE(ripper.value()->remove_track(id.value()).ok());
        EXPECT_TRUE(reader.poll(floor.value()->connection()).value().changes.empty());
    }
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::filesystem::remove(file.string() + suffix, ec);
    }
}

/// Checks scan_file(): a new file, an unchanged file, and a changed file that keeps the library data.
TEST(Library, ScanFile) {
    auto lib = open_memory();
    ASSERT_TRUE(lib);
    const auto file = std::filesystem::temp_directory_path() / "dc_library_test_scan.wav";
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.assign(44100 * 2, 0.0f);
    ASSERT_TRUE(dc::formats::write_wav(file, audio, dc::formats::SampleFormat::int16).ok());
    dc::tags::TrackTags tags;
    tags.title = "Scanned";
    tags.artist = "Scanner";
    tags.bpm = 128.0;
    ASSERT_TRUE(dc::tags::write_tags(file, tags).ok());

    auto first = lib->scan_file(file);
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_TRUE(first.value().added);
    Track t = *lib->find_track(first.value().id).value();
    EXPECT_EQ(t.title, "Scanned");
    EXPECT_EQ(t.bpm, 128.0);
    EXPECT_EQ(t.sample_rate, 44100);
    EXPECT_NEAR(static_cast<f64>(t.length_ms), 1000.0, 1.0);

    auto again = lib->scan_file(file);
    ASSERT_TRUE(again.ok());
    EXPECT_FALSE(again.value().added);
    EXPECT_FALSE(again.value().updated);

    t.rating = 3;
    ASSERT_TRUE(lib->update_track(t).ok());
    tags.title = "Changed title";
    ASSERT_TRUE(dc::tags::write_tags(file, tags).ok());
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(5));
    auto changed = lib->scan_file(file);
    ASSERT_TRUE(changed.ok());
    EXPECT_TRUE(changed.value().updated);
    EXPECT_EQ(changed.value().id, first.value().id);
    t = *lib->find_track(first.value().id).value();
    EXPECT_EQ(t.title, "Changed title");
    EXPECT_EQ(t.rating, 3);

    std::filesystem::remove(file);
    EXPECT_EQ(lib->scan_file(file).error().code, ErrorCode::not_found);
}

INSTANTIATE_TEST_SUITE_P(Backends, Tracks, dc::library::test::all_backends(), dc::library::test::backend_name);

}  // namespace
