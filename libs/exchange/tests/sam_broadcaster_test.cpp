// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/exchange/sam_broadcaster.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <ctime>
#include <string>
#include <vector>

#include "server_env.hpp"
#include "test_util.hpp"

using dc::s64;

namespace {

/// The SQL types of one back end for the SAM tables.
struct Types {
    const char* text;  ///< A long text column.
    const char* time;  ///< A date and time column.
    const char* dbl;   ///< A floating-point column.
};

/// Gives the SQL types of the back end, as SAM Broadcaster uses them.
Types types_of(dc::db::Backend backend) {
    switch (backend) {
        case dc::db::Backend::postgresql: return {"TEXT", "TIMESTAMP", "DOUBLE PRECISION"};
        case dc::db::Backend::sqlserver: return {"NVARCHAR(MAX)", "DATETIME", "FLOAT"};
        case dc::db::Backend::firebird: return {"BLOB SUB_TYPE TEXT", "TIMESTAMP", "DOUBLE PRECISION"};
        case dc::db::Backend::mysql:
        case dc::db::Backend::sqlite: break;
    }
    return {"TEXT", "DATETIME", "DOUBLE PRECISION"};
}

/// The SAM tables of the test.
constexpr const char* sam_tables[] = {"songlist", "category", "categorylist", "historylist"};

/// Gives the statements that make the SAM tables and the sample rows. All IDs are given, so that
/// the SQL is the same on all back ends.
std::vector<std::string> sam_schema(dc::db::Backend backend) {
    const Types t = types_of(backend);
    const std::string vc = "VARCHAR";
    return {
        "CREATE TABLE songlist (ID INTEGER NOT NULL PRIMARY KEY, filename VARCHAR(250) NOT NULL, "
        "songtype VARCHAR(1) DEFAULT '' NOT NULL, duration INTEGER DEFAULT 0 NOT NULL, "
        "artist VARCHAR(255) DEFAULT '' NOT NULL, title VARCHAR(255) DEFAULT '' NOT NULL, "
        "album VARCHAR(255) DEFAULT '' NOT NULL, albumyear VARCHAR(4) DEFAULT '' NOT NULL, "
        "genre VARCHAR(20) DEFAULT '' NOT NULL, label VARCHAR(100) DEFAULT '' NOT NULL, "
        "composer VARCHAR(100) DEFAULT '' NOT NULL, ISRC VARCHAR(50) DEFAULT '' NOT NULL, "
        "UPC VARCHAR(50) DEFAULT '' NOT NULL, catalog VARCHAR(50) DEFAULT '' NOT NULL, "
        "trackno INTEGER DEFAULT 0 NOT NULL, info " +
            std::string(t.text) +
            ", bpm INTEGER DEFAULT 0 NOT NULL, "
            "rating INTEGER DEFAULT 0 NOT NULL, count_played INTEGER DEFAULT 0 NOT NULL, date_played " +
            t.time + ")",
        "CREATE TABLE category (ID INTEGER NOT NULL PRIMARY KEY, name VARCHAR(100) NOT NULL, "
        "parentID INTEGER DEFAULT 0 NOT NULL, levelindex INTEGER DEFAULT 0 NOT NULL, itemindex INTEGER DEFAULT 0 NOT "
        "NULL)",
        "CREATE TABLE categorylist (ID INTEGER NOT NULL PRIMARY KEY, songID INTEGER DEFAULT 0 NOT NULL, "
        "categoryID INTEGER DEFAULT 0 NOT NULL, sortID " +
            std::string(t.dbl) + " DEFAULT 0 NOT NULL)",
        "CREATE TABLE historylist (ID INTEGER NOT NULL PRIMARY KEY, songID INTEGER DEFAULT 0 NOT NULL, "
        "filename VARCHAR(250) DEFAULT '' NOT NULL, date_played " +
            std::string(t.time) + ")",
        "INSERT INTO songlist (ID, filename, songtype, duration, artist, title, album, albumyear, genre, label, "
        "composer, ISRC, UPC, catalog, trackno, info, bpm, rating, count_played) VALUES (1, 'D:\\Music\\one.mp3', "
        "'S', 215000, 'Artist', 'One', 'Album', '1999', 'Pop', 'Lbl', 'Comp', 'USX1', '0123', 'CAT1', 4, 'note', 120, "
        "4, 9)",
        "INSERT INTO songlist (ID, filename, songtype, duration, artist, title) VALUES (2, 'D:\\Jingles\\id.wav', "
        "'J', 5000, '', 'Station ID')",
        "INSERT INTO category (ID, name, parentID) VALUES (1, 'Music', 0)",
        "INSERT INTO category (ID, name, parentID) VALUES (2, 'Oldies', 1)",
        "INSERT INTO category (ID, name, parentID) VALUES (3, 'Jingles', 0)",
        "INSERT INTO categorylist (ID, songID, categoryID, sortID) VALUES (1, 1, 1, 0)",
        "INSERT INTO categorylist (ID, songID, categoryID, sortID) VALUES (2, 1, 2, 0)",
        "INSERT INTO categorylist (ID, songID, categoryID, sortID) VALUES (3, 2, 3, 0)",
        "INSERT INTO historylist (ID, songID, filename, date_played) VALUES (1, 1, 'D:\\Music\\one.mp3', "
        "'2026-05-01 10:00:00')",
        "INSERT INTO historylist (ID, songID, filename, date_played) VALUES (2, 2, 'D:\\Jingles\\id.wav', "
        "'2026-05-01 10:03:35')",
        "INSERT INTO historylist (ID, songID, filename, date_played) VALUES (3, 99, 'D:\\gone.mp3', "
        "'2026-05-01 10:04:00')",
    };
}

/// Gives ms since 1970 of a local time, as the importer computes it.
s64 local_ms(int h, int m, int s) {
    std::tm tm{};
    tm.tm_year = 2026 - 1900;
    tm.tm_mon = 4;
    tm.tm_mday = 1;
    tm.tm_hour = h;
    tm.tm_min = m;
    tm.tm_sec = s;
    tm.tm_isdst = -1;
    return static_cast<s64>(std::mktime(&tm)) * 1000;
}

/// Runs a test with the SAM database on one back end: SQLite in memory, or a test server. The
/// library is always SQLite in memory.
class SamBroadcaster : public ::testing::TestWithParam<dc::db::Backend> {
protected:
    /// Opens the SAM database, removes the tables of an earlier run and makes the sample.
    void SetUp() override {
        dc::db::Config config;
        if (GetParam() != dc::db::Backend::sqlite) {
            if (!dc::db::has_backend(GetParam())) {
                GTEST_SKIP() << dc::db::to_string(GetParam()) << " is not in this build.";
            }
            const auto text = dc::db::test::environment(dc::db::test::variable_of(GetParam()));
            if (!text) {
                GTEST_SKIP() << "Set " << dc::db::test::variable_of(GetParam()) << " to run this test.";
            }
            config = dc::db::test::parse_config(GetParam(), *text);
        }
        auto sam = dc::db::Connection::open(config);
        ASSERT_TRUE(sam.ok()) << sam.error().message;
        sam_ = std::move(sam).value();
        drop();
        for (const std::string& sql : sam_schema(GetParam())) {
            auto ran = sam_->execute(sql);
            ASSERT_TRUE(ran.ok()) << sql << ": " << ran.error().message;
        }
        lib_ = dc::exchange::test::open_library();
        ASSERT_TRUE(lib_);
    }

    /// Removes the SAM tables.
    void TearDown() override {
        if (sam_) {
            drop();
        }
    }

    /// Removes the SAM tables when they exist.
    void drop() {
        for (const char* table : sam_tables) {
            auto dropped = sam_->execute(dc::db::test::drop_sql(GetParam(), table));
            EXPECT_TRUE(dropped.ok()) << dropped.error().message;
        }
    }

    std::unique_ptr<dc::db::Connection> sam_;
    std::unique_ptr<dc::library::Library> lib_;
};

/// Checks the songs, the category tree, the history and the play counts.
TEST_P(SamBroadcaster, Import) {
    auto& sam = sam_;
    auto& lib = lib_;
    dc::exchange::ImportOptions options;
    options.path_prefixes.push_back({"D:/", "/radio/"});
    auto report = dc::exchange::import_sam_broadcaster(*lib, *sam, options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().tracks_added, 2);
    EXPECT_EQ(report.value().crates, 3);

    auto one = lib->find_track_by_path("/radio/Music/one.mp3").value();
    ASSERT_TRUE(one) << "The path map did not apply.";
    EXPECT_EQ(one->title, "One");
    EXPECT_EQ(one->artist, "Artist");
    EXPECT_EQ(one->length_ms, 215000);
    EXPECT_EQ(one->date, "1999");
    EXPECT_EQ(one->isrc, "USX1");
    EXPECT_EQ(one->barcode, "0123");
    EXPECT_EQ(one->catalog_number, "CAT1");
    EXPECT_EQ(one->track_number, 4);
    EXPECT_EQ(one->comment, "note");
    EXPECT_EQ(one->bpm, 120.0);
    EXPECT_EQ(one->rating, 4);
    const auto stats = lib->play_stats(dc::library::apps::air, one->id).value();
    EXPECT_EQ(stats.play_count, 9);  // SAM counted more plays than its history has.
    EXPECT_EQ(stats.last_played_ms, local_ms(10, 0, 0));
    EXPECT_EQ(lib->play_stats(dc::library::apps::floor, one->id).value().play_count, 0);

    auto crates = lib->crates().value();
    ASSERT_EQ(crates.size(), 3U);
    dc::library::Crate music;
    dc::library::Crate oldies;
    for (const auto& c : crates) {
        if (c.name == "Music") {
            music = c;
        } else if (c.name == "Oldies") {
            oldies = c;
        }
    }
    EXPECT_EQ(oldies.parent, music.id);
    EXPECT_EQ(lib->crate_tracks(oldies.id).value().size(), 1U);

    const dc::library::HistoryQuery air{std::string(dc::library::apps::air), {}, {}, 100};
    auto history = lib->history(air).value();
    ASSERT_EQ(history.size(), 2U);
    EXPECT_EQ(history[0].source, "sam");
    EXPECT_EQ(history[0].played_at_ms, local_ms(10, 3, 35));

    // A second import adds no plays, no tracks and no crates.
    auto again = dc::exchange::import_sam_broadcaster(*lib, *sam, options);
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value().tracks_added, 0);
    EXPECT_EQ(again.value().crates, 0);
    EXPECT_EQ(lib->history(air).value().size(), 2U);
    EXPECT_EQ(lib->play_stats(dc::library::apps::air, one->id).value().play_count, 9);
}

/// Gives a test name for a back end, without spaces.
std::string backend_name(const ::testing::TestParamInfo<dc::db::Backend>& param_info) {
    std::string name = dc::db::to_string(param_info.param);
    std::erase(name, ' ');
    return name;
}

INSTANTIATE_TEST_SUITE_P(Backends, SamBroadcaster,
                         ::testing::Values(dc::db::Backend::sqlite, dc::db::Backend::mysql, dc::db::Backend::postgresql,
                                           dc::db::Backend::sqlserver, dc::db::Backend::firebird),
                         backend_name);

/// Checks that a database without SAM tables gives an error and changes nothing.
TEST(SamBroadcasterErrors, NotSam) {
    auto other = dc::db::Connection::open(dc::db::Config{});
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(other.ok() && lib);
    EXPECT_FALSE(dc::exchange::import_sam_broadcaster(*lib, *other.value()).ok());
    EXPECT_EQ(lib->track_count().value(), 0);
}

}  // namespace
