// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A local copy of the AcoustID database: the fingerprints of the songs that AcoustID users sent,
/// with their MusicBrainz IDs, titles and artists. The settings page of a program turns it on, the
/// program downloads the daily update files, and the guest drive panel can then name a song that no
/// library has, with no internet connection. See docs/specs/removable-drives.md section 4.2.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::library {

/// The default address of the AcoustID update files.
inline constexpr std::string_view acoustid_data_url = "https://data.acoustid.org";

/// The first day of the AcoustID update files.
inline constexpr std::string_view acoustid_first_day = "2011-08-01";

/// The AcoustID settings of a program, as its settings page shows them: the online lookup and the
/// local copy.
struct AcoustIdMirrorSettings {
    /// Find guest songs with the AcoustID web service (dc::net::AcoustIdClient) when the computer has
    /// internet. The local copy is the fallback.
    bool online_lookup{true};
    /// The key of the AcoustID account of the user, from the "Connect" button (request_link()) or
    /// pasted. Empty: not connected. From 2027-01-01 an online lookup needs it.
    std::string user_key;
    /// An application key that replaces the key of the program, for example for a venue with its own
    /// registration. Empty uses the key of the program.
    std::string app_key;
    bool enabled{false};           ///< Download and update the copy.
    std::filesystem::path folder;  ///< The folder of the copy: acoustid.sqlite and the downloads.
    /// The first day to download, "YYYY-MM-DD". Empty gives all days from acoustid_first_day. A later
    /// day makes a smaller copy that knows only the songs that AcoustID got from that day on.
    std::string since;
    s32 update_every_hours{24};         ///< The time between two updates. AcoustID adds one file set each day.
    u64 keep_free_bytes{10ULL << 30U};  ///< The update stops before the free space of the folder drops below this.
    std::string base_url{acoustid_data_url};  ///< The address of the update files.
};

/// Reads the settings from JSON. Missing keys keep their defaults; unknown keys give invalid_argument.
[[nodiscard]] Result<AcoustIdMirrorSettings> parse_mirror_settings(std::string_view json);

/// Writes the settings as JSON, for the settings file of a program.
[[nodiscard]] std::string mirror_settings_json(const AcoustIdMirrorSettings& settings);

/// The tables of the update files, in the order that an update applies them.
enum class MirrorTable {
    fingerprint,        ///< The fingerprints.
    meta,               ///< The titles, artists and albums that users sent.
    track,              ///< The AcoustID tracks and their IDs.
    track_fingerprint,  ///< The fingerprints of each track.
    track_mbid,         ///< The MusicBrainz recording IDs of each track.
    track_meta,         ///< The titles of each track.
};

/// Gives the name of a table in the file names, for example "track_mbid".
[[nodiscard]] std::string_view to_string(MirrorTable table) noexcept;

/// One update file of AcoustID.
struct MirrorFile {
    std::string name;  ///< The file name, for example "2026-12-01-fingerprint-update.jsonl.gz".
    std::string day;   ///< The day, "YYYY-MM-DD".
    MirrorTable table{MirrorTable::fingerprint};  ///< The table.
    u64 size{0};                                  ///< The compressed size from the index, in bytes.
    std::string url;                              ///< The full address of the file.
};

/// Reads the index.json of one month folder ("YYYY/YYYY-MM/") and gives the update files of the
/// known tables, in apply order. Other files (track_puid and later additions) are not in the list.
[[nodiscard]] Result<std::vector<MirrorFile>> parse_mirror_index(std::string_view json, std::string_view month_url);

/// Gets data for a sync. The program gives the functions; mirror_fetcher() gives them with libcurl.
struct MirrorFetcher {
    /// Gets a small text file, such as an index.json. A missing file gives not_found.
    std::function<Result<std::string>(const std::string& url)> get_text;
    /// Downloads a file. The progress function gives the bytes so far and returns false to stop.
    std::function<Result<void>(const std::string& url, const std::filesystem::path& file,
                               const std::function<bool(u64 received)>& progress)>
        download;
};

/// Gives a fetcher that uses libcurl (dc_net), with a User-Agent that names the program. A build with
/// no dc_net gives functions that fail with unsupported.
[[nodiscard]] MirrorFetcher mirror_fetcher(const std::string& user_agent);

/// The state of the copy, for the settings page.
struct MirrorStatus {
    u64 files{0};           ///< The update files in the copy.
    std::string last_day;   ///< The last day in the copy, or empty.
    s64 last_update_ms{0};  ///< When the last update finished (Unix time), or 0.
    u64 fingerprints{0};    ///< The fingerprint rows that the update files gave (about the fingerprints in the copy).
    u64 tracks{0};          ///< The track rows that the update files gave (about the tracks in the copy).
    u64 database_bytes{0};  ///< The size of acoustid.sqlite.
};

/// The work of the next sync.
struct MirrorPlan {
    std::vector<MirrorFile> files;  ///< The files that the copy does not have, in apply order.
    u64 download_bytes{0};          ///< Their compressed size.
    /// A guess of the disk space that the copy needs after the sync, from the compressed sizes.
    u64 estimated_disk_bytes{0};
};

/// The progress of a sync.
struct MirrorProgress {
    usize file_index{0};   ///< The file that is in work, from 0.
    usize files{0};        ///< The files of the sync.
    std::string file;      ///< The name of the file.
    u64 done_bytes{0};     ///< The compressed bytes of the sync that are done.
    u64 total_bytes{0};    ///< The compressed bytes of the sync.
    bool applying{false};  ///< False while the file downloads, true while the copy adds it.
};

/// The result of a sync.
struct MirrorSyncResult {
    usize files{0};        ///< The files that the sync added.
    u64 lines{0};          ///< The rows that the sync added or changed.
    u64 bad_lines{0};      ///< The lines that the sync could not read. They are left out.
    bool complete{false};  ///< True when the copy has all files of the plan.
};

/// A song that the copy knows.
struct MirrorMatch {
    std::string acoustid;            ///< The AcoustID of the track (a UUID).
    f64 coverage{0.0};               ///< The part of the shorter fingerprint with the same sound, 0 to 1.
    std::vector<std::string> mbids;  ///< The MusicBrainz recording IDs, most sent first.
    std::string title;               ///< The title that most users sent, or empty.
    std::string artist;              ///< The artist that most users sent, or empty.
    std::string album;               ///< The album that most users sent, or empty.
    s32 length_s{0};                 ///< The length of the fingerprinted audio, in seconds.
};

/// A local copy of the AcoustID database in an SQLite file. One object at a time can sync; lookups can
/// run at the same time from other connections.
class AcoustIdMirror {
public:
    /// Opens or makes the copy in a folder (the file acoustid.sqlite).
    [[nodiscard]] static Result<std::unique_ptr<AcoustIdMirror>> open(const std::filesystem::path& folder);

    /// Closes the copy.
    ~AcoustIdMirror();

    AcoustIdMirror(const AcoustIdMirror&) = delete;
    AcoustIdMirror& operator=(const AcoustIdMirror&) = delete;

    /// Gives the state of the copy.
    [[nodiscard]] Result<MirrorStatus> status();

    /// Tells if the copy has the update file.
    [[nodiscard]] Result<bool> has_file(std::string_view name);

    /// Adds one gzip update file (".jsonl.gz") to the copy, in one transaction. A file that the copy
    /// has already changes nothing. The progress function gives the lines so far and returns false to
    /// stop; a stop gives conflict and changes nothing.
    [[nodiscard]] Result<MirrorSyncResult> apply_file(const MirrorFile& file, const std::filesystem::path& gz_file,
                                                      const std::function<bool(u64 lines)>& progress = {});

    /// Adds the lines of one update file, as apply_file() does, from text that is not compressed.
    [[nodiscard]] Result<MirrorSyncResult> apply_lines(const MirrorFile& file, std::string_view lines);

    /// Finds the tracks with the same sound as a fingerprint (the items of dc::analysis). It gives the
    /// matches with a coverage of min_coverage or more, best first.
    [[nodiscard]] Result<std::vector<MirrorMatch>> identify(std::span<const u32> items, usize limit = 5,
                                                            f64 min_coverage = 0.5);

private:
    struct Impl;
    /// Makes the object from an open connection. open() calls it.
    explicit AcoustIdMirror(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// Lists the update files from the first day of the settings to today that the copy does not have.
/// It reads one index.json for each month. A month with no index (404) is not an error.
[[nodiscard]] Result<MirrorPlan> plan_mirror_sync(AcoustIdMirror& mirror, const MirrorFetcher& fetcher,
                                                  const AcoustIdMirrorSettings& settings, std::string_view today);

/// Downloads and adds the files of a plan, in order. Each file goes to the folder "downloads", and
/// the copy removes it after it is added. A stopped or failed sync keeps the files that are done, so
/// the next sync continues. The progress function returns false to stop; a stop gives conflict.
/// Before each download, the sync checks that the free space stays above keep_free_bytes, and gives
/// io when it does not.
[[nodiscard]] Result<MirrorSyncResult> sync_mirror(AcoustIdMirror& mirror, const MirrorFetcher& fetcher,
                                                   const AcoustIdMirrorSettings& settings, const MirrorPlan& plan,
                                                   const std::function<bool(const MirrorProgress&)>& progress = {});

/// Tells if an update is due: the copy is on, and the last update is older than update_every_hours.
[[nodiscard]] bool mirror_update_due(const AcoustIdMirrorSettings& settings, const MirrorStatus& status,
                                     s64 now_ms) noexcept;

/// Gives today as "YYYY-MM-DD" in UTC, for plan_mirror_sync().
[[nodiscard]] std::string utc_today();

}  // namespace dc::library
