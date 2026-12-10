// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/store.hpp>
#include <deckcast/backup/plans.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "assets_test_util.hpp"
#include "server_env.hpp"

namespace {

using dc::ErrorCode;
using namespace dc::backup;  // NOLINT(google-build-using-namespace): the test uses many names.

/// 2027-01-04 00:00:00 UTC, a Monday.
constexpr std::int64_t monday_ms = 1799020800000;
constexpr std::int64_t minute_ms = 60000;
constexpr std::int64_t hour_ms = 60 * minute_ms;

/// Runs the plan tests on each back end, in the database of an asset store.
class Plans : public dc::assets::test::BackendTest {
protected:
    /// Removes the plan tables of an earlier run on a server, opens the store and makes the tables.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store();
        ASSERT_TRUE(store_);
        auto& db = store_->connection();
        if (GetParam() != dc::db::Backend::sqlite) {
            for (const char* table : {"keep_backup_run", "keep_backup_plan"}) {
                ASSERT_TRUE(db.execute(dc::db::test::drop_sql(GetParam(), table)).ok()) << table;
            }
            ASSERT_TRUE(db.run("DELETE FROM dc_module_version WHERE module = ?", {std::string(plans_module)}).ok());
        }
        auto migrated = migrate_plans(db);
        ASSERT_TRUE(migrated.ok()) << migrated.error().message;
        EXPECT_EQ(migrated.value(), 1);
        EXPECT_EQ(migrate_plans(db).value(), 1);
    }

    /// Gives a valid plan of the database part, each day at 02:30 UTC.
    static BackupPlan nightly() {
        BackupPlan p;
        p.name = "Nightly";
        p.parts = part_database | part_assets;
        p.target_storage_id = 7;
        p.schedule = "30 2 * * *";
        p.selection = R"({"kinds": ["audio"]})";
        p.retention = R"({"daily": 3})";
        p.key_file = "/etc/deckcast/backup.key";
        return p;
    }

    std::unique_ptr<dc::assets::AssetStore> store_;  ///< The store and its database.
};

/// Checks the values that validate_plan() refuses.
TEST(PlanValues, Validate) {
    BackupPlan good;
    good.name = "A";
    good.target_storage_id = 1;
    EXPECT_TRUE(validate_plan(good).ok());
    auto bad = good;
    bad.name.clear();
    EXPECT_EQ(validate_plan(bad).error().code, ErrorCode::invalid_argument);
    bad = good;
    bad.parts = 0;
    EXPECT_EQ(validate_plan(bad).error().code, ErrorCode::invalid_argument);
    bad.parts = 8;
    EXPECT_EQ(validate_plan(bad).error().code, ErrorCode::invalid_argument);
    bad = good;
    bad.target_storage_id = 0;
    EXPECT_EQ(validate_plan(bad).error().code, ErrorCode::invalid_argument);
    bad = good;
    bad.schedule = "61 * * * *";
    EXPECT_FALSE(validate_plan(bad).ok());
    bad = good;
    bad.time_zone = "+99:00";
    EXPECT_FALSE(validate_plan(bad).ok());
    bad = good;
    bad.selection = R"({"kinds": ["music"]})";
    EXPECT_FALSE(validate_plan(bad).ok());
    bad = good;
    bad.retention = "[1]";
    EXPECT_FALSE(validate_plan(bad).ok());
    bad = good;
    bad.parts = part_settings;
    EXPECT_EQ(validate_plan(bad).error().code, ErrorCode::invalid_argument);
    bad.settings_files = {"/etc/keep.json"};
    EXPECT_TRUE(validate_plan(bad).ok());
    EXPECT_EQ(to_string(RunState::cancelled), "cancelled");
    EXPECT_EQ(parse_run_state("succeeded"), RunState::succeeded);
    EXPECT_FALSE(parse_run_state("done").has_value());
}

/// Adds, reads, changes and removes plans.
TEST_P(Plans, AddUpdateRemove) {
    auto& db = store_->connection();
    auto plan = nightly();
    plan.settings_files = {"/etc/deckcast/keep.json", "/etc/deckcast/station.json"};
    auto id = add_plan(db, plan, monday_ms);
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto found = find_plan(db, id.value());
    ASSERT_TRUE(found.ok() && found.value());
    const auto& f = *found.value();
    EXPECT_EQ(f.name, "Nightly");
    EXPECT_EQ(f.parts, part_database | part_assets);
    EXPECT_EQ(f.target_storage_id, 7);
    EXPECT_EQ(f.selection, plan.selection);
    EXPECT_EQ(f.retention, plan.retention);
    EXPECT_EQ(f.key_file, plan.key_file);
    EXPECT_EQ(f.settings_files, plan.settings_files);
    EXPECT_EQ(f.next_run_ms, monday_ms + 2 * hour_ms + 30 * minute_ms);
    EXPECT_TRUE(f.enabled);
    EXPECT_FALSE(f.restore_test);

    auto changed = f;
    changed.schedule = "0 4 * * SUN";
    changed.time_zone = "+02:00";
    changed.restore_test = true;
    ASSERT_TRUE(update_plan(db, changed, monday_ms).ok());
    auto again = find_plan(db, id.value()).value();
    ASSERT_TRUE(again);
    // Sunday 2027-01-10 04:00 at +02:00 is 02:00 UTC.
    EXPECT_EQ(again->next_run_ms, monday_ms + 6 * 24 * hour_ms + 2 * hour_ms);
    EXPECT_TRUE(again->restore_test);
    changed.id = 999;
    EXPECT_EQ(update_plan(db, changed, monday_ms).error().code, ErrorCode::not_found);
    EXPECT_EQ(add_plan(db, BackupPlan{}, monday_ms).error().code, ErrorCode::invalid_argument);

    ASSERT_TRUE(add_plan(db, nightly(), monday_ms).ok());
    EXPECT_EQ(list_plans(db).value().size(), 2U);
    ASSERT_TRUE(start_run(db, id.value(), "keep-1", monday_ms).value());
    ASSERT_TRUE(remove_plan(db, id.value()).ok());
    EXPECT_FALSE(find_plan(db, id.value()).value());
    EXPECT_TRUE(list_runs(db, id.value()).value().empty());
    EXPECT_EQ(list_plans(db).value().size(), 1U);
}

/// Checks the due plans, the claim of one host, the end of a claim, and the next run after a
/// good run.
TEST_P(Plans, ClaimAndRun) {
    auto& db = store_->connection();
    const auto id = add_plan(db, nightly(), monday_ms).value();
    auto disabled = nightly();
    disabled.enabled = false;
    ASSERT_TRUE(add_plan(db, disabled, monday_ms).ok());
    const std::int64_t first = monday_ms + 2 * hour_ms + 30 * minute_ms;
    EXPECT_TRUE(due_plans(db, first - 1).value().empty());
    auto due = due_plans(db, first);
    ASSERT_TRUE(due.ok());
    ASSERT_EQ(due.value().size(), 1U);
    EXPECT_EQ(due.value()[0].id, id);

    auto run = start_run(db, id, "keep-1", first, hour_ms);
    ASSERT_TRUE(run.ok()) << run.error().message;
    ASSERT_TRUE(run.value());
    EXPECT_EQ(run.value()->state, RunState::running);
    EXPECT_EQ(run.value()->host, "keep-1");
    // A second host cannot claim the plan, and the plan is not due while it runs.
    EXPECT_FALSE(start_run(db, id, "keep-2", first + minute_ms).value());
    EXPECT_TRUE(due_plans(db, first + minute_ms).value().empty());
    EXPECT_EQ(find_plan(db, id).value()->claim_host, "keep-1");

    auto done = *run.value();
    done.state = RunState::succeeded;
    done.files = 3;
    done.bytes = 4096;
    done.archive = "deckcast-backup/1/database/a.dcbak";
    done.message = "ok";
    auto finished = finish_run(db, done, first + 5 * minute_ms, first + 5 * minute_ms);
    ASSERT_TRUE(finished.ok()) << finished.error().message;
    auto plan = find_plan(db, id).value();
    EXPECT_EQ(plan->next_run_ms, first + 24 * hour_ms);
    EXPECT_EQ(plan->attempt, 0);
    EXPECT_TRUE(plan->claim_host.empty());
    EXPECT_EQ(plan->last_sample_ms, first + 5 * minute_ms);
    EXPECT_EQ(plan->last_test_ms, 0);
    auto runs = list_runs(db, id);
    ASSERT_TRUE(runs.ok());
    ASSERT_EQ(runs.value().size(), 1U);
    EXPECT_EQ(runs.value()[0].state, RunState::succeeded);
    EXPECT_EQ(runs.value()[0].files, 3);
    EXPECT_EQ(runs.value()[0].bytes, 4096);
    EXPECT_EQ(runs.value()[0].archive, done.archive);
    EXPECT_EQ(runs.value()[0].end_ms, first + 5 * minute_ms);

    // A claim that was not released ends at its time: then a different host can claim the plan.
    const std::int64_t second = first + 24 * hour_ms;
    ASSERT_TRUE(start_run(db, id, "keep-1", second, hour_ms).value());
    EXPECT_FALSE(start_run(db, id, "keep-2", second + hour_ms - 1).value());
    auto taken = start_run(db, id, "keep-2", second + hour_ms + 1);
    ASSERT_TRUE(taken.ok() && taken.value());
    EXPECT_EQ(list_runs(db, id).value().size(), 3U);
    EXPECT_EQ(list_runs(db, id, 1).value().size(), 1U);
    EXPECT_EQ(list_runs(db, id, 1).value()[0].host, "keep-2");
}

/// A missed run is due one time; a failed run is retried after 15 minutes, at most 3 times; then the
/// run has an alert and the plan waits for its schedule.
TEST_P(Plans, RetriesAndAlert) {
    auto& db = store_->connection();
    const auto id = add_plan(db, nightly(), monday_ms).value();
    // Keep was stopped for three days: the plan is due one time.
    const std::int64_t late = monday_ms + 3 * 24 * hour_ms + 10 * hour_ms;
    ASSERT_EQ(due_plans(db, late).value().size(), 1U);
    std::int64_t now = late;
    for (int attempt = 1; attempt <= max_retries + 1; ++attempt) {
        auto run = start_run(db, id, "keep-1", now);
        ASSERT_TRUE(run.ok() && run.value()) << attempt;
        EXPECT_EQ(run.value()->attempt, attempt - 1);
        auto failed = *run.value();
        failed.state = RunState::failed;
        failed.message = "The NAS is offline.";
        auto finished = finish_run(db, failed, now + minute_ms);
        ASSERT_TRUE(finished.ok());
        auto plan = find_plan(db, id).value();
        if (attempt <= max_retries) {
            EXPECT_FALSE(finished.value().alert);
            EXPECT_EQ(plan->attempt, attempt);
            EXPECT_EQ(plan->next_run_ms, now + minute_ms + retry_delay_ms);
            now = plan->next_run_ms;
            ASSERT_EQ(due_plans(db, now).value().size(), 1U);
        } else {
            EXPECT_TRUE(finished.value().alert);
            EXPECT_NE(finished.value().message.find("The last retry failed."), std::string::npos);
            EXPECT_EQ(plan->attempt, 0);
            // The next day at 02:30.
            EXPECT_EQ(plan->next_run_ms, monday_ms + 4 * 24 * hour_ms + 2 * hour_ms + 30 * minute_ms);
        }
    }
    EXPECT_EQ(list_runs(db, id).value().size(), 4U);
    EXPECT_TRUE(list_runs(db, id).value().front().alert);
}

INSTANTIATE_TEST_SUITE_P(Backends, Plans, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
