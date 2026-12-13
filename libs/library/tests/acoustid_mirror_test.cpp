// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/acoustid_mirror.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>
#include <zlib.h>

#include <filesystem>
#include <map>
#include <string>
#include <system_error>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::s32;
using dc::u32;
using dc::u64;
using dc::usize;
using namespace dc::library;

/// Gives fingerprint items from a seed.
std::vector<u32> items_of(u32 seed, usize count = 900) {
    std::vector<u32> items(count);
    u32 x = seed * 2654435761U + 1;
    for (auto& item : items) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        item = x;
    }
    return items;
}

/// Gives the items with two changed bits in each item, as another encoding of the same sound gives.
std::vector<u32> reencoded(std::vector<u32> items) {
    for (usize i = 0; i < items.size(); ++i) {
        items[i] ^= (1U << (i % 32)) | (1U << ((i * 7 + 3) % 32));
    }
    return items;
}

/// Gives one line of a fingerprint update file, with the items as signed numbers as AcoustID writes them.
std::string fingerprint_line(dc::s64 id, const std::vector<u32>& items, s32 length) {
    std::string line = "{\"id\":" + std::to_string(id) + ",\"fingerprint\":[";
    for (usize i = 0; i < items.size(); ++i) {
        line += (i == 0 ? "" : ",") + std::to_string(static_cast<s32>(items[i]));
    }
    return line + "],\"length\":" + std::to_string(length) + ",\"created\":\"2026-12-01T00:00:00+00:00\"}\n";
}

/// Gives an empty folder for a test.
std::filesystem::path test_folder(const std::string& name) {
    const auto dir = std::filesystem::temp_directory_path() / ("dc_acoustid_" + name);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    return dir;
}

/// A fetcher that serves files from memory. Downloads are written as gzip.
struct FakeAcoustId {
    std::map<std::string, std::string> texts;  ///< index.json files by URL.
    std::map<std::string, std::string> files;  ///< Update files (not compressed) by URL.
    std::vector<std::string> requested;        ///< The URLs, in order.

    /// Gives a fetcher that uses this object.
    MirrorFetcher fetcher() {
        MirrorFetcher f;
        f.get_text = [this](const std::string& url) -> dc::Result<std::string> {
            requested.push_back(url);
            const auto it = texts.find(url);
            if (it == texts.end()) {
                return dc::fail(ErrorCode::not_found, url);
            }
            return it->second;
        };
        f.download = [this](const std::string& url, const std::filesystem::path& file,
                            const std::function<bool(u64)>& progress) -> dc::Result<void> {
            requested.push_back(url);
            const auto it = files.find(url);
            if (it == files.end()) {
                return dc::fail(ErrorCode::not_found, url);
            }
            if (progress && !progress(it->second.size())) {
                return dc::fail(ErrorCode::conflict, "stopped");
            }
            gzFile gz = gzopen(file.string().c_str(), "wb");
            if (gz == nullptr) {
                return dc::fail(ErrorCode::io, "gzopen");
            }
            gzwrite(gz, it->second.data(), static_cast<unsigned>(it->second.size()));
            gzclose(gz);
            return {};
        };
        return f;
    }
};

/// The base URL of the fake.
constexpr const char* base = "https://data.example.org";

/// Makes the fake with one day of files in December 2026, and an index with no files in November.
FakeAcoustId make_fake() {
    FakeAcoustId fake;
    const std::string month = std::string(base) + "/2026/2026-12/";
    const std::string day = "2026-12-01";
    const std::map<std::string, std::string> content{
        {"fingerprint", fingerprint_line(10, items_of(1), 200) + fingerprint_line(11, items_of(2), 180) + "not json\n"},
        {"meta",
         "{\"id\":500,\"track\":\"Deep Night\",\"artist\":\"Night Owl\",\"album\":\"Moon\",\"track_no\":1}\n"
         "{\"id\":501,\"track\":\"Deep Nite\",\"artist\":\"Night Owl\"}\n"},
        {"track",
         "{\"id\":100,\"gid\":\"aaaaaaaa-0000-0000-0000-000000000001\"}\n"
         "{\"id\":101,\"gid\":\"aaaaaaaa-0000-0000-0000-000000000002\"}\n"},
        {"track_fingerprint",
         "{\"track_id\":100,\"fingerprint_id\":10,\"submission_count\":3}\n"
         "{\"track_id\":101,\"fingerprint_id\":11,\"submission_count\":1}\n"},
        {"track_mbid",
         "{\"track_id\":100,\"mbid\":\"bbbbbbbb-0000-0000-0000-000000000001\",\"submission_count\":5,"
         "\"disabled\":false}\n"
         "{\"track_id\":100,\"mbid\":\"bbbbbbbb-0000-0000-0000-000000000009\",\"submission_count\":0,"
         "\"disabled\":true}\n"},
        {"track_meta",
         "{\"track_id\":100,\"meta_id\":500,\"submission_count\":4}\n"
         "{\"track_id\":100,\"meta_id\":501,\"submission_count\":1}\n"},
    };
    std::string index = "[";
    for (const auto& [table, text] : content) {
        const std::string name = day + "-" + table + "-update.jsonl.gz";
        fake.files[month + name] = text;
        index += (index.size() > 1 ? "," : "") + std::string("{\"name\":\"") + name +
                 "\",\"size\":" + std::to_string(text.size()) + "}";
    }
    index += ",{\"name\":\"" + day + "-track_puid-update.jsonl.gz\",\"size\":20}";
    index += ",{\"name\":\"2026-11-30-track-update.jsonl.gz\",\"size\":20}]";  // Before since: left out.
    fake.texts[month + "index.json"] = index;
    fake.texts[std::string(base) + "/2026/2026-11/index.json"] = "[]";
    return fake;
}

/// Gives the settings of the tests.
AcoustIdMirrorSettings test_settings(const std::filesystem::path& folder) {
    AcoustIdMirrorSettings settings;
    settings.enabled = true;
    settings.folder = folder;
    settings.since = "2026-12-01";
    settings.base_url = base;
    settings.keep_free_bytes = 0;
    return settings;
}

}  // namespace

/// The settings go to JSON and back; a wrong key or day is an error.
TEST(AcoustIdMirror, SettingsRoundTrip) {
    AcoustIdMirrorSettings settings;
    settings.enabled = true;
    settings.folder = "/data/acoustid";
    settings.since = "2024-01-01";
    settings.update_every_hours = 12;
    settings.online_lookup = false;
    settings.user_key = "UzBdV3X80J";
    const auto read = parse_mirror_settings(mirror_settings_json(settings));
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_TRUE(read.value().enabled);
    EXPECT_EQ(read.value().folder, settings.folder);
    EXPECT_EQ(read.value().since, "2024-01-01");
    EXPECT_EQ(read.value().update_every_hours, 12);
    EXPECT_FALSE(read.value().online_lookup);
    EXPECT_EQ(read.value().user_key, "UzBdV3X80J");
    EXPECT_TRUE(read.value().app_key.empty());
    EXPECT_EQ(read.value().base_url, std::string(acoustid_data_url));
    EXPECT_EQ(parse_mirror_settings("{\"enable\":true}").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(parse_mirror_settings("{\"since\":\"2024-1-1\"}").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(parse_mirror_settings("[").error().code, ErrorCode::parse);
}

/// The index gives the files of the known tables in apply order, with their full URLs.
TEST(AcoustIdMirror, ParsesTheIndex) {
    const auto files = parse_mirror_index(
        "[{\"name\":\"2026-12-02-track-update.jsonl.gz\",\"size\":5},"
        "{\"name\":\"2026-12-01-track_mbid-update.jsonl.gz\",\"size\":7},"
        "{\"name\":\"2026-12-01-fingerprint-update.jsonl.gz\",\"size\":9},"
        "{\"name\":\"2026-12-01-track_puid-update.jsonl.gz\",\"size\":1},"
        "{\"name\":\"index.html\"}]",
        "https://x.org/2026/2026-12");
    ASSERT_TRUE(files.ok()) << files.error().message;
    ASSERT_EQ(files.value().size(), 3U);
    EXPECT_EQ(files.value()[0].table, MirrorTable::fingerprint);
    EXPECT_EQ(files.value()[0].url, "https://x.org/2026/2026-12/2026-12-01-fingerprint-update.jsonl.gz");
    EXPECT_EQ(files.value()[0].size, 9U);
    EXPECT_EQ(files.value()[1].table, MirrorTable::track_mbid);
    EXPECT_EQ(files.value()[2].day, "2026-12-02");
    EXPECT_EQ(parse_mirror_index("{}", "x").error().code, ErrorCode::parse);
}

/// A sync downloads and adds the files of the plan. The copy then names a song by its sound, and a
/// second plan is empty.
TEST(AcoustIdMirror, SyncsAndIdentifies) {
    const auto dir = test_folder("sync");
    auto fake = make_fake();
    const auto fetcher = fake.fetcher();
    const auto settings = test_settings(dir);
    auto mirror = AcoustIdMirror::open(dir);
    ASSERT_TRUE(mirror.ok()) << mirror.error().message;

    auto plan = plan_mirror_sync(*mirror.value(), fetcher, settings, "2026-12-13");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    ASSERT_EQ(plan.value().files.size(), 6U);
    EXPECT_EQ(plan.value().files[0].table, MirrorTable::fingerprint);
    EXPECT_GT(plan.value().download_bytes, 0U);
    EXPECT_GE(plan.value().estimated_disk_bytes, plan.value().download_bytes);

    usize calls = 0;
    const auto synced = sync_mirror(*mirror.value(), fetcher, settings, plan.value(), [&](const MirrorProgress& p) {
        ++calls;
        EXPECT_LE(p.done_bytes, p.total_bytes);
        return true;
    });
    ASSERT_TRUE(synced.ok()) << synced.error().message;
    EXPECT_TRUE(synced.value().complete);
    EXPECT_EQ(synced.value().files, 6U);
    EXPECT_EQ(synced.value().bad_lines, 1U);
    EXPECT_GT(calls, 6U);
    EXPECT_TRUE(std::filesystem::is_empty(dir / "downloads"));

    const auto status = mirror.value()->status();
    ASSERT_TRUE(status.ok());
    EXPECT_EQ(status.value().files, 6U);
    EXPECT_EQ(status.value().last_day, "2026-12-01");
    EXPECT_EQ(status.value().fingerprints, 2U);
    EXPECT_GT(status.value().database_bytes, 0U);

    auto query = reencoded(items_of(1));
    query.erase(query.begin(), query.begin() + 40);  // The guest file starts 5 s later.
    const auto found = mirror.value()->identify(query);
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_EQ(found.value().size(), 1U);
    const auto& match = found.value()[0];
    EXPECT_EQ(match.acoustid, "aaaaaaaa-0000-0000-0000-000000000001");
    EXPECT_GT(match.coverage, 0.9);
    EXPECT_EQ(match.title, "Deep Night");
    EXPECT_EQ(match.artist, "Night Owl");
    EXPECT_EQ(match.album, "Moon");
    EXPECT_EQ(match.length_s, 200);
    EXPECT_EQ(match.mbids, std::vector<std::string>{"bbbbbbbb-0000-0000-0000-000000000001"});

    const auto none = mirror.value()->identify(items_of(3));
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().empty());

    fake.requested.clear();
    const auto again = plan_mirror_sync(*mirror.value(), fetcher, settings, "2026-12-13");
    ASSERT_TRUE(again.ok());
    EXPECT_TRUE(again.value().files.empty());
    EXPECT_EQ(fake.requested.size(), 1U);  // Only the month of the last day.
    mirror.value().reset();                // Windows cannot remove an open database file.
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

/// A stop keeps the files that are done, and the next sync continues with the others.
TEST(AcoustIdMirror, StopAndContinue) {
    const auto dir = test_folder("stop");
    auto fake = make_fake();
    const auto fetcher = fake.fetcher();
    const auto settings = test_settings(dir);
    auto mirror = AcoustIdMirror::open(dir);
    ASSERT_TRUE(mirror.ok());
    auto plan = plan_mirror_sync(*mirror.value(), fetcher, settings, "2026-12-13");
    ASSERT_TRUE(plan.ok());
    const auto stopped = sync_mirror(*mirror.value(), fetcher, settings, plan.value(),
                                     [](const MirrorProgress& p) { return p.file_index < 2; });
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
    EXPECT_EQ(mirror.value()->status().value().files, 2U);

    plan = plan_mirror_sync(*mirror.value(), fetcher, settings, "2026-12-13");
    ASSERT_TRUE(plan.ok());
    EXPECT_EQ(plan.value().files.size(), 4U);
    const auto rest = sync_mirror(*mirror.value(), fetcher, settings, plan.value());
    ASSERT_TRUE(rest.ok()) << rest.error().message;
    EXPECT_EQ(rest.value().files, 4U);
    EXPECT_EQ(mirror.value()->status().value().files, 6U);
    mirror.value().reset();  // Windows cannot remove an open database file.
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

/// A file that the copy has already changes nothing. A missing month index is not an error, but a
/// missing update file stops the sync.
TEST(AcoustIdMirror, AppliesOnceAndReportsMissingFiles) {
    const auto dir = test_folder("once");
    auto mirror = AcoustIdMirror::open(dir);
    ASSERT_TRUE(mirror.ok());
    MirrorFile file;
    file.name = "2026-12-01-track-update.jsonl.gz";
    file.day = "2026-12-01";
    file.table = MirrorTable::track;
    auto first = mirror.value()->apply_lines(file, "{\"id\":1,\"gid\":\"g\"}\n{\"id\":2}\n");
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value().lines, 1U);
    EXPECT_EQ(first.value().bad_lines, 1U);
    const auto second = mirror.value()->apply_lines(file, "{\"id\":3,\"gid\":\"h\"}\n");
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(second.value().files, 0U);
    EXPECT_TRUE(mirror.value()->has_file(file.name).value());

    auto fake = make_fake();
    fake.files.erase(std::string(base) + "/2026/2026-12/2026-12-01-meta-update.jsonl.gz");
    fake.files[std::string(base) + "/2026/2026-12/2026-11-30-track-update.jsonl.gz"] = "{\"id\":7,\"gid\":\"x\"}\n";
    const auto fetcher = fake.fetcher();
    auto settings = test_settings(dir);
    settings.since = "2026-10-15";  // October has no index.
    auto plan = plan_mirror_sync(*mirror.value(), fetcher, settings, "2026-12-13");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto synced = sync_mirror(*mirror.value(), fetcher, settings, plan.value());
    ASSERT_FALSE(synced.ok());
    EXPECT_EQ(synced.error().code, ErrorCode::not_found);
    EXPECT_TRUE(mirror.value()->has_file("2026-12-01-fingerprint-update.jsonl.gz").value());
    EXPECT_FALSE(mirror.value()->has_file("2026-12-01-track_fingerprint-update.jsonl.gz").value());
    mirror.value().reset();  // Windows cannot remove an open database file.
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

/// An update is due when the copy is on and the last update is older than the interval.
TEST(AcoustIdMirror, UpdateDue) {
    AcoustIdMirrorSettings settings;
    MirrorStatus status;
    EXPECT_FALSE(mirror_update_due(settings, status, 1000));
    settings.enabled = true;
    EXPECT_TRUE(mirror_update_due(settings, status, 1000));
    status.last_update_ms = 1000;
    EXPECT_FALSE(mirror_update_due(settings, status, 1000 + 3600 * 1000));
    EXPECT_TRUE(mirror_update_due(settings, status, 1000 + 24 * 3600 * 1000));
    const auto today = utc_today();
    EXPECT_EQ(today.size(), 10U);
    EXPECT_EQ(today[4], '-');
}
