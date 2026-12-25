// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/recording_index.hpp>

#include "station.hpp"
#include "station_tables.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::s64;

/// Makes a recording.
Recording file(RecordingId id, s64 from, s64 to) {
    return {id, 1, "Main", "2027/" + std::to_string(id) + ".opus", from, to, 1000, ""};
}

/// A clip goes over the end of a file. A time without a recording is a part of its own.
TEST(ClipParts, FilesAndGaps) {
    const std::vector files{file(1, 0, 100), file(2, 90, 200), file(3, 250, 300)};
    EXPECT_EQ(clip_parts(files, 50, 260),
              (std::vector<RecordingPart>{{1, 50, 100, 50}, {2, 100, 200, 10}, {0, 200, 250, 0}, {3, 250, 260, 0}}));
    EXPECT_EQ(clip_parts(files, 300, 400), (std::vector<RecordingPart>{{0, 300, 400, 0}}));
    EXPECT_EQ(clip_parts(files, 10, 20), (std::vector<RecordingPart>{{1, 10, 20, 10}}));
    EXPECT_TRUE(clip_parts(files, 10, 10).empty());
}

/// Runs a test on one back end.
class Recordings : public StationTest {
protected:
    /// Opens the index.
    void SetUp() override {
        StationTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto index = RecordingIndex::open(config_, "air");
        ASSERT_TRUE(index.ok()) << index.error().message;
        index_ = std::move(index).value();
    }

    std::unique_ptr<RecordingIndex> index_;
};

/// A recorder adds a file at its start and extends it.
TEST_P(Recordings, AddAndFind) {
    Recording r = file(0, monday, monday);
    r.id = key(index_->add(r));
    ASSERT_TRUE(index_->extend(r.id, monday + minute, 5'000'000'000).ok());
    r.ends_ms = monday + minute;
    r.bytes = 5'000'000'000;
    EXPECT_EQ(index_->recordings(1, "Main", monday, monday + 1).value(), std::vector{r});
    EXPECT_TRUE(index_->recordings(1, "Main", monday + minute, monday + hour).value().empty());
    EXPECT_TRUE(index_->recordings(1, "Studio", monday, monday + 1).value().empty());
    EXPECT_TRUE(index_->recordings(2, "Main", monday, monday + 1).value().empty());
    EXPECT_EQ(index_->extend(r.id, monday, 1).error().code, ErrorCode::not_found);
    r.path = std::string(501, 'x');
    EXPECT_EQ(index_->add(r).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(index_->add(file(0, 2, 1)).error().code, ErrorCode::invalid_argument);
}

/// The keep time gives the old files. A file that a person keeps stays.
TEST_P(Recordings, KeepAndRemove) {
    std::vector<RecordingId> ids;
    for (s64 h = 0; h < 4; ++h) {
        ids.push_back(key(index_->add(file(0, monday + h * hour, monday + (h + 1) * hour))));
    }
    const auto kept = index_->keep(1, monday + hour, monday + 2 * hour, "Complaint 12");
    ASSERT_TRUE(kept.ok()) << kept.error().message;
    EXPECT_EQ(kept.value(), 1);
    const auto old = index_->expired(1, monday + 3 * hour + 1);
    ASSERT_TRUE(old.ok()) << old.error().message;
    ASSERT_EQ(old.value().size(), 2U);
    EXPECT_EQ(old.value()[0].id, ids[0]);
    EXPECT_EQ(old.value()[1].id, ids[2]);
    EXPECT_EQ(index_->remove(ids[1]).error().code, ErrorCode::conflict);
    ASSERT_TRUE(index_->remove(ids[0]).ok());
    EXPECT_EQ(index_->remove(ids[0]).error().code, ErrorCode::not_found);
    EXPECT_EQ(index_->keep(1, monday + hour, monday + 2 * hour, "").value(), 1);
    EXPECT_TRUE(index_->remove(ids[1]).ok());
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Recordings, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
