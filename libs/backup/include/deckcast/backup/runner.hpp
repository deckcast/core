// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The run of a backup plan by Keep (asset storage spec, sections 17.3 to 17.6): the database
/// archive (encrypted when the plan has a key file) on the backup storage with its retention, the
/// asset backup with its weekly sample check and its clean-up, the settings files, the monthly
/// restore test, and the restore of an archive.

#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/storage_files.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/backup/assets.hpp>
#include <deckcast/backup/plans.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/db/archive.hpp>
#include <deckcast/db/connection.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::assets {
class ObjectAccess;
}  // namespace dc::assets

namespace dc::backup {

/// The folder of the backups of all plans on a backup storage.
inline constexpr std::string_view backup_folder = "deckcast-backup";

/// The time between two sample checks of the backup replicas of a plan: 7 days.
inline constexpr std::int64_t sample_interval_ms = 7LL * 24 * 3600 * 1000;

/// The time between two restore tests of a plan: 30 days.
inline constexpr std::int64_t restore_test_interval_ms = 30LL * 24 * 3600 * 1000;

/// Gives the folder of the database archives of a plan: "deckcast-backup/<plan id>/database".
[[nodiscard]] std::string archive_folder(std::int64_t plan_id);

/// Gives the folder of the settings files of a plan at a time:
/// "deckcast-backup/<plan id>/settings/<yyyymmddThhmmssZ>".
[[nodiscard]] std::string settings_folder(std::int64_t plan_id, std::int64_t time_ms);

/// Reads the time from the name of an archive ("deckcast-db-<host>-<yyyymmddThhmmssZ>.dcbak", with or
/// without ".enc"), in milliseconds since 1970. A name of a different form gives no value.
[[nodiscard]] std::optional<std::int64_t> archive_time_ms(std::string_view name);

/// The settings of run_backup_plan().
struct PlanRunOptions {
    std::string host_name;                  ///< The name of the Keep computer, for the archive name.
    std::filesystem::path work_dir;         ///< A folder for the archive before the copy. Empty: the temporary folder.
    assets::ObjectAccess* object{nullptr};  ///< The object access of the host. Needed for an object storage.
    assets::CopyOptions copy;               ///< The settings of each copy, with progress and cancel.
    /// Remove the archives that the retention does not keep, and the backup replicas of deleted assets.
    /// Set it to false for a bucket with object lock: the lifecycle rules of the bucket remove them.
    bool remove_old{true};
    /// The schemas of the modules for the restore test (with the SQLite steps). Empty: no restore test.
    std::span<const db::ModuleSchema> test_modules;
};

/// The result of run_backup_plan().
struct PlanRunReport {
    std::string archive;                              ///< The relative path of the archive on the storage, or empty.
    std::int64_t archive_bytes{0};                    ///< The size of the archive file.
    std::vector<std::string> removed;                 ///< The archives and settings folders that the retention removed.
    std::optional<AssetBackupReport> assets;          ///< The asset backup, when the plan has the assets part.
    std::optional<SampleReport> sample;               ///< The sample check, when it was due.
    std::optional<CleanReport> clean;                 ///< The clean-up of the backup replicas of deleted assets.
    std::int64_t settings_files{0};                   ///< The settings files that were copied.
    std::int64_t settings_bytes{0};                   ///< Their bytes.
    std::optional<db::ArchiveManifest> restore_test;  ///< The manifest of the restore test, when it ran.
    std::vector<std::string> errors;                  ///< The parts that failed, with the reason.
    bool cancelled{false};                            ///< True when the cancel flag stopped the run.

    /// Tells if all parts succeeded.
    [[nodiscard]] bool ok() const noexcept { return errors.empty() && !cancelled; }
};

/// Runs all parts of a plan once, in the order database, settings, assets. A part that fails does
/// not stop the other parts; the report gives its error. The database part exports `database` to an
/// archive in the work folder, encrypts it when the plan has a key file, copies it to the target
/// storage, and removes the archives that the retention does not keep. The restore test runs on the
/// new archive when the plan has it, test_modules is not empty, and the last test was 30 days ago or
/// more. The assets part runs run_asset_backup(), then the sample check when the last one was 7 days
/// ago or more, then the clean-up. The target must be an asset storage with the purpose backup.
[[nodiscard]] Result<PlanRunReport> run_backup_plan(db::Connection& database, assets::AssetStore& store,
                                                    const BackupPlan& plan, assets::HostId host, std::int64_t now_ms,
                                                    const PlanRunOptions& options = {});

/// Runs a plan as Keep does: start_run() claims the plan, run_backup_plan() runs it, and
/// finish_run() records it with the next run. Gives no value when a different host has the claim.
/// `database` is the DeckCast database: the plans, the asset store and the export use it.
[[nodiscard]] Result<std::optional<BackupRun>> run_plan_now(db::Connection& database, assets::AssetStore& store,
                                                            std::int64_t plan_id, assets::HostId host,
                                                            std::int64_t now_ms, const PlanRunOptions& options = {});

/// One database archive of a plan on its backup storage.
struct ArchiveEntry {
    std::string rel_path;     ///< The relative path on the storage.
    std::int64_t time_ms{0};  ///< The time from the name.
    std::int64_t size{0};     ///< The size in bytes.
    bool encrypted{false};    ///< True for an archive that ends with ".enc".
};

/// Lists the database archives of a plan on its backup storage, the oldest first.
[[nodiscard]] Result<std::vector<ArchiveEntry>> list_archives(assets::AssetStore& store, const BackupPlan& plan,
                                                              assets::HostId host,
                                                              assets::ObjectAccess* object = nullptr);

/// Restores an archive file into an empty database (spec 17.6, item 1): decrypts it with the key
/// file when its name ends with ".enc", then runs db::import_archive(). The import refuses a
/// database that has tables. Gives the manifest.
[[nodiscard]] Result<db::ArchiveManifest> restore_database(db::Connection& target, const std::filesystem::path& archive,
                                                           std::span<const db::ModuleSchema> modules,
                                                           const std::filesystem::path& key_file = {});

}  // namespace dc::backup
