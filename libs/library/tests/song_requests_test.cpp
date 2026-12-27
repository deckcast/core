// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/song_requests.hpp>

#include <deckcast/base/settings_map.hpp>
#include <deckcast/db/changes.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "db_test_util.hpp"
#include "server_env.hpp"

namespace {

using dc::ErrorCode;
using dc::s64;
using dc::library::can_change;
using dc::library::RequestAnswer;
using dc::library::RequestId;
using dc::library::RequestLimits;
using dc::library::RequestReply;
using dc::library::RequestState;
using dc::library::RequestStore;
using dc::library::SongRequest;
using Ids = std::vector<RequestId>;

constexpr s64 minute = 60'000;
constexpr s64 start = 1'766'700'000'000;

/// Makes a request of a guest for a track, some minutes after the start.
SongRequest ask(const std::string& guest, s64 track, s64 minutes) {
    SongRequest r;
    r.guest = guest;
    r.name = "Name " + guest;
    r.track = track;
    r.title = "Song " + std::to_string(track);
    r.artist = "Artist";
    r.at_ms = start + minutes * minute;
    return r;
}

/// Runs a test on one back end, with two programs that have the same list open.
class SongRequests : public dc::db::test::BackendTest {
protected:
    /// Names the tables, the children first.
    SongRequests()
        : BackendTest({"song_request_vote", "song_request", "song_request_list", "dc_schema_version",
                       "dc_module_version", "dc_change"}) {}

    /// Opens the two stores. SQLite uses a file, so that both see the same database.
    void SetUp() override {
        config_.file = file_.path();
        BackendTest::SetUp();
        if (!IsSkipped()) {
            store_ = open("floor");
            page_ = open("floor");
            ASSERT_TRUE(store_ && page_);
        }
    }

    /// Opens a list, and fails the test when that fails.
    std::unique_ptr<RequestStore> open(const char* list) const {
        auto store = RequestStore::open(config_, list, "test");
        EXPECT_TRUE(store.ok()) << (store.ok() ? "" : store.error().message);
        return store.ok() ? std::move(store).value() : nullptr;
    }

    /// Sends a request with the default limits, and gives the reply.
    RequestReply send(const SongRequest& r, const RequestLimits& limits = {}) {
        auto reply = page_->request(r, limits);
        EXPECT_TRUE(reply.ok()) << (reply.ok() ? "" : reply.error().message);
        return reply.ok() ? reply.value() : RequestReply{};
    }

    /// Gives the IDs of the open requests in their order.
    Ids order() {
        Ids ids;
        auto open = store_->open_requests();
        EXPECT_TRUE(open.ok()) << (open.ok() ? "" : open.error().message);
        for (const SongRequest& r : open.value()) {
            ids.push_back(r.id);
        }
        return ids;
    }

    std::unique_ptr<RequestStore> store_;  ///< The store of the program.
    std::unique_ptr<RequestStore> page_;   ///< The store of the guest page.

private:
    dc::db::test::TempDatabase file_{"requests"};
};

/// Checks the changes between the states.
TEST(SongRequestRules, States) {
    EXPECT_TRUE(can_change(RequestState::waiting, RequestState::accepted));
    EXPECT_TRUE(can_change(RequestState::waiting, RequestState::played));
    EXPECT_TRUE(can_change(RequestState::declined, RequestState::waiting));
    EXPECT_FALSE(can_change(RequestState::waiting, RequestState::waiting));
    EXPECT_FALSE(can_change(RequestState::played, RequestState::waiting));
    EXPECT_TRUE(is_open(RequestState::accepted));
    EXPECT_FALSE(is_open(RequestState::played));
}

/// Checks that the limits go into the settings and come back.
TEST(SongRequestRules, LimitsInTheSettings) {
    RequestLimits limits;
    dc::SettingsMap map;
    limits.bind(map, "requests");
    limits.songs = 3;
    dc::Settings settings;
    map.save(settings);
    map.reset();
    EXPECT_EQ(limits.songs, 1);
    map.load(settings);
    EXPECT_EQ(limits.songs, 3);
}

/// Checks that all the fields of a request come back.
TEST_P(SongRequests, KeepsAllTheFields) {
    SongRequest r = ask("phone-1", 7, 0);
    r.title = "Där är du";
    r.note = "Für Zoë 🎉";
    const RequestReply reply = send(r);
    EXPECT_EQ(reply.answer, RequestAnswer::added);
    r.id = reply.id;
    r.changed_ms = r.at_ms;
    r.votes = 1;
    auto found = store_->find(reply.id);
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value(), r);
    EXPECT_EQ(store_->find(reply.id + 100).error().code, ErrorCode::not_found);
}

/// Checks the texts that the store refuses.
TEST_P(SongRequests, RefusesBadRequests) {
    const auto refused = [&](const SongRequest& r) {
        auto reply = store_->request(r, {});
        return !reply && reply.error().code == ErrorCode::invalid_argument;
    };
    SongRequest r = ask("", 1, 0);
    EXPECT_TRUE(refused(r));
    r = ask("a", 1, 0);
    r.title.clear();
    EXPECT_TRUE(refused(r));
    r = ask("a", 1, 0);
    r.note.assign(501, 'x');
    EXPECT_TRUE(refused(r));
    EXPECT_FALSE(RequestStore::open(config_, "Not valid").ok());
    EXPECT_FALSE(store_->vote(1, "").ok());
    EXPECT_TRUE(order().empty());
}

/// Checks that a guest waits for the next request, and that a vote does not count.
TEST_P(SongRequests, LimitsTheRequestsOfAGuest) {
    const RequestId first = send(ask("a", 1, 0)).id;
    RequestReply reply = send(ask("a", 2, 5));
    EXPECT_EQ(reply.answer, RequestAnswer::too_many);
    EXPECT_EQ(reply.wait_ms, 10 * minute);
    EXPECT_EQ(send(ask("b", 1, 5)).answer, RequestAnswer::voted);
    EXPECT_EQ(send(ask("b", 1, 6)).answer, RequestAnswer::already);
    EXPECT_EQ(send(ask("a", 1, 6)).answer, RequestAnswer::already);
    EXPECT_EQ(send(ask("b", 2, 6)).answer, RequestAnswer::added);
    EXPECT_EQ(send(ask("a", 3, 15)).answer, RequestAnswer::added);
    EXPECT_EQ(order().front(), first);
    EXPECT_EQ(store_->find(first).value().votes, 2);

    RequestLimits two;
    two.songs = 2;
    reply = send(ask("a", 4, 16), two);
    EXPECT_EQ(reply.answer, RequestAnswer::added);
    EXPECT_EQ(send(ask("a", 5, 17), two).wait_ms, 13 * minute);
    two.songs = 0;
    EXPECT_EQ(send(ask("a", 5, 17), two).answer, RequestAnswer::added);
}

/// Checks that a song comes back only after some time.
TEST_P(SongRequests, ASongComesBackLater) {
    const RequestId played = send(ask("a", 1, 0)).id;
    const RequestId declined = send(ask("b", 2, 0)).id;
    EXPECT_FALSE(store_->track_played(9, start).value());
    EXPECT_FALSE(store_->track_played(0, start).value());
    ASSERT_TRUE(store_->track_played(1, start + 10 * minute).value());
    EXPECT_FALSE(store_->track_played(1, start + 11 * minute).value());
    ASSERT_TRUE(store_->set_state(declined, RequestState::declined, start + 10 * minute).ok());
    EXPECT_TRUE(order().empty());

    RequestReply reply = send(ask("c", 1, 30));
    EXPECT_EQ(reply.answer, RequestAnswer::played_recently);
    EXPECT_EQ(reply.wait_ms, 100 * minute);
    EXPECT_EQ(send(ask("c", 2, 30)).answer, RequestAnswer::declined);
    reply = send(ask("c", 1, 130));
    EXPECT_EQ(reply.answer, RequestAnswer::added);
    EXPECT_NE(reply.id, played);
}

/// Checks a song that is not in the library: its title and artist find it.
TEST_P(SongRequests, SongsWithoutATrack) {
    SongRequest r = ask("a", 0, 0);
    r.title = "Rare song";
    const RequestId id = send(r).id;
    r.guest = "b";
    EXPECT_EQ(send(r).id, id);
    r.guest = "c";
    r.artist = "Other";
    EXPECT_EQ(send(r).answer, RequestAnswer::added);
}

/// Checks the votes and the order of the list.
TEST_P(SongRequests, VotesGiveTheOrder) {
    const RequestId one = send(ask("a", 1, 0)).id;
    const RequestId two = send(ask("b", 2, 1)).id;
    EXPECT_EQ(order(), (Ids{one, two}));
    EXPECT_TRUE(page_->vote(two, "c").value());
    EXPECT_FALSE(page_->vote(two, "c").value());
    EXPECT_EQ(order(), (Ids{two, one}));
    EXPECT_EQ(page_->votes_of("c").value(), (Ids{two}));
    EXPECT_TRUE(page_->take_back_vote(two, "c").value());
    EXPECT_FALSE(page_->take_back_vote(two, "c").value());
    EXPECT_EQ(order(), (Ids{one, two}));
    EXPECT_TRUE(page_->votes_of("c").value().empty());
    EXPECT_EQ(page_->vote(two + 100, "c").error().code, ErrorCode::not_found);
    ASSERT_TRUE(store_->set_state(two, RequestState::declined, start).ok());
    EXPECT_EQ(page_->vote(two, "c").error().code, ErrorCode::conflict);
}

/// Checks that a played request does not change.
TEST_P(SongRequests, ChangesTheState) {
    const RequestId id = send(ask("a", 1, 0)).id;
    ASSERT_TRUE(store_->set_state(id, RequestState::accepted, start + 1).ok());
    EXPECT_EQ(store_->set_state(id, RequestState::accepted, start + 2).error().code, ErrorCode::conflict);
    EXPECT_EQ(order(), (Ids{id}));
    ASSERT_TRUE(store_->set_state(id, RequestState::played, start + 3).ok());
    EXPECT_EQ(store_->find(id).value().changed_ms, start + 3);
    EXPECT_EQ(store_->set_state(id, RequestState::waiting, start + 4).error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->set_state(id + 100, RequestState::played, start).error().code, ErrorCode::not_found);
}

/// Checks that a closed list takes no requests and no votes.
TEST_P(SongRequests, ClosesTheList) {
    const RequestId id = send(ask("a", 1, 0)).id;
    EXPECT_TRUE(page_->takes_requests().value());
    ASSERT_TRUE(store_->set_takes_requests(false).ok());
    EXPECT_FALSE(page_->takes_requests().value());
    EXPECT_EQ(send(ask("b", 2, 0)).answer, RequestAnswer::closed);
    EXPECT_EQ(page_->vote(id, "b").error().code, ErrorCode::conflict);
    ASSERT_TRUE(store_->set_takes_requests(true).ok());
    EXPECT_EQ(send(ask("b", 2, 0)).answer, RequestAnswer::added);
}

/// Checks that two lists in one database are apart.
TEST_P(SongRequests, ListsAreApart) {
    auto air = open("air");
    ASSERT_TRUE(air);
    EXPECT_NE(air->list_id(), store_->list_id());
    EXPECT_EQ(page_->list_id(), store_->list_id());
    const RequestId id = send(ask("a", 1, 0)).id;
    EXPECT_TRUE(air->open_requests().value().empty());
    EXPECT_EQ(air->find(id).error().code, ErrorCode::not_found);
    EXPECT_EQ(air->vote(id, "b").error().code, ErrorCode::not_found);
    EXPECT_EQ(air->request(ask("a", 1, 0), {}).value().answer, RequestAnswer::added);
    EXPECT_EQ(air->remove_guest("a").value(), 1);
    EXPECT_EQ(order(), (Ids{id}));
    EXPECT_EQ(store_->find(id).value().votes, 1);
}

/// Checks that the names of the guests go away.
TEST_P(SongRequests, RemovesPersonalData) {
    const RequestId one = send(ask("a", 1, 0)).id;
    const RequestId two = send(ask("b", 2, 10)).id;
    ASSERT_TRUE(page_->vote(two, "a").value());
    EXPECT_EQ(store_->requests_since(start + minute).value().size(), 1U);
    EXPECT_EQ(store_->remove_guest("a").value(), 1);
    EXPECT_EQ(store_->remove_guest("a").value(), 0);
    EXPECT_EQ(order(), (Ids{two}));
    EXPECT_EQ(store_->find(one).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->find(two).value().votes, 1);
    EXPECT_EQ(store_->remove_before(start + 10 * minute).value(), 0);
    EXPECT_EQ(store_->remove_before(start + 11 * minute).value(), 1);
    EXPECT_TRUE(store_->requests_since(0).value().empty());
}

/// Checks that each action records one change, and that an action with no effect records none.
TEST_P(SongRequests, RecordsChanges) {
    dc::db::ChangeReader reader(dc::db::latest_change_id(store_->connection()).value());
    const auto changes = [&] {
        auto batch = reader.poll(store_->connection());
        EXPECT_TRUE(batch.ok());
        return std::move(batch).value().changes;
    };
    const RequestId id = send(ask("a", 1, 0)).id;
    auto log = changes();
    ASSERT_EQ(log.size(), 1U);
    EXPECT_EQ(log[0].module, dc::library::request_module);
    EXPECT_EQ(log[0].entity, "requests");
    EXPECT_EQ(log[0].entity_id, store_->list_id());
    EXPECT_EQ(send(ask("a", 2, 1)).answer, RequestAnswer::too_many);
    EXPECT_FALSE(page_->vote(id, "a").value());
    EXPECT_FALSE(store_->track_played(5, start).value());
    EXPECT_TRUE(changes().empty());
}

/// Checks that two phones at the same time make one request with two votes, and that a guest has one vote.
TEST_P(SongRequests, TwoPhonesAtTheSameTime) {
    for (s64 track = 1; track <= 10; ++track) {
        const RequestLimits none{.songs = 0};
        const auto added = [&](RequestStore& s) {
            auto reply = s.request(ask(&s == store_.get() ? "a" : "b", track, 0), none);
            EXPECT_TRUE(reply.ok()) << reply.error().message;
            return reply.ok() && reply.value().answer == RequestAnswer::added;
        };
        EXPECT_EQ(dc::db::test::count_winners(*store_, *page_, added), 1);
        const auto open = store_->open_requests().value();
        ASSERT_EQ(open.size(), static_cast<dc::usize>(track));
        const RequestId newest =
            std::max_element(open.begin(), open.end(), [](const auto& a, const auto& b) { return a.id < b.id; })->id;
        EXPECT_EQ(store_->find(newest).value().votes, 2);
        const auto voted = [&](RequestStore& s) { return s.vote(newest, "c").value_or(false); };
        EXPECT_EQ(dc::db::test::count_winners(*store_, *page_, voted), 1);
        EXPECT_EQ(store_->find(newest).value().votes, 3);
    }
}

INSTANTIATE_TEST_SUITE_P(AllBackends, SongRequests, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
