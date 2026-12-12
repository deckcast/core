// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/storage_files.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/backup/encrypt.hpp>
#include <deckcast/backup/runner.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "assets_test_util.hpp"
#include "server_env.hpp"

using dc::s64;

namespace {

using dc::ErrorCode;
using namespace dc::backup;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
using dc::assets::test::write_file;

/// 2027-01-04 12:00:00 UTC.
constexpr s64 start_ms = 1799020800000 + 12LL * 3600 * 1000;
constexpr s64 day_ms = 24LL * 3600 * 1000;

/// Gives the content of a file.
std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Runs the plan runner tests on each back end: a NAS with the library, a backup drive, a key file
/// and two settings files.
class Runner : public dc::assets::test::BackendTest {
protected:
    /// Opens the store with an online NAS and backup drive, makes the plan tables and a key file.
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
        ASSERT_TRUE(migrate_plans(db).ok());
        host_ = add_host(*store_, "Keep");
        nas_ = add_storage(*store_, "NAS", dc::assets::StorageKind::network, dc::assets::purpose_library, 10);
        backup_ = add_storage(*store_, "Backup drive", dc::assets::StorageKind::removable, dc::assets::purpose_backup,
                              200, host_);
        for (auto [storage, folder] : {std::pair{nas_, &nas_root_}, {backup_, &backup_root_}}) {
            ASSERT_TRUE(store_->prepare_root(storage, folder->path()).ok());
            ASSERT_TRUE(store_->set_mount(dc::assets::Mount{host_, storage, folder->utf8()}).ok());
        }
        ASSERT_TRUE(store_->check_mounts(host_).ok());
        write_file(nas_root_.path(), "music/a.flac", "audio a");
        dc::assets::ScanOptions scan;
        scan.register_new = true;
        scan.hash = true;
        ASSERT_TRUE(dc::assets::scan_storage(*store_, nas_, host_, scan).ok());
        ASSERT_TRUE(make_key_file(keys_.path() / "backup.key").ok());
        write_file(settings_.path(), "keep/settings.json", R"({"keep": 1})");
        write_file(settings_.path(), "station/settings.json", R"({"station": 1})");
        options_.host_name = "keep-1";
        options_.work_dir = work_.path();
        if (GetParam() == dc::db::Backend::sqlite) {
            modules_ = {dc::assets::assets_schema(dc::db::Backend::sqlite), plans_schema(dc::db::Backend::sqlite)};
            options_.test_modules = modules_;
        }
    }

    /// Gives a plan with all parts, encrypted, each day at 02:30 UTC.
    BackupPlan full_plan() const {
        BackupPlan p;
        p.name = "Nightly to the drive";
        p.parts = part_database | part_assets | part_settings;
        p.target_storage_id = backup_;
        p.schedule = "30 2 * * *";
        p.key_file = dc::path_to_utf8(keys_.path() / "backup.key");
        p.settings_files = {dc::path_to_utf8(settings_.path() / "keep" / "settings.json"),
                            dc::path_to_utf8(settings_.path() / "station" / "settings.json")};
        p.restore_test = true;
        return p;
    }

    std::unique_ptr<dc::assets::AssetStore> store_;  ///< The store and its database.
    dc::assets::HostId host_{0};                     ///< The Keep host.
    dc::assets::StorageId nas_{0};                   ///< The NAS.
    dc::assets::StorageId backup_{0};                ///< The backup drive.
    TempFolder nas_root_;                            ///< The root of the NAS.
    TempFolder backup_root_;                         ///< The root of the backup drive.
    TempFolder keys_;                                ///< The folder of the key file.
    TempFolder settings_;                            ///< The settings files.
    TempFolder work_;                                ///< The work folder.
    std::vector<dc::db::ModuleSchema> modules_;      ///< The SQLite schemas for the restore test.
    PlanRunOptions options_;                         ///< The run options.
};

/// Checks the names of the folders and the times of the archive names.
TEST(RunnerNames, Archives) {
    EXPECT_EQ(archive_folder(3), "deckcast-backup/3/database");
    EXPECT_EQ(settings_folder(3, start_ms), "deckcast-backup/3/settings/20270104T120000Z");
    const auto name = dc::db::archive_file_name("keep-1", start_ms);
    EXPECT_EQ(archive_time_ms(name), start_ms);
    EXPECT_EQ(archive_time_ms("deckcast-backup/3/database/" + name + ".enc"), start_ms);
    EXPECT_FALSE(archive_time_ms(name + ".zip").has_value());
    EXPECT_FALSE(archive_time_ms("notes.txt").has_value());
    EXPECT_FALSE(archive_time_ms("deckcast-db-keep-20271304T120000Z.dcbak").has_value());
}

/// Runs a plan with all parts as Keep does, then restores its encrypted archive.
TEST_P(Runner, RunAndRestore) {
    auto& db = store_->connection();
    const auto id = add_plan(db, full_plan(), start_ms - day_ms);
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto run = run_plan_now(db, *store_, id.value(), host_, start_ms, options_);
    ASSERT_TRUE(run.ok()) << run.error().message;
    ASSERT_TRUE(run.value());
    const auto& r = *run.value();
    EXPECT_EQ(r.state, RunState::succeeded) << r.message;
    EXPECT_EQ(r.host, "keep-1");
    EXPECT_EQ(r.files, 4);  // The archive, two settings files and one asset file.
    EXPECT_GT(r.bytes, 0);
    const std::string archive =
        archive_folder(id.value()) + "/" + dc::db::archive_file_name("keep-1", start_ms) + ".enc";
    EXPECT_EQ(r.archive, archive);
    EXPECT_TRUE(std::filesystem::exists(dc::assets::join_root(backup_root_.utf8(), archive)));
    EXPECT_TRUE(std::filesystem::exists(backup_root_.path() / "music" / "a.flac"));
    const auto settings = backup_root_.path() / dc::path_from_utf8(settings_folder(id.value(), start_ms));
    EXPECT_TRUE(std::filesystem::exists(settings / "settings.json.enc"));
    EXPECT_TRUE(std::filesystem::exists(settings / "2-settings.json.enc"));
    EXPECT_TRUE(std::filesystem::is_empty(work_.path()));
    auto plan = find_plan(db, id.value()).value();
    EXPECT_EQ(plan->last_sample_ms, start_ms);
    EXPECT_EQ(plan->next_run_ms, start_ms - 12LL * 3600 * 1000 + day_ms + 150LL * 60 * 1000);
    if (GetParam() == dc::db::Backend::sqlite) {
        EXPECT_EQ(plan->last_test_ms, start_ms);
        EXPECT_NE(r.message.find("Restore test"), std::string::npos);
    }

    auto archives = list_archives(*store_, *plan, host_);
    ASSERT_TRUE(archives.ok());
    ASSERT_EQ(archives.value().size(), 1U);
    EXPECT_TRUE(archives.value()[0].encrypted);
    EXPECT_EQ(archives.value()[0].time_ms, start_ms);

    // The settings file decrypts to the original.
    ASSERT_TRUE(decrypt_file(settings / "settings.json.enc", work_.path() / "s.json",
                             read_key_file(keys_.path() / "backup.key").value())
                    .ok());
    EXPECT_EQ(read_text(work_.path() / "s.json"), R"({"keep": 1})");

    if (GetParam() != dc::db::Backend::sqlite) {
        return;  // A server database can have the tables of other modules of other tests.
    }
    const auto local = work_.path() / "restore" / "archive.dcbak.enc";
    ASSERT_TRUE(dc::assets::get_storage_file(*store_, host_, backup_, archive, local).ok());
    auto target = dc::db::Connection::open(dc::db::Config{});
    ASSERT_TRUE(target.ok());
    EXPECT_EQ(restore_database(*target.value(), local, modules_).error().code, ErrorCode::invalid_argument);
    auto restored = restore_database(*target.value(), local, modules_, keys_.path() / "backup.key");
    ASSERT_TRUE(restored.ok()) << restored.error().message;
    auto plans = list_plans(*target.value());
    ASSERT_TRUE(plans.ok());
    ASSERT_EQ(plans.value().size(), 1U);
    EXPECT_EQ(plans.value()[0].name, "Nightly to the drive");
    auto rows = target.value()->query("SELECT COUNT(*) FROM asset_replica");
    ASSERT_TRUE(rows.ok());
    EXPECT_GE(std::get<s64>(rows.value().rows[0][0]), 1);
    // A database that has tables is refused.
    EXPECT_EQ(restore_database(*target.value(), local, modules_, keys_.path() / "backup.key").error().code,
              ErrorCode::conflict);
}

/// Runs the database part each day for 12 days: the retention keeps 3 daily archives, and the
/// settings folders with the same rule. With remove_old false, nothing is removed.
TEST_P(Runner, Retention) {
    auto plan = full_plan();
    plan.parts = part_database | part_settings;
    plan.key_file.clear();
    plan.restore_test = false;
    plan.retention = R"({"daily": 3, "weekly": 0, "monthly": 0})";
    plan.id = add_plan(store_->connection(), plan, start_ms).value();
    for (int day = 0; day < 12; ++day) {
        auto report = run_backup_plan(store_->connection(), *store_, plan, host_, start_ms + day * day_ms, options_);
        ASSERT_TRUE(report.ok()) << report.error().message;
        EXPECT_TRUE(report.value().ok()) << report.value().errors.front();
        EXPECT_FALSE(report.value().archive.ends_with(".enc"));
    }
    auto archives = list_archives(*store_, plan, host_);
    ASSERT_TRUE(archives.ok());
    ASSERT_EQ(archives.value().size(), 3U);
    EXPECT_EQ(archives.value()[0].time_ms, start_ms + 9 * day_ms);
    EXPECT_EQ(archives.value()[2].time_ms, start_ms + 11 * day_ms);
    auto files = dc::assets::list_storage_files(
        *store_, host_, backup_, std::string(backup_folder) + "/" + std::to_string(plan.id) + "/settings");
    ASSERT_TRUE(files.ok());
    EXPECT_EQ(files.value().size(), 6U);  // 3 folders of 2 files.

    options_.remove_old = false;
    for (int day = 12; day < 15; ++day) {
        ASSERT_TRUE(
            run_backup_plan(store_->connection(), *store_, plan, host_, start_ms + day * day_ms, options_).ok());
    }
    EXPECT_EQ(list_archives(*store_, plan, host_).value().size(), 6U);
}

/// Checks a target that is not a backup storage, a key file that is missing, a settings file that is
/// missing, and a cancelled run.
TEST_P(Runner, Failures) {
    auto& db = store_->connection();
    auto plan = full_plan();
    plan.target_storage_id = nas_;
    EXPECT_EQ(run_backup_plan(db, *store_, plan, host_, start_ms, options_).error().code, ErrorCode::invalid_argument);
    plan.target_storage_id = backup_;
    plan.key_file = dc::path_to_utf8(keys_.path() / "none.key");
    EXPECT_FALSE(run_backup_plan(db, *store_, plan, host_, start_ms, options_).ok());

    plan = full_plan();
    plan.settings_files.push_back(dc::path_to_utf8(settings_.path() / "none.json"));
    plan.id = add_plan(db, plan, start_ms).value();
    auto run = run_plan_now(db, *store_, plan.id, host_, start_ms, options_);
    ASSERT_TRUE(run.ok() && run.value());
    EXPECT_EQ(run.value()->state, RunState::failed);
    EXPECT_NE(run.value()->message.find("none.json"), std::string::npos);
    EXPECT_EQ(find_plan(db, plan.id).value()->attempt, 1);

    std::atomic<bool> cancel{true};
    options_.copy.cancel = &cancel;
    auto stopped = run_plan_now(db, *store_, plan.id, host_, start_ms + day_ms, options_);
    ASSERT_TRUE(stopped.ok() && stopped.value());
    EXPECT_EQ(stopped.value()->state, RunState::cancelled);
    EXPECT_EQ(find_plan(db, plan.id).value()->attempt, 0);
    // A plan that a different host claims does not run.
    ASSERT_TRUE(start_run(db, plan.id, "keep-2", start_ms + 2 * day_ms).value());
    EXPECT_FALSE(run_plan_now(db, *store_, plan.id, host_, start_ms + 2 * day_ms + 1, options_).value());
}

INSTANTIATE_TEST_SUITE_P(Backends, Runner, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
