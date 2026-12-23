// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/night_store.hpp>

#include "db_test_util.hpp"
#include "night_test_util.hpp"
#include "server_env.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace {

using namespace dc::venue;
using dc::ErrorCode;
using dc::s64;
using dc::venue::test::at;
using dc::venue::test::minute;

/// Opens a store and stops the test when that fails.
std::unique_ptr<NightStore> open_store(const dc::db::Config& config, const char* origin) {
    auto store = NightStore::open(config, origin);
    EXPECT_TRUE(store.ok()) << (store.ok() ? "" : store.error().message);
    return store.ok() ? std::move(store).value() : nullptr;
}

/// Runs a test on one back end with a sample night: karaoke in Vox, then a DJ set in Floor.
class Nights : public dc::db::test::BackendTest {
protected:
    /// Names the tables, the children first.
    Nights()
        : BackendTest({"venue_handover", "venue_moment", "venue_block", "venue_night", "dc_schema_version",
                       "dc_module_version", "dc_change"}) {}

    /// Opens the store and adds the night.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store(config_, "vox");
        ASSERT_NE(store_, nullptr);
        auto night = store_->add_night(dc::venue::test::sample_night());
        ASSERT_TRUE(night.ok()) << night.error().message;
        night_ = night.value();
        karaoke_ = add_block("vox", 0, 120);
        dj_set_ = add_block("floor", 120, 480);
    }

    /// Adds a block with times in minutes after the start of the night.
    BlockId add_block(const char* app, s64 from, s64 to) {
        NightBlock b = dc::venue::test::block(0, app, from, to, BlockKind::dj_set);
        b.night = night_;
        auto id = store_->add_block(b);
        EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
        return id.ok() ? id.value() : 0;
    }

    /// Adds a moment with its time in minutes after the start of the night.
    MomentId add_moment(s64 minutes) {
        NightMoment m = dc::venue::test::moment(0, "vox", minutes);
        m.night = night_;
        auto id = store_->add_moment(m);
        EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
        return id.ok() ? id.value() : 0;
    }

    /// Requests the handover from the karaoke to the DJ set.
    dc::Result<HandoverId> request(NightStore& store, s64 minutes) {
        Handover h;
        h.night = night_;
        h.from = karaoke_;
        h.to = dj_set_;
        h.first_item = "Night Drive";
        return store.request_handover(h, at(minutes));
    }

    /// Reads the plan and stops the test when that fails.
    NightPlan plan() {
        auto p = store_->plan(night_);
        EXPECT_TRUE(p.ok()) << (p.ok() ? "" : p.error().message);
        return p.ok() ? std::move(p).value() : NightPlan{};
    }

    std::unique_ptr<NightStore> store_;
    NightId night_{0};
    BlockId karaoke_{0};
    BlockId dj_set_{0};
};

/// Checks that all the fields come back from the database.
TEST_P(Nights, KeepsAllFields) {
    NightBlock b = dc::venue::test::block(0, "floor", 480, 500, BlockKind::quiz);
    b.night = night_;
    b.title = "Quiz für alle \xF0\x9F\x8E\xA4";
    b.person = "Zoë";
    ASSERT_TRUE(store_->add_block(b).ok());
    add_moment(30);

    const NightPlan p = plan();
    EXPECT_EQ(p.night.id, night_);
    EXPECT_EQ(p.night.title, "Friday Night");
    EXPECT_EQ(p.night.venue, "The Anchor");
    EXPECT_EQ(p.night.starts_ms, at(0));
    EXPECT_EQ(p.night.ends_ms, at(480));
    ASSERT_EQ(p.blocks.size(), 3U);
    EXPECT_EQ(p.blocks[0].id, karaoke_);
    EXPECT_EQ(p.blocks[2].kind, BlockKind::quiz);
    EXPECT_EQ(p.blocks[2].app, "floor");
    EXPECT_EQ(p.blocks[2].title, b.title);
    EXPECT_EQ(p.blocks[2].person, b.person);
    EXPECT_EQ(p.blocks[2].starts_ms, b.starts_ms);
    EXPECT_EQ(p.blocks[2].ends_ms, b.ends_ms);
    ASSERT_EQ(p.moments.size(), 1U);
    EXPECT_EQ(p.moments[0].kind, MomentKind::message);
    EXPECT_EQ(p.moments[0].at_ms, at(30));
    EXPECT_EQ(p.moments[0].state, MomentState::waiting);
}

/// Checks the changes of the rows, and that a row of a different night is not found.
TEST_P(Nights, ChangesAndRemovesRows) {
    Night n = dc::venue::test::sample_night();
    n.id = night_;
    n.title = "Quiz Night";
    ASSERT_TRUE(store_->update_night(n).ok());
    NightBlock b = plan().blocks[0];
    b.title = "Karaoke";
    ASSERT_TRUE(store_->update_block(b).ok());
    const MomentId moment = add_moment(30);
    NightMoment m = plan().moments[0];
    m.state = MomentState::skipped;
    ASSERT_TRUE(store_->update_moment(m).ok());
    NightPlan p = plan();
    EXPECT_EQ(p.night.title, "Quiz Night");
    EXPECT_EQ(p.blocks[0].title, "Karaoke");
    EXPECT_EQ(p.moments[0].state, MomentState::skipped);

    EXPECT_EQ(store_->remove_block(night_ + 1, karaoke_).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->remove_moment(night_ + 1, moment).error().code, ErrorCode::not_found);
    ASSERT_TRUE(store_->remove_block(night_, karaoke_).ok());
    ASSERT_TRUE(store_->remove_moment(night_, moment).ok());
    p = plan();
    EXPECT_EQ(p.blocks.size(), 1U);
    EXPECT_TRUE(p.moments.empty());
}

/// Checks that a night removes its rows, and the search by time.
TEST_P(Nights, RemovesANightWithItsRows) {
    add_moment(30);
    ASSERT_TRUE(request(*store_, 118).ok());
    EXPECT_EQ(store_->nights(at(479), at(600)).value().size(), 1U);
    EXPECT_TRUE(store_->nights(at(480), at(600)).value().empty());
    EXPECT_TRUE(store_->nights(at(-60), at(0)).value().empty());

    ASSERT_TRUE(store_->remove_night(night_).ok());

    EXPECT_EQ(store_->plan(night_).error().code, ErrorCode::not_found);
    for (const char* table : {"venue_block", "venue_moment", "venue_handover"}) {
        auto s = store_->connection().prepare(std::string("SELECT COUNT(*) FROM ") + table);
        ASSERT_TRUE(s.ok() && s.value()->step().ok());
        EXPECT_EQ(s.value()->column_int(0), 0) << table;
    }
}

/// Checks the refused values.
TEST_P(Nights, RefusesBadValues) {
    Night n = dc::venue::test::sample_night();
    n.ends_ms = n.starts_ms;
    EXPECT_EQ(store_->add_night(n).error().code, ErrorCode::invalid_argument);
    NightBlock b = dc::venue::test::block(0, "vox", 0, 10);
    b.night = night_ + 1;
    EXPECT_EQ(store_->add_block(b).error().code, ErrorCode::not_found);
    b.night = 0;
    EXPECT_EQ(store_->add_block(b).error().code, ErrorCode::not_found);
    b.night = night_;
    b.title.assign(201, 'x');
    EXPECT_EQ(store_->add_block(b).error().code, ErrorCode::invalid_argument);
    b.title.assign(200, 'x');
    EXPECT_TRUE(store_->add_block(b).ok());
}

/// Checks that the rest of the night moves, and that the past stays.
TEST_P(Nights, MovesTheRestOfTheNight) {
    add_moment(30);
    add_moment(130);
    ASSERT_TRUE(store_->move_rest(night_, at(100), 5 * minute).ok());
    NightPlan p = plan();
    EXPECT_EQ(p.blocks[0].starts_ms, at(0));
    EXPECT_EQ(p.blocks[0].ends_ms, at(125));
    EXPECT_EQ(p.blocks[1].starts_ms, at(125));
    EXPECT_EQ(p.blocks[1].ends_ms, at(485));
    EXPECT_EQ(p.moments[0].at_ms, at(30));
    EXPECT_EQ(p.moments[1].at_ms, at(135));

    // Too early for the block that plays: nothing changes.
    EXPECT_EQ(store_->move_rest(night_, at(100), -25 * minute).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(plan().blocks[0].ends_ms, at(125));
    EXPECT_EQ(store_->move_rest(night_ + 1, at(100), minute).error().code, ErrorCode::not_found);
}

/// Checks that a late night moves as one: the late block gets more time, and the block that waits starts later.
TEST_P(Nights, MovesALateNight) {
    ASSERT_TRUE(store_->move_rest(night_, at(127), 10 * minute).ok());
    const NightPlan p = plan();
    EXPECT_EQ(p.blocks[0].ends_ms, at(130));
    EXPECT_EQ(p.blocks[1].starts_ms, at(130));
    EXPECT_EQ(p.blocks[1].ends_ms, at(490));
    EXPECT_EQ(p.late_ms(at(128)), 0);
}

/// Checks a full handover with a late singer: the times of the blocks become the real times.
TEST_P(Nights, HandsTheRoomOver) {
    auto id = request(*store_, 118);
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(plan().open_handover()->first_item, "Night Drive");
    EXPECT_EQ(plan().open_handover()->fade_ms, 8000);
    EXPECT_EQ(request(*store_, 119).error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->remove_block(night_, dj_set_).error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->handover_event(night_, id.value(), HandoverEvent::start, at(119)).error().code,
              ErrorCode::conflict);

    EXPECT_EQ(store_->handover_event(night_, id.value(), HandoverEvent::release, at(124)).value(),
              HandoverState::released);
    EXPECT_EQ(plan().current_block(at(124))->id, karaoke_);
    EXPECT_EQ(store_->handover_event(night_, id.value(), HandoverEvent::start, at(125)).value(), HandoverState::done);

    const NightPlan p = plan();
    EXPECT_EQ(p.current_block(at(125))->id, dj_set_);
    EXPECT_EQ(p.blocks[0].ends_ms, at(125));
    EXPECT_EQ(p.blocks[1].starts_ms, at(125));
    EXPECT_EQ(p.blocks[1].ends_ms, at(480));
    EXPECT_TRUE(p.problems().empty());
    // The handover is closed, so the block can go, and its handover with it.
    ASSERT_TRUE(store_->remove_block(night_, dj_set_).ok());
    EXPECT_TRUE(plan().handovers.empty());
}

/// Checks that a block that is already over keeps its planned length.
TEST_P(Nights, ALateBlockKeepsItsLength) {
    auto id = request(*store_, 118);
    ASSERT_TRUE(id.ok());
    ASSERT_TRUE(store_->handover_event(night_, id.value(), HandoverEvent::take_over, at(490)).ok());
    EXPECT_EQ(plan().blocks[1].starts_ms, at(490));
    EXPECT_EQ(plan().blocks[1].ends_ms, at(490 + 360));
}

/// Checks the refused handovers.
TEST_P(Nights, RefusesBadHandovers) {
    Handover h;
    h.night = night_;
    h.from = karaoke_;
    h.to = karaoke_;
    EXPECT_EQ(store_->request_handover(h, at(1)).error().code, ErrorCode::invalid_argument);
    h.to = dj_set_ + 100;
    EXPECT_EQ(store_->request_handover(h, at(1)).error().code, ErrorCode::not_found);
    h.night = night_ + 1;
    EXPECT_EQ(store_->request_handover(h, at(1)).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->handover_event(night_, 999, HandoverEvent::cancel, at(1)).error().code, ErrorCode::not_found);
}

/// Checks that a moment happens one time.
TEST_P(Nights, AMomentIsClaimedOneTime) {
    const MomentId moment = add_moment(30);
    EXPECT_TRUE(store_->claim_moment(night_, moment).value());
    EXPECT_FALSE(store_->claim_moment(night_, moment).value());
    EXPECT_EQ(store_->claim_moment(night_, moment + 1).error().code, ErrorCode::not_found);
    EXPECT_TRUE(plan().due_moments(at(60), "vox").empty());
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Nights, dc::db::test::all_backends(), dc::db::test::backend_name);

/// Runs a test with two programs at the same time. SQLite uses a file, because a database in memory has one user.
class NightRace : public Nights {
protected:
    /// Gives the configuration with the file for SQLite, then opens the second store.
    void SetUp() override {
        config_.file = file_.path();
        Nights::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        floor_ = open_store(config_, "floor");
        ASSERT_NE(floor_, nullptr);
    }

    /// Runs the function for each program on its own thread, and gives how many of them gave true.
    template <class Function>
    int winners(Function&& function) {
        std::atomic<int> waiting{2};
        const auto start_together = [&] {
            for (--waiting; waiting > 0;) {
                std::this_thread::yield();
            }
        };
        bool vox_won = false;
        bool floor_won = false;
        std::thread vox([&] {
            start_together();
            vox_won = function(*store_);
        });
        std::thread floor([&] {
            start_together();
            floor_won = function(*floor_);
        });
        vox.join();
        floor.join();
        return int{vox_won} + int{floor_won};
    }

    dc::db::test::TempDatabase file_{"venue_race"};
    std::unique_ptr<NightStore> floor_;
};

/// Checks that only one program gets each moment and each handover, also when both ask at the same time.
TEST_P(NightRace, OnlyOneProgramWins) {
    for (int round = 0; round < 20; ++round) {
        const MomentId moment = add_moment(30);
        EXPECT_EQ(winners([&](NightStore& s) { return s.claim_moment(night_, moment).value_or(false); }), 1) << round;
        EXPECT_EQ(winners([&](NightStore& s) { return request(s, 118).ok(); }), 1) << round;
        const NightPlan p = plan();
        ASSERT_NE(p.open_handover(), nullptr);
        const HandoverId open = p.open_handover()->id;
        EXPECT_EQ(winners([&](NightStore& s) {
                      return s.handover_event(night_, open, HandoverEvent::take_over, at(121)).ok();
                  }),
                  1)
            << round;
    }
    EXPECT_EQ(plan().handovers.size(), 20U);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, NightRace, dc::db::test::all_backends(), dc::db::test::backend_name);

/// Checks that Floor and Vox, each with its own connection to one database, see the same night, and that only one of
/// them gets each moment and each handover.
TEST(NightStore, TwoProgramsShareOneNight) {
    const dc::db::test::TempDatabase file("venue_two_programs");
    auto vox = open_store(file.config(), "vox");
    auto floor = open_store(file.config(), "floor");
    ASSERT_TRUE(vox && floor);
    const NightId night = vox->add_night(dc::venue::test::sample_night()).value();
    NightBlock b = dc::venue::test::block(0, "vox", 0, 120, BlockKind::karaoke);
    b.night = night;
    const BlockId karaoke = vox->add_block(b).value();
    dc::db::ChangeReader floor_reader(dc::db::latest_change_id(floor->connection()).value());

    // Vox adds the DJ set. Floor reads one change of this night.
    b = dc::venue::test::block(0, "floor", 120, 480, BlockKind::dj_set);
    b.night = night;
    const BlockId dj_set = vox->add_block(b).value();
    auto batch = floor_reader.poll(floor->connection());
    ASSERT_TRUE(batch.ok()) << batch.error().message;
    ASSERT_EQ(batch.value().changes.size(), 1U);
    EXPECT_EQ(batch.value().changes[0].module, module);
    EXPECT_EQ(batch.value().changes[0].entity, "night");
    EXPECT_EQ(batch.value().changes[0].entity_id, night);
    EXPECT_EQ(batch.value().changes[0].origin, "vox");
    EXPECT_EQ(floor->plan(night).value().blocks.size(), 2U);

    // Both programs see the moment. One gets it.
    NightMoment m = dc::venue::test::moment(0, "", 30);
    m.night = night;
    const MomentId moment = floor->add_moment(m).value();
    EXPECT_TRUE(floor->claim_moment(night, moment).value());
    EXPECT_FALSE(vox->claim_moment(night, moment).value());

    // Both ask for the handover, and Floor takes over while Vox releases.
    Handover h;
    h.night = night;
    h.from = karaoke;
    h.to = dj_set;
    const HandoverId handover = vox->request_handover(h, at(120)).value();
    EXPECT_EQ(floor->request_handover(h, at(120)).error().code, ErrorCode::conflict);
    EXPECT_TRUE(floor->handover_event(night, handover, HandoverEvent::take_over, at(121)).ok());
    EXPECT_EQ(vox->handover_event(night, handover, HandoverEvent::release, at(121)).error().code, ErrorCode::conflict);
    EXPECT_EQ(vox->plan(night).value().current_block(at(121))->app, "floor");
}

/// Checks that a transaction of the caller holds many changes, and that a rollback removes them all.
TEST(NightStore, WorksInATransactionOfTheCaller) {
    auto store = NightStore::open(dc::db::test::open_memory(), "vox");
    ASSERT_TRUE(store.ok()) << store.error().message;
    NightStore& s = *store.value();
    NightId night = 0;
    {
        auto transaction = dc::db::Transaction::begin(s.connection());
        ASSERT_TRUE(transaction.ok());
        night = s.add_night(dc::venue::test::sample_night()).value();
        EXPECT_TRUE(s.plan(night).ok());
    }
    EXPECT_EQ(s.plan(night).error().code, ErrorCode::not_found);
}

/// Checks that an empty connection gives an error.
TEST(NightStore, RefusesNoConnection) {
    EXPECT_EQ(NightStore::open(nullptr).error().code, ErrorCode::invalid_argument);
}

}  // namespace
