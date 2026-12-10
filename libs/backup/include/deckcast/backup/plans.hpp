// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The backup plans and runs of Keep (asset storage spec, section 17.5): the tables
/// keep_backup_plan and keep_backup_run in the DeckCast database, the plans, the claim of a plan by
/// one Keep server, and the retries of a failed run.

#include <deckcast/base/result.hpp>
#include <deckcast/db/archive.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::backup {

/// The module name of the tables of the backup plans and runs.
inline constexpr std::string_view plans_module = "keep.backup";

/// The parts of a backup (the `parts` flags of a plan).
enum BackupPart : unsigned {
    part_database = 1U,  ///< The portable archive of the database (spec 17.3).
    part_assets = 2U,    ///< The files of the selected assets (spec 17.4).
    part_settings = 4U,  ///< The settings files that the plan names (spec 17.1).
};

/// The time after a failed run before its retry: 15 minutes.
inline constexpr std::int64_t retry_delay_ms = 15LL * 60 * 1000;

/// The number of retries of a failed run.
inline constexpr int max_retries = 3;

/// The time that a claim of a plan lasts when it is not released: 6 hours. A Keep server that stops
/// during a run does not keep the plan longer.
inline constexpr std::int64_t default_claim_ms = 6LL * 3600 * 1000;

/// One backup plan (a row of keep_backup_plan).
struct BackupPlan {
    std::int64_t id{0};                       ///< The ID. 0 for a new plan.
    std::string name;                         ///< A name for people, for example "Nightly to S3".
    unsigned parts{part_database};            ///< The BackupPart flags.
    std::int64_t target_storage_id{0};        ///< The backup storage (an asset storage with the purpose backup).
    std::string schedule{"30 2 * * *"};       ///< A cron expression with five fields (see parse_cron()).
    std::string time_zone{"UTC"};             ///< The time zone of the schedule and the retention.
    std::string selection;                    ///< The asset selection JSON (see parse_selection()).
    std::string retention;                    ///< The retention JSON (see parse_retention()).
    std::string key_file;                     ///< The key file on the Keep host, or empty for no encryption.
    std::vector<std::string> settings_files;  ///< The settings files to copy, with absolute paths on the Keep host.
    bool restore_test{false};                 ///< Test the newest archive each month (spec 17.6, item 3).
    bool enabled{true};                       ///< When false, the plan does not run.
    std::int64_t next_run_ms{0};     ///< The time of the next run. 0 on add_plan() gives the next time of the schedule.
    int attempt{0};                  ///< The failed runs since the last good run (0 to 3).
    std::int64_t last_sample_ms{0};  ///< The time of the last sample check of the backup replicas.
    std::int64_t last_test_ms{0};    ///< The time of the last restore test.
    std::string claim_host;          ///< The Keep host that runs the plan now, or empty.
    std::int64_t claim_until_ms{0};  ///< The end of the claim.
};

/// The state of a run.
enum class RunState {
    running,    ///< The run has not ended.
    succeeded,  ///< All parts of the run succeeded.
    failed,     ///< A part of the run failed.
    cancelled,  ///< The run was stopped.
};

/// Gives the name of a run state: "running", "succeeded", "failed" or "cancelled".
[[nodiscard]] std::string_view to_string(RunState state) noexcept;

/// Reads the name of a run state. An unknown name gives no value.
[[nodiscard]] std::optional<RunState> parse_run_state(std::string_view text) noexcept;

/// One run of a plan (a row of keep_backup_run).
struct BackupRun {
    std::int64_t id{0};                 ///< The ID.
    std::int64_t plan_id{0};            ///< The plan.
    std::string host;                   ///< The Keep host that ran it.
    std::int64_t start_ms{0};           ///< The start time.
    std::int64_t end_ms{0};             ///< The end time, or 0 while it runs.
    RunState state{RunState::running};  ///< The state.
    int attempt{0};                     ///< 0 for a scheduled run, 1 to 3 for a retry.
    std::int64_t files{0};              ///< The files that were copied (archive, asset files and settings files).
    std::int64_t bytes{0};              ///< The bytes that were copied.
    std::string archive;                ///< The relative path of the database archive on the backup storage, or empty.
    std::string message;                ///< What happened, for people.
    bool alert{false};                  ///< True when the last retry failed: the station must alert a person.
};

/// Gives the migration steps of the tables of the plans and runs for a back end.
[[nodiscard]] std::span<const db::Migration> plans_migrations(db::Backend backend) noexcept;

/// Gives the schema of the module for import_archive() and test_restore().
[[nodiscard]] db::ModuleSchema plans_schema(db::Backend backend) noexcept;

/// Makes or updates the tables of the plans and runs.
[[nodiscard]] Result<int> migrate_plans(db::Connection& connection);

/// Checks the values of a plan: the name, the parts, the schedule, the time zone, the selection and
/// the retention JSON. It does not check the target storage. A bad value gives invalid_argument.
[[nodiscard]] Result<void> validate_plan(const BackupPlan& plan);

/// Adds a plan and gives its ID. When next_run_ms is 0, it is the next time of the schedule after
/// now_ms.
[[nodiscard]] Result<std::int64_t> add_plan(db::Connection& connection, BackupPlan plan, std::int64_t now_ms);

/// Changes the values of a plan, but not its claim. When the schedule or the time zone changes, the
/// next run is the next time of the new schedule after now_ms. A plan that does not exist gives
/// not_found.
[[nodiscard]] Result<void> update_plan(db::Connection& connection, const BackupPlan& plan, std::int64_t now_ms);

/// Gives a plan, or no value.
[[nodiscard]] Result<std::optional<BackupPlan>> find_plan(db::Connection& connection, std::int64_t id);

/// Gives all plans, in the order of their IDs.
[[nodiscard]] Result<std::vector<BackupPlan>> list_plans(db::Connection& connection);

/// Removes a plan and its runs. The backups on the target storage stay.
[[nodiscard]] Result<void> remove_plan(db::Connection& connection, std::int64_t id);

/// Gives the enabled plans whose next run is at or before now_ms and that no host claims now. A
/// run that was missed while Keep was stopped is due one time (spec 17.5).
[[nodiscard]] Result<std::vector<BackupPlan>> due_plans(db::Connection& connection, std::int64_t now_ms);

/// Claims a plan for a host and starts a run. Only one host can claim a plan: the claim is one
/// UPDATE of the row of the plan that changes it only when no claim is open. Gives no value when a
/// different host (or an earlier run) has the claim. The claim ends at now_ms + claim_ms, or at
/// finish_run().
[[nodiscard]] Result<std::optional<BackupRun>> start_run(db::Connection& connection, std::int64_t plan_id,
                                                         std::string_view host, std::int64_t now_ms,
                                                         std::int64_t claim_ms = default_claim_ms);

/// Ends a run: writes the state, the counts, the archive and the message, releases the claim and
/// sets the next run of the plan. After a good or a cancelled run, the next run is the next time of
/// the schedule. After a failed run, it is a retry after 15 minutes, at most 3 times. When the last
/// retry fails, the run gets alert = true, and the plan waits for the next time of the schedule.
/// sample_ms and test_ms, when not 0, are the times of a sample check and of a restore test of the
/// run. Gives the run as it was written.
[[nodiscard]] Result<BackupRun> finish_run(db::Connection& connection, BackupRun run, std::int64_t now_ms,
                                           std::int64_t sample_ms = 0, std::int64_t test_ms = 0);

/// Gives the runs of a plan, the newest first, at most `limit`.
[[nodiscard]] Result<std::vector<BackupRun>> list_runs(db::Connection& connection, std::int64_t plan_id,
                                                       std::size_t limit = 100);

}  // namespace dc::backup
