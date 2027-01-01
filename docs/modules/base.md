# dc_base

`dc_base` is layer 1 of core. Every other library can use it. Its platform code is the drive list and the time zones, in `src/platform/`, and small parts of the process and folder functions.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/base/about.hpp` | `dc::AboutInfo`: the data of the About box, and `dc::format_about()` and `dc::format_notices()` for command line programs. See [about.md](../about.md) |
| `deckcast/base/result.hpp` | `dc::Error`, `dc::ErrorCode`, `dc::Result<T>`, `dc::fail()` |
| `deckcast/base/log.hpp` | `dc::log`: a thread-safe log with levels and a replaceable sink |
| `deckcast/base/ring_buffer.hpp` | `dc::RingBuffer<T>`: a lock-free queue for one producer thread and one consumer thread |
| `deckcast/base/object_pool.hpp` | `dc::ObjectPool`: lends objects to threads, for example database connections |
| `deckcast/base/cpu.hpp` | `dc::cpu_level()`: the vector instructions of the processor, to select the fastest version of a function |
| `deckcast/base/thread_pool.hpp` | `dc::ThreadPool`: worker threads for background jobs |
| `deckcast/base/background_worker.hpp` | `dc::BackgroundWorker`: a mixin that gives an object one worker thread, a cancel flag and a wait for the user. The pages of the programs use it |
| `deckcast/base/path.hpp` | Conversion between UTF-8 text and `std::filesystem::path`, and `dc::lower_extension()`: the extension of a file in lower case, with its dot |
| `deckcast/base/cancel.hpp` | `dc::is_cancelled()`: tells if the cancel flag of a long task is set. A null flag is never set. All the libraries use it for their cancel flags |
| `deckcast/base/job.hpp` | `dc::JobControl`: the progress and the cancel flag of a long task in one value. `dc::Job<Report>`: the base class of a long task. See [Long tasks](#long-tasks) |
| `deckcast/base/output_files.hpp` | `dc::OutputFiles`: writes the output files of a task under temporary names, and renames them when all the work is complete |
| `deckcast/base/civil.hpp` | `dc::civil`: dates of the Gregorian calendar from day numbers (day 0 is 1970-01-01) and back, `split_seconds()`, `floor_div()` and `iso_date()` ("YYYY-MM-DD"). No time zone or locale. The file systems, the database archives, the importers, the backup plans and the calendar widget use it |
| `deckcast/base/time_zone.hpp` | `dc::TimeZone` and `dc::has_time_zone_database()`: the change between UTC and local time |
| `deckcast/base/repeat_rule.hpp` | `dc::RepeatRule`, `dc::parse_repeat_rule()`, `dc::to_text()` and `dc::repeat_times()`: the repeat rules of a calendar (RRULE) |
| `deckcast/base/cron.hpp` | `dc::CronSchedule`, `dc::parse_cron()` and `dc::next_run_ms()`: cron expressions with five fields. `dc_backup` uses them |
| `deckcast/base/drives.hpp` | `dc::Drive`, `dc::list_drives()`, `dc::DriveWatcher`, `dc::DriveChanges`, `dc::diff_drives()`, `dc::same_drive()`, `dc::drive_of()`, `dc::path_is_within()` and `dc::parse_mountinfo()`. See [Mounted drives](#mounted-drives) |
| `deckcast/base/settings.hpp` | `dc::Settings`: values in a JSON file, with dotted keys |
| `deckcast/base/settings_map.hpp` | `dc::SettingsMap`: connects the variables of a program to their settings keys, with defaults and ranges |
| `deckcast/base/crypto.hpp` | `dc::Sha256`, `dc::sha256()`, `dc::Sha1`, `dc::sha1()`, `dc::hmac_sha256()`, `dc::pbkdf2_sha256()` for the hash of a password or a PIN, `dc::to_hex()`, `dc::to_base64()` and `dc::from_base64()`. `dc_object` uses them for the S3 API, `dc_db` for the database archive, `dc_net` for the MusicBrainz disc ID, and `dc_obs` for the WebSocket handshake and the OBS password. `dc::Sha1` gives the SHA-1 of a large file in parts, for checksum files. Do not use SHA-1 for security. `BM_Sha1` and `BM_Sha256` measure 16 MiB (about 200 and 250 MiB/s). |
| `deckcast/base/hash.hpp` | `dc::Adler32` (RFC 1950), `dc::Crc16` (CRC-16/ARC), `dc::crc16_ccitt()` (CRC-16 with polynomial 1021h: XMODEM and CCITT-FALSE), `dc::Crc32` (CRC-32 of zlib), `dc::Crc32c` (CRC-32C, Castagnoli), `dc::Crc64` (CRC-64/XZ), `dc::Md4` (RFC 1320), `dc::Md5` (RFC 1321), `dc::Ed2k` (the ED2K hash of eDonkey and eMule, from MD4), `dc::Sha224`, `dc::Sha384`, `dc::Sha512` and `dc::Sha512_256` (FIPS 180-4), `dc::Sha3_256` and `dc::Sha3_512` (FIPS 202), `dc::Blake2b` (BLAKE2b-512, RFC 7693, as b2sum), `dc::Blake2s` (BLAKE2s-256, RFC 7693), `dc::Blake3` (BLAKE3, 32 bytes, as b3sum) and `dc::Xxh3` (XXH3-64 and XXH3-128, as xxhsum). Each one calculates in parts, for checksum files of images and other large files. Each one except XXH3 is written from its public specification. XXH3 uses the xxHash library (header only). The tests use the check values of the specifications and digests from reference programs, with input in parts of each size. The `BM_` benchmarks of `crypto_bench.cpp` measure 16 MiB of each one. In a Release build without SIMD: XXH3 about 10 GiB/s, Adler-32 2.1 GiB/s, CRC-32C 1.9 GiB/s, MD4 and ED2K 1.1 GiB/s, BLAKE3 615 MiB/s, BLAKE2b 575 MiB/s, BLAKE2s 480 MiB/s, CRC-16 and CRC-64 450 MiB/s, SHA-512, SHA-384 and SHA-512/256 390 MiB/s, SHA3-256 325 MiB/s, SHA-224 265 MiB/s and SHA3-512 185 MiB/s. |
| `deckcast/base/block_digest.hpp` | `dc::detail::BlockDigest`: the mixin of the block digests (MD4, MD5, SHA-1, SHA-256 and SHA-512). It keeps the partial block, calls the block function of the digest, adds the padding and the length, and gives `update()` for bytes and text and `finish_hex()`. A new digest of this kind gives only its block function and its result |
| `deckcast/base/byte_order.hpp` | `dc::endian`: reads and writes of little-endian and big-endian integers (`le16` to `le64`, `be16` to `be64`, `get_le`, `put_le32`, `append_be` and the others), with a pointer or with a span and an offset. All the libraries use these and do not make their own copies |
| `deckcast/base/mpeg_time.hpp` | `dc::mpeg`: reads and writes of the 33-bit time stamps (PTS and DTS) of MPEG streams (`get_pts` and `put_pts`) |
| `deckcast/base/text.hpp` | `dc::text`: UTF-8 and UTF-16 conversion (`utf16_to_utf8`, `utf16_bytes_to_utf8`, `utf8_to_utf16`, `utf8_to_utf16le` and the others), ASCII case (`ascii_lower`, `ascii_upper`, `same_name_ascii`), `trim()`, `hex_digit_value()`, and `xml_escape()` and `xml_unescape()`. All the libraries use these and do not make their own copies |
| `deckcast/base/text_format.hpp` | `dc::format_size()` ("4.2 MB", or "1.5 MiB" with `SizeUnits::binary`) and `dc::format_duration()` ("3:07"). All the libraries and programs use these and do not make their own copies |
| `deckcast/base/csv.hpp` | `dc::csv_field()`: one field of a CSV file, with quotes when they are necessary. All the libraries use it and do not make their own copies |
| `deckcast/base/report.hpp` | `dc::Report`: a table with a title and totals. `dc::ReportWriter`: the base class of `dc::CsvReportWriter` and `dc::PdfReportWriter`. See [Reports](#reports) |
| `deckcast/base/latin_text.hpp` | `dc::text::to_ascii()` and `dc::text::to_cp1252()`: UTF-8 text for old file formats. A letter loses its accent when the format cannot show it |
| `deckcast/base/word_filter.hpp` | `dc::text::WordFilter` and `dc::text::has_link()`: find blocked words and links in the texts of listeners and guests |
| `deckcast/base/qr_code.hpp` | `dc::QrCode`: makes a QR code for a text of at most 213 bytes, for example the address of the guest page. `dc::ui::QrView` shows it |
| `deckcast/base/process.hpp` | `dc::run_process()`, `dc::ProcessResult` and `dc::ProcessRunner`: run a program of the system with input, and get its exit code and its output in UTF-8. `dc::process_is_elevated()` tells if the process has administrator rights, and `dc::restart_elevated()` starts the program again with the UAC prompt (Windows only). `dc::current_program()` gives the file of the running program. `dc::computer_name()` gives the name of the computer. `dc::shell_quote()` and `dc::desktop_exec_quote()` quote an argument for `sh` and for the `Exec` line of a `.desktop` file. `dc_fs` uses it for chkdsk, diskpart, reg, pkexec and udevadm. Tests give a fake `ProcessRunner` |
| `deckcast/base/file_types.hpp` | `dc::FileTypeSet`: the file types that a program opens. `dc::install_file_types()`, `dc::remove_file_types()` and `dc::file_types_installed()` register them for the user. See [file-types.md](../file-types.md) |
| `deckcast/base/registry.hpp` | Reads and writes of the registry of the user on Windows: `dc::write_user_registry()`, `dc::remove_user_registry_key()`, `dc::remove_user_registry_value()`, `dc::user_registry_key_exists()` and `dc::registry_class_default()`. On other systems the writes fail with `ErrorCode::unsupported` |
| `deckcast/base/clock.hpp` | `dc::monotonic_ns()`: a monotonic clock |
| `deckcast/base/types.hpp` | The short number types `dc::s8` to `dc::s64`, `dc::u8` to `dc::u64`, `dc::usize`, `dc::ssize`, `dc::f32` and `dc::f64` |
| `deckcast/base/file_bytes.hpp` | `dc::read_file_bytes()`, `dc::ReadFileOptions` and `dc::SharedBytes`: read a whole file into memory, with a size limit, progress and a cancel flag. `dc::read_whole_file()` and `dc::read_text_file()` read a small file with one read, and `dc::write_file_atomic()` writes a file through a temporary file and a rename. The libraries use these for their project, settings and data files. See [specs/removable-drives.md](../specs/removable-drives.md) |
| `deckcast/base/byte_range.hpp` | `dc::ByteRange`, `dc::parse_range_header()` and `dc::content_range_value()`: the part of a file that an HTTP request asks for |
| `deckcast/base/folders.hpp` | The settings and data folders of the DeckCast programs, `dc::home_folder()`, `dc::environment_variable()` and `dc::environment_path()`. On Windows they read the wide value, so that a value with characters outside the code page is correct |

## Time zones and repeat times

`TimeZone::find()` takes `UTC`, a fixed offset such as `+02:00`, or an IANA name such as `Europe/London`. `TimeZone::local()` gives the time zone of this computer. `offset_s()`, `to_local_s()` and `to_utc_s()` change between UTC and local time. A local time that does not exist gives the time of the clock change. A local time that occurs two times gives the first one.

IANA names need a source of zones. CMake selects it:

| Source | When |
| --- | --- |
| The C++ library (`std::chrono::locate_zone`) | GCC 13 and later, and MSVC |
| Core Foundation | macOS, when the C++ library has no zones |
| None | Other systems. `has_time_zone_database()` is false, and only UTC and fixed offsets are available |

### Repeat rules

`parse_repeat_rule()` reads the RRULE of RFC 5545 (iCalendar). `repeat_times()` gives the local start times of the events in a time span.

| Rule | Events |
| --- | --- |
| `FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR` | Each work day |
| `FREQ=WEEKLY;INTERVAL=2` | Each second week, on the weekday of the first event |
| `FREQ=MONTHLY;BYDAY=-1SU` | The last Sunday of each month |
| `FREQ=DAILY;UNTIL=20271231` | Each day to the end of 2027 |

- The parts are `FREQ`, `INTERVAL`, `COUNT`, `UNTIL`, `BYMONTH`, `BYMONTHDAY`, `BYDAY`, `BYSETPOS` and `WKST`.
- `FREQ` is `DAILY`, `WEEKLY`, `MONTHLY` or `YEARLY`.
- The parts for hours, minutes, seconds, week numbers and days of the year give `ErrorCode::unsupported`.
- The first event occurs only when it agrees with the rule.
- A month that does not have the day has no event.
- `monthly_weekday_rule()` makes the rule for the weekday of a date in each month, for example the second Tuesday.
- A rule with `COUNT` counts from the first event. Other rules start near the time span, so an old series is as fast as a new one.

### Cron expressions

`parse_cron()` reads a cron expression with five fields: minute, hour, day of month, month and day of week. Each field is `*`, a number, a range `a-b`, a step `*/s` or `a-b/s`, or a list of these with `,`. Months can be `JAN` to `DEC`, and days of the week `SUN` to `SAT`. Day 0 and day 7 are Sunday. When the day of month and the day of week are both not `*`, a day matches when it matches one of them (as in Vixie cron). The macros `@hourly`, `@daily`, `@weekly`, `@monthly` and `@yearly` are also accepted.

Examples: `30 2 * * *` is each day at 02:30. `0 4 * * SUN` is each Sunday at 04:00. `0 3 1 * *` is the first day of each month at 03:00.

`next_run_ms(schedule, zone, after_ms)` gives the first run after a time:

- A local time that does not exist, on the day that the clocks go forward, runs at the first valid minute after the gap. For example, in `Europe/London` on 28 March 2027, a task for 01:30 runs at 02:00 BST.
- A local time that occurs two times, on the day that the clocks go back, runs one time, at its first occurrence.
- A schedule that matches no time in the next 8 years (for example `0 0 30 2 *`) gives `not_found`.

## Real-time use

These parts are safe on the audio thread:

- `dc::RingBuffer<T>`: `push`, `pop`, `read`, `write`, `size` and `free_space`. Make the buffer before real-time use, because the constructor allocates.
- `dc::monotonic_ns()`

Do not use these parts on the audio thread, because they lock or allocate:

- `dc::log`
- `dc::ThreadPool::submit` and `dc::ObjectPool`
- `dc::Settings`
- `dc::list_drives()` and `dc::DriveWatcher`

## Errors

Functions that can fail in normal use return `dc::Result<T>`. Check `ok()` before you call `value()`.

```cpp
auto settings = dc::Settings::load(file);
if (!settings.ok()) {
    dc::log::warning(settings.error().message);
}
```

`dc::ErrorCode` tells the kind of failure: `invalid_argument`, `not_found`, `io`, `parse`, `unsupported`, `conflict` or `internal`. `conflict` means that a constraint or a lock stopped the operation, for example a duplicate key in a database. A retry can succeed.

## Long tasks

A long task derives from `dc::Job<Report>` and gives one function, `execute()`. The base class does the remaining work:

1. It stops a job that is cancelled before it starts.
2. It gives the output files their names when `execute()` succeeds. It removes them when `execute()` fails.
3. It reports a progress of 1 at the end.

```cpp
class CopyJob final : public dc::Job<CopyReport> {
    dc::Result<CopyReport> execute(const dc::JobControl& control) override {
        auto part = outputs().add(output_, overwrite_);  // The temporary path.
        if (!part.ok()) {
            return part.error();
        }
        auto copied = copy_blocks(part.value(), control.part(0.0, 0.8, "Writing"));
        ...
    }
};
```

- Give `JobControl` to each function of the task. `part()` maps the progress of a function into a range of the job, so the function always reports 0 to 1.
- Call `control.check()` for each block. It fails with `conflict` after a cancel.
- `progress_function()` and `cancel_flag()` connect a `JobControl` to the core functions that take these two values as separate parameters.
- `fraction_control()` makes a `JobControl` from a function that takes only the fraction.
- Close each output file before `execute()` returns, because Windows does not rename an open file.
- A job has no thread. A window runs it on a worker thread, and a command-line program runs it on its main thread.
- The check and the report of a block cost about 4 ns (`BM_JobControlBlock`). Report the progress for each block of data, not for each sample or byte.

## Settings keys

A key is a path of names with dots between them, for example `audio.buffer_ms`. An empty key, or a key with an empty name, is not valid. `set` makes missing parent objects. `get_*` gives the fallback when the key is missing or the value has a different type.

## Settings map

`dc::SettingsMap` keeps the key, the default and the range of each setting in one table. Load, save and reset use the same table.

```cpp
constexpr dc::SettingName<Curve> kCurves[] = {{"cut", Curve::cut}, {"smooth", Curve::smooth}};

dc::SettingsMap map;
map.bind("rip.online", settings.online)
    .bind("rip.read_offset", settings.read_offset, {-5880, 5880})
    .bind("fade.curve", settings.curve, kCurves);
map.load(file);
```

The value of a variable when you bind it is its default. A missing value, a value of a different type, a value outside the range and an unknown name give the default. `save()` does not change the keys that the map does not have. The variables must live longer than the map.

`load()` ignores mistakes, which is correct for settings that a window writes. A person writes the settings file of a server, so a mistake must not stay unseen. Call `check()` before `load()`. It gives an error for a key that the map does not have, for a value of a different type and for a value outside the range:

```
The setting "port" must be a whole number from 1 to 65535.
```

## Object pool

`dc::ObjectPool<T>` opens objects when they are necessary, up to a maximum, and lends them to threads. The database connections of `dc_db` use it.

```cpp
dc::ObjectPool<Store>::Options options;
options.open = [] { return Store::open(); };          // Gives Result<std::unique_ptr<Store>>.
options.on_return = [](Store& store) { store.reset(); };
options.busy_message = "No store became free before the timeout.";
auto pool = dc::ObjectPool<Store>::create(std::move(options), 8);
auto lease = pool.value()->acquire(std::chrono::seconds(5));
```

A wait that ends at the timeout gives `conflict`. An object that cannot open does not use a place in the pool. Destroy the leases before the pool.

## Folders

All DeckCast programs use the same folders. Thus they can share files, for example the database profile (see [db.md](db.md#shared-database)). The functions do not make the folders.

| Function | Windows | macOS | Linux and others |
| --- | --- | --- | --- |
| `user_settings_folder()` | `%APPDATA%\DeckCast` | `~/Library/Application Support/DeckCast` | `$XDG_CONFIG_HOME/deckcast` or `~/.config/deckcast` |
| `user_data_folder()` | `%LOCALAPPDATA%\DeckCast`, or `%APPDATA%\DeckCast` | `~/Library/Application Support/DeckCast` | `$XDG_DATA_HOME/deckcast` or `~/.local/share/deckcast` |
| `system_settings_folder()` | `%ProgramData%\DeckCast` | `/Library/Application Support/DeckCast` | `/etc/deckcast` |

A function gives an empty path when the folder is not known, for example when `HOME` is not set. On Windows, the functions read the variables with the wide API, so that a user name with characters outside the code page is correct.

## Mounted drives

`list_drives()` gives the volumes that the computer has mounted: local disks, USB drives and memory cards. `DriveWatcher` reads the list at an interval and calls the program when a drive is connected or removed. `drive_of(drives, path)` gives the drive of a file, for example to tell if a track is on a removable drive. The use in a DJ set is in [specs/removable-drives.md](../specs/removable-drives.md).

## Reports

A library puts its data in a `dc::Report`: a title, facts, columns, rows and totals, all as UTF-8 text. The program selects the writer:

- `CsvReportWriter` writes the column titles and the rows for other programs. The file does not have the facts and the totals, because they are not rows. The separator is "," or a different character.
- `PdfReportWriter` writes pages in landscape format, on A4 or Letter paper, for people. Each page has the column titles.

The PDF file uses the standard fonts Helvetica and Helvetica Bold, so it has no font data. These fonts have only the letters of Western Europe. For a different letter, the file has the letter without its accent or a "?". The last page then tells how many characters are not correct. The CSV file always has the full text.

`ReportWriter::save()` replaces the file only when all its bytes are on the disk.

A new format is a new class that derives from `ReportWriter`.

## Tests and benchmarks

- `report_test.cpp`: the CSV quotes, the letters, the lines of the CSV file, and the pages and the object table of the PDF file.
- `BM_WriteReport`: write a report with 15,000 rows and 8 columns (11 ms for CSV, 58 ms for PDF, on one x86-64 cloud CPU).

- `drives_test.cpp`: the mount table parser, the path compare, the list compare, and a watcher that gives an insertion and a removal and keeps its list when a read fails.
- `BM_ParseMountinfo`: parse a Linux mount table with 60 mounts, as the drive watcher does at each read.
- `BM_DiffDrives`: compare two lists of 26 drives with one change.

## Dependencies

- nlohmann/json (MIT), private to the library. It is not in the public headers.
- On macOS, the system frameworks Core Foundation and Disk Arbitration, for the drive list.
