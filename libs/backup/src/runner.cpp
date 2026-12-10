// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/backup/runner.hpp"

#include <deckcast/backup/encrypt.hpp>
#include <deckcast/backup/retention.hpp>
#include <deckcast/backup/schedule.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <chrono>
#include <map>
#include <random>
#include <set>
#include <system_error>

#include "civil.hpp"

namespace dc::backup {

namespace {

constexpr std::int64_t kDayMs = 24LL * 3600 * 1000;

/// Gives a number as decimal digits, with zeros in front to the width.
std::string padded(std::int64_t value, std::size_t width) {
    std::string text = std::to_string(value);
    if (text.size() < width) {
        text.insert(0, width - text.size(), '0');
    }
    return text;
}

/// Gives a time as "yyyymmddThhmmssZ" (UTC).
std::string stamp(std::int64_t time_ms) {
    const std::int64_t s = detail::floor_div(time_ms, 1000);
    const std::int64_t day = detail::floor_div(s, 86400);
    const std::int64_t rest = s - day * 86400;
    const auto c = detail::civil_of_day(day);
    return padded(c.year, 4) + padded(c.month, 2) + padded(c.day, 2) + "T" + padded(rest / 3600, 2) +
           padded(rest / 60 % 60, 2) + padded(rest % 60, 2) + "Z";
}

/// Reads "yyyymmddThhmmssZ" at the start of a text. Gives no value for another form.
std::optional<std::int64_t> read_stamp(std::string_view text) {
    if (text.size() < 16 || text[8] != 'T' || text[15] != 'Z') {
        return std::nullopt;
    }
    const auto number = [&](std::size_t at, std::size_t count) -> std::optional<int> {
        int v = 0;
        for (std::size_t i = at; i < at + count; ++i) {
            if (text[i] < '0' || text[i] > '9') {
                return std::nullopt;
            }
            v = v * 10 + (text[i] - '0');
        }
        return v;
    };
    const auto y = number(0, 4);
    const auto mo = number(4, 2);
    const auto d = number(6, 2);
    const auto h = number(9, 2);
    const auto mi = number(11, 2);
    const auto se = number(13, 2);
    if (!y || !mo || !d || !h || !mi || !se || *mo < 1 || *mo > 12 || *d < 1 || *d > 31 || *h > 23 || *mi > 59 ||
        *se > 60) {
        return std::nullopt;
    }
    const std::int64_t day = detail::day_of_civil(*y, *mo, *d);
    return ((day * 86400) + *h * 3600LL + *mi * 60LL + *se) * 1000;
}

/// Gives the last part of a relative path.
std::string_view file_name_of(std::string_view rel_path) {
    const auto slash = rel_path.rfind('/');
    return slash == std::string_view::npos ? rel_path : rel_path.substr(slash + 1);
}

/// Makes a new work folder, and removes it with its files at the end.
class WorkFolder {
public:
    /// Makes the folder below the base (or the temporary folder).
    explicit WorkFolder(const std::filesystem::path& base) {
        std::random_device device;
        constexpr std::string_view digits = "0123456789abcdef";
        std::string name = "deckcast-backup-";
        for (int i = 0; i < 2; ++i) {
            auto value = device();
            for (int d = 0; d < 8; ++d) {
                name += digits[value & 0xFU];
                value >>= 4U;
            }
        }
        std::error_code ec;
        path_ = (base.empty() ? std::filesystem::temp_directory_path(ec) : base) / name;
        std::filesystem::create_directories(path_, ec);
        ok_ = !ec;
    }
    /// Removes the folder and its files.
    ~WorkFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    WorkFolder(const WorkFolder&) = delete;
    WorkFolder& operator=(const WorkFolder&) = delete;

    /// Gives the path of the folder.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    /// Tells if the folder was made.
    [[nodiscard]] bool ok() const noexcept { return ok_; }

private:
    std::filesystem::path path_;
    bool ok_{false};
};

/// Tells if the cancel flag of the options is set.
bool cancelled(const PlanRunOptions& options) {
    return options.copy.cancel != nullptr && options.copy.cancel->load();
}

/// The values of a plan that the parts use.
struct PlanContext {
    RetentionPolicy retention;
    TimeZone zone{TimeZone::utc()};
    std::optional<BackupKey> key;
};

/// Exports, encrypts and copies the archive, runs the restore test, and removes the old archives.
void database_part(db::Connection& database, assets::AssetStore& store, const BackupPlan& plan, assets::HostId host,
                   std::int64_t now_ms, const PlanRunOptions& options, const PlanContext& context,
                   const WorkFolder& work, PlanRunReport& report) {
    const std::string host_name = options.host_name.empty() ? std::string("keep") : options.host_name;
    std::string name = db::archive_file_name(host_name, now_ms);
    const auto plain = work.path() / path_from_utf8(name);
    db::ExportOptions exported;
    exported.host = host_name;
    exported.now_ms = now_ms;
    if (auto ok = db::export_archive(database, plain, exported); !ok) {
        report.errors.push_back("Database export: " + ok.error().message);
        return;
    }
    auto upload = plain;
    if (context.key) {
        name += std::string(encrypted_extension);
        upload = work.path() / path_from_utf8(name);
        if (auto ok = encrypt_file(plain, upload, *context.key); !ok) {
            report.errors.push_back("Database encryption: " + ok.error().message);
            return;
        }
    }
    const std::string rel = archive_folder(plan.id) + "/" + name;
    auto put = assets::put_storage_file(store, host, plan.target_storage_id, rel, upload, options.object, options.copy);
    if (!put) {
        if (put.error().code == ErrorCode::conflict) {
            report.cancelled = true;
        } else {
            report.errors.push_back("Database archive copy: " + put.error().message);
        }
        return;
    }
    report.archive = rel;
    report.archive_bytes = put.value();

    if (plan.restore_test && !options.test_modules.empty() && now_ms - plan.last_test_ms >= restore_test_interval_ms) {
        auto tested = db::test_restore(plain, options.test_modules);
        if (tested) {
            report.restore_test = std::move(tested).value();
        } else {
            report.errors.push_back("Restore test: " + tested.error().message);
        }
    }

    auto archives = list_archives(store, plan, host, options.object);
    if (!archives) {
        report.errors.push_back("Archive list: " + archives.error().message);
        return;
    }
    std::vector<std::int64_t> times;
    for (const auto& a : archives.value()) {
        times.push_back(a.time_ms);
    }
    const auto keep = archives_to_keep(times, context.retention, context.zone);
    const std::set<std::int64_t> kept(keep.begin(), keep.end());
    for (const auto& a : archives.value()) {
        if (kept.contains(a.time_ms) || a.rel_path == rel || !options.remove_old) {
            continue;
        }
        if (auto removed = assets::remove_storage_file(store, host, plan.target_storage_id, a.rel_path, options.object);
            removed) {
            report.removed.push_back(a.rel_path);
        } else {
            report.errors.push_back("Archive removal: " + removed.error().message);
        }
    }
}

/// Copies each settings file into a new folder of the time, then removes the folders that the
/// retention does not keep.
void settings_part(assets::AssetStore& store, const BackupPlan& plan, assets::HostId host, std::int64_t now_ms,
                   const PlanRunOptions& options, const PlanContext& context, const WorkFolder& work,
                   PlanRunReport& report) {
    const std::string folder = settings_folder(plan.id, now_ms);
    std::set<std::string> names;
    int index = 0;
    for (const auto& file : plan.settings_files) {
        ++index;
        const auto source = path_from_utf8(file);
        std::string name = path_to_utf8(source.filename());
        if (name.empty() || !names.insert(name).second) {
            name = std::to_string(index) + "-" + name;  // Two files with the same name.
            names.insert(name);
        }
        auto upload = source;
        if (context.key) {
            name += std::string(encrypted_extension);
            upload = work.path() / path_from_utf8("settings-" + std::to_string(index) + ".enc");
            if (auto ok = encrypt_file(source, upload, *context.key); !ok) {
                report.errors.push_back("Settings file \"" + file + "\": " + ok.error().message);
                continue;
            }
        }
        auto put = assets::put_storage_file(store, host, plan.target_storage_id, folder + "/" + name, upload,
                                            options.object, options.copy);
        if (!put) {
            if (put.error().code == ErrorCode::conflict) {
                report.cancelled = true;
                return;
            }
            report.errors.push_back("Settings file \"" + file + "\": " + put.error().message);
            continue;
        }
        ++report.settings_files;
        report.settings_bytes += put.value();
    }
    if (!options.remove_old) {
        return;
    }
    const std::string base = std::string(backup_folder) + "/" + std::to_string(plan.id) + "/settings";
    auto files = assets::list_storage_files(store, host, plan.target_storage_id, base, options.object);
    if (!files) {
        report.errors.push_back("Settings list: " + files.error().message);
        return;
    }
    std::map<std::int64_t, std::vector<std::string>> by_time;
    for (const auto& f : files.value()) {
        const std::string_view rest = std::string_view(f.rel_path).substr(base.size() + 1);
        if (const auto t = read_stamp(rest); t && rest.size() > 16 && rest[16] == '/') {
            by_time[*t].push_back(f.rel_path);
        }
    }
    std::vector<std::int64_t> times;
    for (const auto& [t, list] : by_time) {
        times.push_back(t);
    }
    const auto keep = archives_to_keep(times, context.retention, context.zone);
    const std::set<std::int64_t> kept(keep.begin(), keep.end());
    for (const auto& [t, list] : by_time) {
        if (kept.contains(t) || t == now_ms - now_ms % 1000) {
            continue;
        }
        for (const auto& rel : list) {
            if (auto removed = assets::remove_storage_file(store, host, plan.target_storage_id, rel, options.object);
                !removed) {
                report.errors.push_back("Settings removal: " + removed.error().message);
            }
        }
        report.removed.push_back(base + "/" + stamp(t));
    }
}

/// Runs the asset backup, the sample check when it is due, and the clean-up.
void assets_part(assets::AssetStore& store, const BackupPlan& plan, assets::HostId host, std::int64_t now_ms,
                 const PlanRunOptions& options, const PlanContext& context, PlanRunReport& report) {
    auto selection = parse_selection(plan.selection);
    if (!selection) {
        report.errors.push_back("Asset selection: " + selection.error().message);
        return;
    }
    AssetBackupOptions backup;
    backup.copy = options.copy;
    backup.object = options.object;
    auto ran = run_asset_backup(store, plan.target_storage_id, selection.value(), host, backup);
    if (!ran) {
        report.errors.push_back("Asset backup: " + ran.error().message);
        return;
    }
    report.assets = ran.value();
    if (ran.value().cancelled) {
        report.cancelled = true;
        return;
    }
    if (ran.value().failed > 0) {
        report.errors.push_back("Asset backup: " + std::to_string(ran.value().failed) + " files failed" +
                                (ran.value().errors.empty() ? std::string{} : ": " + ran.value().errors.front()));
    }
    if (now_ms - plan.last_sample_ms >= sample_interval_ms) {
        SampleOptions sample;
        sample.object = options.object;
        auto checked = verify_backup_sample(store, plan.target_storage_id, host, sample);
        if (checked) {
            report.sample = checked.value();
        } else {
            report.errors.push_back("Sample check: " + checked.error().message);
        }
    }
    CleanOptions clean;
    clean.remove_files = options.remove_old;
    clean.object = options.object;
    auto cleaned = clean_backup(store, plan.target_storage_id, host, context.retention, now_ms, clean);
    if (cleaned) {
        report.clean = cleaned.value();
    } else {
        report.errors.push_back("Clean-up: " + cleaned.error().message);
    }
}

/// Makes the message of a run from its report.
std::string run_message(const PlanRunReport& r) {
    std::string out;
    const auto add = [&out](const std::string& text) { out += (out.empty() ? "" : " ") + text; };
    if (!r.archive.empty()) {
        add("Archive " + r.archive + " (" + std::to_string(r.archive_bytes) + " bytes).");
    }
    if (r.settings_files > 0) {
        add(std::to_string(r.settings_files) + " settings files.");
    }
    if (r.assets) {
        add(std::to_string(r.assets->copied) + " asset files copied, " + std::to_string(r.assets->already) +
            " already present.");
    }
    if (r.sample) {
        add("Sample check: " + std::to_string(r.sample->checked) + " read, " + std::to_string(r.sample->corrupt) +
            " corrupt.");
    }
    if (r.restore_test) {
        add("Restore test: " + std::to_string(r.restore_test->tables.size()) + " tables.");
    }
    if (!r.removed.empty()) {
        add(std::to_string(r.removed.size()) + " old backups removed.");
    }
    for (const auto& e : r.errors) {
        add(e + ".");
    }
    if (r.cancelled) {
        add("Cancelled.");
    }
    return out;
}

}  // namespace

/// Puts the plan ID below the backup folder.
std::string archive_folder(std::int64_t plan_id) {
    return std::string(backup_folder) + "/" + std::to_string(plan_id) + "/database";
}

/// Puts the plan ID and the time below the backup folder.
std::string settings_folder(std::int64_t plan_id, std::int64_t time_ms) {
    return std::string(backup_folder) + "/" + std::to_string(plan_id) + "/settings/" + stamp(time_ms);
}

/// Finds ".dcbak" and reads the 16 characters before it.
std::optional<std::int64_t> archive_time_ms(std::string_view name) {
    name = file_name_of(name);
    if (!name.starts_with("deckcast-db-")) {
        return std::nullopt;
    }
    const auto at = name.rfind(db::archive_extension);
    if (at == std::string_view::npos || at < 16 + 12) {
        return std::nullopt;
    }
    const auto rest = name.substr(at + db::archive_extension.size());
    if (!rest.empty() && rest != encrypted_extension) {
        return std::nullopt;
    }
    return read_stamp(name.substr(at - 16, 16));
}

/// Checks the plan and the target, then runs each part of the plan.
Result<PlanRunReport> run_backup_plan(db::Connection& database, assets::AssetStore& store, const BackupPlan& plan,
                                      assets::HostId host, std::int64_t now_ms, const PlanRunOptions& options) {
    if (auto ok = validate_plan(plan); !ok) {
        return ok.error();
    }
    auto target = store.find_storage(plan.target_storage_id);
    if (!target) {
        return target.error();
    }
    if (!target.value()) {
        return fail(ErrorCode::not_found, "The target storage of the backup plan does not exist");
    }
    if ((target.value()->purposes & assets::purpose_backup) == 0) {
        return fail(ErrorCode::invalid_argument, "The target storage of the backup plan is not a backup storage");
    }
    PlanContext context;
    context.retention = parse_retention(plan.retention).value();
    context.zone = TimeZone::find(plan.time_zone).value();
    if (!plan.key_file.empty()) {
        auto key = read_key_file(path_from_utf8(plan.key_file));
        if (!key) {
            return key.error();
        }
        context.key = key.value();
    }
    WorkFolder work(options.work_dir);
    if (!work.ok()) {
        return fail(ErrorCode::io, "Cannot make the work folder of the backup");
    }
    PlanRunReport report;
    if ((plan.parts & part_database) != 0 && !cancelled(options)) {
        database_part(database, store, plan, host, now_ms, options, context, work, report);
    }
    if ((plan.parts & part_settings) != 0 && !cancelled(options) && !report.cancelled) {
        settings_part(store, plan, host, now_ms, options, context, work, report);
    }
    if ((plan.parts & part_assets) != 0 && !cancelled(options) && !report.cancelled) {
        assets_part(store, plan, host, now_ms, options, context, report);
    }
    report.cancelled = report.cancelled || cancelled(options);
    return report;
}

/// Claims the plan, runs it, and records the run.
Result<std::optional<BackupRun>> run_plan_now(db::Connection& database, assets::AssetStore& store, std::int64_t plan_id,
                                              assets::HostId host, std::int64_t now_ms, const PlanRunOptions& options) {
    const std::string host_name = options.host_name.empty() ? std::string("keep") : options.host_name;
    auto started = start_run(database, plan_id, host_name, now_ms);
    if (!started) {
        return started.error();
    }
    if (!started.value()) {
        return std::optional<BackupRun>{};
    }
    auto run = *started.value();
    auto plan = find_plan(database, plan_id);
    if (!plan) {
        return plan.error();
    }
    const auto clock_start = std::chrono::steady_clock::now();
    std::int64_t sample_ms = 0;
    std::int64_t test_ms = 0;
    if (!plan.value()) {
        run.state = RunState::failed;
        run.message = "The backup plan does not exist.";
    } else {
        auto report = run_backup_plan(database, store, *plan.value(), host, now_ms, options);
        if (!report) {
            run.state = RunState::failed;
            run.message = report.error().message;
        } else {
            const auto& r = report.value();
            run.state = r.cancelled ? RunState::cancelled : (r.ok() ? RunState::succeeded : RunState::failed);
            run.archive = r.archive;
            run.files = (r.archive.empty() ? 0 : 1) + r.settings_files + (r.assets ? r.assets->copied : 0);
            run.bytes = r.archive_bytes + r.settings_bytes + (r.assets ? r.assets->bytes : 0);
            run.message = run_message(r);
            sample_ms = r.sample ? now_ms : 0;
            test_ms = r.restore_test ? now_ms : 0;
        }
    }
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - clock_start).count();
    auto finished = finish_run(database, run, now_ms + elapsed, sample_ms, test_ms);
    if (!finished) {
        return finished.error();
    }
    return std::optional<BackupRun>{finished.value()};
}

/// Lists the files of the archive folder and reads the time of each name.
Result<std::vector<ArchiveEntry>> list_archives(assets::AssetStore& store, const BackupPlan& plan, assets::HostId host,
                                                assets::ObjectAccess* object) {
    auto files = assets::list_storage_files(store, host, plan.target_storage_id, archive_folder(plan.id), object);
    if (!files) {
        return files.error();
    }
    std::vector<ArchiveEntry> out;
    for (const auto& f : files.value()) {
        const auto t = archive_time_ms(f.rel_path);
        if (!t) {
            continue;
        }
        out.push_back({f.rel_path, *t, f.size, f.rel_path.ends_with(encrypted_extension)});
    }
    std::sort(out.begin(), out.end(), [](const ArchiveEntry& a, const ArchiveEntry& b) {
        return a.time_ms != b.time_ms ? a.time_ms < b.time_ms : a.rel_path < b.rel_path;
    });
    return out;
}

/// Decrypts an encrypted archive to a temporary file, then imports it.
Result<db::ArchiveManifest> restore_database(db::Connection& target, const std::filesystem::path& archive,
                                             std::span<const db::ModuleSchema> modules,
                                             const std::filesystem::path& key_file) {
    if (!path_to_utf8(archive.filename()).ends_with(encrypted_extension)) {
        return db::import_archive(target, archive, modules);
    }
    if (key_file.empty()) {
        return fail(ErrorCode::invalid_argument, "The archive is encrypted: give the key file");
    }
    auto key = read_key_file(key_file);
    if (!key) {
        return key.error();
    }
    WorkFolder work({});
    if (!work.ok()) {
        return fail(ErrorCode::io, "Cannot make the work folder of the restore");
    }
    const auto plain = work.path() / "archive.dcbak";
    if (auto ok = decrypt_file(archive, plain, key.value()); !ok) {
        return ok.error();
    }
    return db::import_archive(target, plain, modules);
}

}  // namespace dc::backup
