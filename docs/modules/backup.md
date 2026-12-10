# dc_backup

`dc_backup` is layer 3 of core. It has the parts of the backups of asset storage phase A6 (spec section 17) that Keep uses: backup schedules with time zones, the retention of database archives, the encryption of archives, the asset backup, the backup plans and runs, and the restore of a database. It uses `dc_base`, `dc_db` and `dc_assets`, OpenSSL 3 (only its crypto library) and nlohmann/json. `dc_db` makes the archives themselves (see [db-archive.md](db-archive.md)).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/backup/schedule.hpp` | `CronSchedule`, `parse_cron`, `TimeZone`, `next_run_ms` and `has_time_zone_database` |
| `deckcast/backup/retention.hpp` | `RetentionPolicy`, `parse_retention`, `retention_json`, `archives_to_keep` and `deleted_asset_expired` |
| `deckcast/backup/encrypt.hpp` | `BackupKey`, `make_key_file`, `read_key_file`, `encrypt_file`, `decrypt_file` and `encrypted_key_id` |
| `deckcast/backup/assets.hpp` | `BackupSelection`, `parse_selection`, `select_backup_files`, `run_asset_backup`, `verify_backup_sample` and `clean_backup` |
| `deckcast/backup/plans.hpp` | `BackupPlan`, `BackupRun`, `migrate_plans`, `plans_schema`, the plan functions, `due_plans`, `start_run`, `finish_run` and `list_runs` |
| `deckcast/backup/runner.hpp` | `PlanRunOptions`, `PlanRunReport`, `run_backup_plan`, `run_plan_now`, `list_archives` and `restore_database` |

## Schedules

`parse_cron()` reads a cron expression with five fields: minute, hour, day of month, month and day of week. Each field is `*`, a number, a range `a-b`, a step `*/s` or `a-b/s`, or a list of these with `,`. Months can be `JAN` to `DEC`, and days of the week `SUN` to `SAT`. Day 0 and day 7 are Sunday. When the day of month and the day of week are both not `*`, a day matches when it matches one of them (as in Vixie cron). The macros `@hourly`, `@daily`, `@weekly`, `@monthly` and `@yearly` are also accepted.

Examples: `30 2 * * *` is each day at 02:30. `0 4 * * SUN` is each Sunday at 04:00. `0 3 1 * *` is the first day of each month at 03:00.

`TimeZone::find()` takes `UTC`, a fixed offset such as `+02:00`, or an IANA name such as `Europe/London`. IANA names need the time zone database of the C++ library (`std::chrono::locate_zone`). CMake checks for it (`DC_HAVE_TZDB`). GCC 13 and later, and MSVC, have it. When a standard library does not have it, `has_time_zone_database()` is false, and only UTC and fixed offsets are available.

`next_run_ms(schedule, zone, after_ms)` gives the first run after a time:

- A local time that does not exist, on the day that the clocks go forward, runs at the first valid minute after the gap. For example, in `Europe/London` on 28 March 2027, a plan for 01:30 runs at 02:00 BST.
- A local time that occurs two times, on the day that the clocks go back, runs one time, at its first occurrence.
- A schedule that matches no time in the next 8 years (for example `0 0 30 2 *`) gives `not_found`.

## Retention

`RetentionPolicy` has the defaults of the spec: the last 7 daily archives, the last 4 weekly archives, the last 12 monthly archives, and 30 days for the backup replicas of deleted assets. `parse_retention()` reads the `retention` JSON of a plan. A missing field keeps its default.

`archives_to_keep(times, policy, zone)` gives the times of the archives to keep:

| Rule | Archive that it keeps |
| --- | --- |
| Daily | The last archive of each of the newest N days that have archives |
| Weekly | The first archive of each of the newest N weeks (Monday to Sunday) |
| Monthly | The first archive of each of the newest N months |
| Always | The newest archive |

Days, weeks and months are in the time zone of the plan. An archive that one rule keeps is kept. Keep removes the other archives. On a bucket with object lock, Keep does not remove them: the lifecycle rules of the bucket do (spec section 17.2).

`deleted_asset_expired(deleted_ms, now_ms, policy)` tells when the backup replicas of a deleted asset can be removed.

## Encryption

A backup plan with a key file encrypts each archive before it leaves the computer. The encrypted file has the name of the archive with `.enc` at the end (`.dcbak.enc`).

- `make_key_file(path)` makes a key file with 32 random bytes. On POSIX systems, only the owner can read it (mode 600). It never replaces a file: a file that exists gives `conflict`.
- `read_key_file(path)` reads a key file. On POSIX systems, it refuses a key file that the group or other users can read or write.
- Keep a copy of the key file away from the backups. Without the key, nobody can restore the archive.

The algorithm is AES-256-GCM, from the crypto library of OpenSSL 3. Core does not have its own AES.

### Format

| Bytes | Contents |
| --- | --- |
| 0 to 7 | `DCBAKENC` |
| 8 | The format version: 1 |
| 9 | The chunk size as a power of 2: 10 to 24. The default is 20 (1 MiB). |
| 10 to 11 | 0 |
| 12 to 19 | The key ID: the first 8 bytes of SHA-256 of the key |
| 20 to 26 | A random nonce prefix for this file |
| 27 to 31 | 0 |
| 32 to end | The chunks |

Each chunk is the AES-256-GCM encryption of a part of the file, then its 16-byte tag. All chunks have the full chunk size, except the last, which has 0 bytes to the full size. The nonce of a chunk is the nonce prefix (7 bytes), the chunk number (4 bytes, big-endian) and 1 byte: 1 for the last chunk, else 0. The associated data of each chunk is the 32-byte header.

Thus `decrypt_file()` finds these errors, and gives `parse`:

- a changed byte in the header or in a chunk;
- chunks in a different order (the chunk number is in the nonce);
- a file that ends too early, also at the end of a chunk (the last chunk has its own flag).

A different key gives `invalid_argument`, because the key ID is different. The output goes to `<file>.part`, and is renamed only when all chunks are correct. On an error, the part file is removed.

## Asset backup

The target of an asset backup is a storage with the purpose `backup` (`purpose_backup`). It can be of each kind. A different target gives `invalid_argument`. The cache policy never removes a replica of a backup storage, because a backup storage is not a cache.

`parse_selection()` reads the `selection` JSON of a plan:

```json
{ "kinds": ["audio", "video"], "archived": true, "storages": ["<storage uuid>"] }
```

| Field | Default | Rule |
| --- | --- | --- |
| `kinds` | all kinds | The asset kinds: `audio`, `video`, `image`, `graphics`, `document`, `data`, `other` |
| `archived` | `false` | Also the archived assets. The active assets are always selected. Deleted assets are never selected. |
| `storages` | all storages | Only the files with a present replica on one of these storages, by UUID |

`run_asset_backup(store, target, selection, host, options)`:

1. `select_backup_files()` gives the files of the selected assets.
2. `plan_copies()` with `CopyPath::source` makes a pending replica for each file that has no present replica on the target. The key of a backup replica is the relative path of its source. When that path is in use, the replica gets the asset form `<asset uuid>/...`.
3. `run_copies()` copies the files, or `run_object_copies()` for a target of kind `object` (`AssetBackupOptions::object` must be set). Each copy checks the hash.

The report has the selected, already present, copied and failed files, the bytes, and the files with no source. A failed copy does not stop the run; the next run tries again.

`verify_backup_sample(store, target, host, options)` reads a sample of the present backup replicas and compares their hashes (spec 17.4, item 5). The sample is 1 % of the replicas, at least 100 (or all, when there are fewer). It reads the replicas that were verified longest ago, so that over time each replica is read. A replica with a different hash becomes `corrupt`, and the next run copies it again. A replica on an object storage is read in ranges of 8 MiB.

`clean_backup(store, target, host, policy, now_ms, options)` removes the backup replicas of assets that were deleted more than `deleted_asset_days` ago. The time of the deletion is the last update of the asset. The file (or the object) is removed first, then the row. Thus a failed removal stays in the database, and the next clean-up tries again. For a bucket with object lock, set `CleanOptions::remove_files` to false: then only the rows go, and the lifecycle rules of the bucket remove the objects.

## Plans and runs

`plans.hpp` keeps the backup plans of Keep and their runs in the DeckCast database. The module is `keep.backup`. `migrate_plans()` makes the tables `keep_backup_plan` and `keep_backup_run` on each back end. `plans_schema()` gives the schema for `db::import_archive()` and `db::test_restore()`.

A `BackupPlan` has a name, the parts (`part_database`, `part_assets`, `part_settings`), a target storage, a cron schedule with a time zone, the selection and retention JSON, an optional key file, the settings files, and the restore test flag. `validate_plan()` checks the values. `add_plan()`, `update_plan()`, `find_plan()`, `list_plans()` and `remove_plan()` change and read the plans. `remove_plan()` does not remove the backups on the storage.

Keep runs the plans with these steps:

1. `due_plans(now)` gives the enabled plans whose next run is due and that no host claims. A run that was missed while Keep was stopped is due one time.
2. `start_run(plan, host, now)` claims the plan and adds a run in the state `running`. The claim is one conditional UPDATE, thus only one Keep host gets it. The claim ends after 6 hours when Keep stops during the run.
3. `finish_run(run, now)` writes the result, releases the claim and sets the next run. After a failed run, Keep tries again after 15 minutes, at most 3 times. When the last retry fails, the run has `alert = true`: the station must tell a person. Then the plan waits for the next time of its schedule.

`list_runs()` gives the runs of a plan, the newest first.

## Run a plan

`runner.hpp` runs a plan. `run_plan_now(database, store, plan_id, host, now, options)` does steps 2 and 3 above around `run_backup_plan()`. It gives no value when a different host has the claim.

`run_backup_plan()` runs the parts in this order. A part that fails does not stop the other parts. The report gives the error of each part.

1. Database: export the database to an archive in the work folder, encrypt it when the plan has a key file, and copy it to `deckcast-backup/<plan id>/database/` on the target storage. Then remove the archives that the retention does not keep. Each 30 days, when the plan has the restore test and `PlanRunOptions::test_modules` is not empty, restore the new archive into a temporary SQLite database (spec 17.6, item 3).
2. Settings: copy the settings files of the plan to `deckcast-backup/<plan id>/settings/<yyyymmddThhmmssZ>/`. The retention also removes the old settings folders.
3. Assets: `run_asset_backup()`, then each 7 days `verify_backup_sample()`, then `clean_backup()`.

For a bucket with object lock, set `PlanRunOptions::remove_old` to false. Then the lifecycle rules of the bucket remove the old objects.

`list_archives(store, plan, host)` lists the archives of a plan on its storage, the oldest first. `restore_database(target, archive, modules, key_file)` restores an archive file into an empty database (spec 17.6, item 1). It decrypts an `.enc` archive with the key file first. `keepctl restore-db` uses it with the schemas of all modules, for example `assets_schema()` and `plans_schema()`.

The target storage can be a disk storage or an object storage. The runner uses the storage files of `dc_assets` (see [assets.md](assets.md#storage-files)).

## Benchmarks

`dc_backup_bench` measures the encryption of 16 MiB, `next_run_ms()` of a daily schedule, and `archives_to_keep()` of two years of daily archives. In a Release build on a 2024 x86-64 CPU with AES-NI, the encryption does about 2 GB/s, `next_run_ms()` takes about 0.15 µs, and `archives_to_keep()` of 730 archives takes about 9 µs.

## Tests

- `schedule_test.cpp`: the fields, ranges, steps, lists, names and macros; the expressions that are not valid; a fixed offset; and the changes of the clocks in `Europe/London` (skipped without the time zone database).
- `retention_test.cpp`: the JSON, 400 days of daily archives, the first and the last archive of a period, a time zone, and the deleted assets.
- `assets_test.cpp` (on each back end, as the `dc_assets` tests): the selection JSON and filters; a run, a second run, a corrupt backup replica that the sample check finds and the next run copies again; the clean-up after the retention days; and a backup to an object storage in memory, with the sample check and a clean-up that keeps the objects.
- `plans_test.cpp` (on each back end): the values of a plan; add, change and remove; the due plans, the claim of one host, the end of a claim, and the next run; a missed run, the retries and the alert.
- `runner_test.cpp` (on each back end): the archive names; a run with all parts and a restore of the archive (the restore only on SQLite); the retention of the archives and settings folders; without removal; and a target that is not a backup storage, a missing key file, a missing settings file and a cancelled run.
- `encrypt_test.cpp`: files of each size around the chunk size, the random nonce, a wrong key, changed bytes, a lost chunk, a short file, chunks in a different order, and the key files.

## Build

vcpkg installs OpenSSL. Without vcpkg, the build uses the OpenSSL of the system (`libssl-dev` on Debian and Ubuntu, `libssl-dev:i386` for the 32-bit build). OpenSSL 3 has the Apache-2.0 licence.
