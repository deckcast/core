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

/// Gives a play of a track in a program.
dc::library::PlayRecord play_of(std::string_view app, dc::library::TrackId track, dc::s64 at_ms,
                                std::string_view source = {}) {
    dc::library::PlayRecord p;
    p.app = app;
    p.track = track;
    p.played_at_ms = at_ms;
    p.source = source;
    return p;
}

/// Checks play counts, the last play, the history order and the snapshot of the tags.
TEST_P(Tracks, History) {
    namespace apps = dc::library::apps;
    using dc::library::HistoryEntry;
    using dc::library::HistoryQuery;
    using dc::library::PlayStats;
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto a = add(*lib, "/a.mp3", "Song A", "Artist A");
    const auto b = add(*lib, "/b.mp3", "Song B", "Artist B");
    const auto p1 = lib->record_play(play_of(apps::floor, a, 1000, "deck1"));
    ASSERT_TRUE(p1.ok()) << p1.error().message;
    const auto p2 = lib->record_play(play_of(apps::floor, b, 2000, "deck2"));
    ASSERT_TRUE(p2.ok());
    const auto p3 = lib->record_play(play_of(apps::floor, a, 3000));
    ASSERT_TRUE(p3.ok());
    // A play with an older time does not move the last play back.
    ASSERT_TRUE(lib->record_play(play_of(apps::floor, a, 500)).ok());
    EXPECT_EQ(lib->record_play(play_of(apps::floor, 99, 1)).error().code, ErrorCode::not_found);
    EXPECT_EQ(lib->record_play(play_of("Not Valid", a, 1)).error().code, ErrorCode::invalid_argument);

    EXPECT_EQ(lib->play_stats(apps::floor, a).value(), (PlayStats{3, 3000}));
    EXPECT_EQ(lib->play_stats(apps::floor, b).value(), (PlayStats{1, 2000}));

    const auto h = lib->history({std::string(apps::floor), {}, {}, 3}).value();
    ASSERT_EQ(h.size(), 3u);
    const std::string floor(apps::floor);
    EXPECT_EQ(h[0], (HistoryEntry{p3.value(), floor, a, 3000, "", "Song A", "Artist A", ""}));
    EXPECT_EQ(h[1], (HistoryEntry{p2.value(), floor, b, 2000, "deck2", "Song B", "Artist B", ""}));
    EXPECT_EQ(h[2], (HistoryEntry{p1.value(), floor, a, 1000, "deck1", "Song A", "Artist A", ""}));

    // The time and track filters.
    EXPECT_EQ(lib->history({floor, 2000, {}, 10}).value().size(), 2u);
    EXPECT_EQ(lib->history({floor, {}, a, 10}).value().size(), 3u);
    EXPECT_EQ(lib->history({floor, 1500, a, 10}).value().size(), 1u);

    // The snapshot stays when the tags change.
    Track changed = *lib->find_track(a).value();
    changed.title = "Renamed";
    ASSERT_TRUE(lib->update_track(changed).ok());
    EXPECT_EQ(lib->history({floor, {}, a, 1}).value()[0].title, "Song A");

    // A removed track takes its statistics with it. Its plays stay, with no track.
    ASSERT_TRUE(lib->remove_track(a).ok());
    const auto after = lib->history({floor, {}, {}, 10}).value();
    ASSERT_EQ(after.size(), 4u);
    EXPECT_FALSE(after[0].track);
    EXPECT_EQ(after[0].title, "Song A");
    EXPECT_EQ(after[1].track, b);
}

/// Checks that each program has its own history and its own statistics.
TEST_P(Tracks, HistoryIsSeparatePerProgram) {
    namespace apps = dc::library::apps;
    using dc::library::PlayStats;
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto a = add(*lib, "/a.mp3", "Song A");
    ASSERT_TRUE(lib->record_play(play_of(apps::air, a, 1000)).ok());
    ASSERT_TRUE(lib->record_play(play_of(apps::air, a, 2000)).ok());
    ASSERT_TRUE(lib->record_play(play_of(apps::floor, a, 1500)).ok());

    EXPECT_EQ(lib->play_stats(apps::air, a).value(), (PlayStats{2, 2000}));
    EXPECT_EQ(lib->play_stats(apps::floor, a).value(), (PlayStats{1, 1500}));
    EXPECT_EQ(lib->play_stats(apps::vox, a).value(), (PlayStats{}));

    EXPECT_EQ(lib->history({std::string(apps::air), {}, {}, 10}).value().size(), 2u);
    EXPECT_EQ(lib->history({std::string(apps::floor), {}, {}, 10}).value().size(), 1u);
    EXPECT_TRUE(lib->history({std::string(apps::vox), {}, {}, 10}).value().empty());

    const auto top = lib->most_played(apps::air).value();
    ASSERT_EQ(top.size(), 1u);
    EXPECT_EQ(top[0].first, a);
    EXPECT_EQ(top[0].second, (PlayStats{2, 2000}));
    EXPECT_TRUE(lib->most_played(apps::vox).value().empty());
}

/// Checks a play of an item that is not in the library, and set_play_stats().
TEST_P(Tracks, PlayWithoutTrackAndSetStats) {
    namespace apps = dc::library::apps;
    using dc::library::PlayStats;
    auto lib = open_library();
    ASSERT_TRUE(lib);
    dc::library::PlayRecord jingle;
    jingle.app = apps::air;
    jingle.played_at_ms = 5000;
    jingle.title = "Station ID";
    const auto id = lib->record_play(jingle);
    ASSERT_TRUE(id.ok()) << id.error().message;
    const auto h = lib->history({std::string(apps::air), {}, {}, 10}).value();
    ASSERT_EQ(h.size(), 1u);
    EXPECT_EQ(h[0].id, id.value());
    EXPECT_FALSE(h[0].track);
    EXPECT_EQ(h[0].title, "Station ID");

    const auto a = add(*lib, "/a.mp3");
    ASSERT_TRUE(lib->set_play_stats(apps::floor, a, {7, 1234}).ok());
    EXPECT_EQ(lib->play_stats(apps::floor, a).value(), (PlayStats{7, 1234}));
    ASSERT_TRUE(lib->set_play_stats(apps::floor, a, {9, std::nullopt}).ok());
    EXPECT_EQ(lib->play_stats(apps::floor, a).value(), (PlayStats{9, std::nullopt}));
    ASSERT_TRUE(lib->set_play_stats(apps::floor, a, {}).ok());
    EXPECT_EQ(lib->play_stats(apps::floor, a).value(), (PlayStats{}));
    EXPECT_EQ(lib->set_play_stats(apps::floor, 99, {1, 1}).error().code, ErrorCode::not_found);
    EXPECT_TRUE(lib->history({std::string(apps::floor), {}, {}, 10}).value().empty());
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

/// Checks the migration of a version 4 SQLite library: the old plays get a program from their source
/// and the statistics come from them.
TEST(Library, MigrateVersion4Plays) {
    namespace apps = dc::library::apps;
    using dc::library::PlayStats;
    const auto file = std::filesystem::temp_directory_path() / "dc_library_test_v4.sqlite";
    std::error_code ec;
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::filesystem::remove(file.string() + suffix, ec);
    }
    dc::db::Config config;
    config.file = file;
    {
        auto db = dc::db::Connection::open(config);
        ASSERT_TRUE(db.ok()) << db.error().message;
        auto migrated = dc::db::migrate(*db.value(), dc::library::detail::sqlite_schema().first(4));
        ASSERT_TRUE(migrated.ok()) << migrated.error().message;
        ASSERT_TRUE(db.value()
                        ->run("INSERT INTO track (id, path, title, play_count, date_added_ms) "
                              "VALUES (1, '/a.mp3', 'Old', 3, 1)")
                        .ok());
        ASSERT_TRUE(db.value()
                        ->run("INSERT INTO play_history (track_id, played_at_ms, source) VALUES "
                              "(1, 100, 'sam'), (1, 200, 'floor:deck1'), (1, 300, 'karma'), (1, 400, '')")
                        .ok());
    }
    {
        auto lib = Library::open(config);
        ASSERT_TRUE(lib.ok()) << lib.error().message;
        EXPECT_EQ(lib.value()->play_stats(apps::air, 1).value(), (PlayStats{1, 100}));
        EXPECT_EQ(lib.value()->play_stats(apps::floor, 1).value(), (PlayStats{1, 200}));
        EXPECT_EQ(lib.value()->play_stats(apps::vox, 1).value(), (PlayStats{1, 300}));
        EXPECT_EQ(lib.value()->play_stats(apps::legacy, 1).value(), (PlayStats{1, 400}));
        const auto floor = lib.value()->history({std::string(apps::floor), {}, {}, 10}).value();
        ASSERT_EQ(floor.size(), 1u);
        EXPECT_EQ(floor[0].source, "floor:deck1");
        EXPECT_EQ(floor[0].title, "Old");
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
