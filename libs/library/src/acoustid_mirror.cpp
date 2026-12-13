// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/acoustid_mirror.hpp>

#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>
#include <deckcast/library/track_match.hpp>

#if defined(DC_LIBRARY_HAS_NET)
#include <deckcast/net/http.hpp>
#endif

#include <zlib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace dc::library {

namespace {

using db::Value;
using nlohmann::json;

/// The stored fingerprint keys use every 16th item. A query uses all items, so it finds them at each
/// alignment. A smaller stride gives more keys and a larger file.
constexpr usize mirror_key_stride = 16;

/// The most rows that one query key reads. Keys of silence and noise are in very many fingerprints;
/// the other keys then decide.
constexpr s64 max_rows_per_key = 2000;

/// The candidates that identify() compares in full.
constexpr usize max_candidates = 20;

/// The tables of the copy (module "acoustid"). The tables have no foreign keys: the update files
/// can give a row before the row that it refers to.
constexpr db::Migration mirror_schema[] = {
    {1, "AcoustID copy",
     "CREATE TABLE acoustid_file (name TEXT PRIMARY KEY, applied_ms INTEGER NOT NULL, lines INTEGER NOT NULL);"
     "CREATE TABLE acoustid_fingerprint (id INTEGER PRIMARY KEY, length_s INTEGER NOT NULL, items BLOB NOT NULL);"
     "CREATE TABLE acoustid_fingerprint_key (fp_key INTEGER NOT NULL, fingerprint_id INTEGER NOT NULL,"
     " PRIMARY KEY (fp_key, fingerprint_id)) WITHOUT ROWID;"
     "CREATE TABLE acoustid_track (id INTEGER PRIMARY KEY, gid TEXT NOT NULL);"
     "CREATE TABLE acoustid_track_fingerprint (fingerprint_id INTEGER NOT NULL, track_id INTEGER NOT NULL,"
     " submission_count INTEGER NOT NULL, PRIMARY KEY (fingerprint_id, track_id)) WITHOUT ROWID;"
     "CREATE TABLE acoustid_track_mbid (track_id INTEGER NOT NULL, mbid TEXT NOT NULL,"
     " submission_count INTEGER NOT NULL, disabled INTEGER NOT NULL, PRIMARY KEY (track_id, mbid)) WITHOUT ROWID;"
     "CREATE TABLE acoustid_meta (id INTEGER PRIMARY KEY, track TEXT, artist TEXT, album TEXT, album_artist TEXT,"
     " track_no INTEGER, year INTEGER);"
     "CREATE TABLE acoustid_track_meta (track_id INTEGER NOT NULL, meta_id INTEGER NOT NULL,"
     " submission_count INTEGER NOT NULL, PRIMARY KEY (track_id, meta_id)) WITHOUT ROWID;"},
};

/// The tables in apply order, with their names.
constexpr std::array<std::pair<MirrorTable, std::string_view>, 6> table_names{{
    {MirrorTable::fingerprint, "fingerprint"},
    {MirrorTable::meta, "meta"},
    {MirrorTable::track, "track"},
    {MirrorTable::track_fingerprint, "track_fingerprint"},
    {MirrorTable::track_mbid, "track_mbid"},
    {MirrorTable::track_meta, "track_meta"},
}};

/// Gives the time now as Unix milliseconds.
s64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives an integer member of a JSON object, or a fallback.
s64 int_of(const json& object, const char* key, s64 fallback = 0) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return fallback;
    }
    if (it->is_number_integer()) {
        return it->get<s64>();
    }
    if (it->is_boolean()) {
        return it->get<bool>() ? 1 : 0;
    }
    return fallback;
}

/// Gives a text member of a JSON object as a value: text, or NULL.
Value text_of(const json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) {
        return nullptr;
    }
    return it->get<std::string>();
}

/// Gives an integer member of a JSON object as a value: an integer, or NULL.
Value int_value_of(const json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number_integer()) {
        return nullptr;
    }
    return it->get<s64>();
}

/// Gives the items as little-endian bytes.
db::Blob items_blob(std::span<const u32> items) {
    db::Blob blob(items.size() * 4);
    for (usize i = 0; i < items.size(); ++i) {
        for (usize b = 0; b < 4; ++b) {
            blob[i * 4 + b] = static_cast<std::byte>((items[i] >> (8 * b)) & 0xFFU);
        }
    }
    return blob;
}

/// Gives the items from little-endian bytes.
std::vector<u32> blob_items(const db::Blob& blob) {
    std::vector<u32> items(blob.size() / 4);
    for (usize i = 0; i < items.size(); ++i) {
        u32 v = 0;
        for (usize b = 0; b < 4; ++b) {
            v |= static_cast<u32>(std::to_integer<u32>(blob[i * 4 + b]) << (8 * b));
        }
        items[i] = v;
    }
    return items;
}

/// Binds values, steps the statement once and resets it.
Result<void> run_statement(db::Statement& statement, std::span<const Value> values) {
    if (auto bound = statement.bind_all(values); !bound) {
        return bound;
    }
    if (auto stepped = statement.step(); !stepped) {
        return stepped.error();
    }
    return statement.reset();
}

/// Tells if text is a day "YYYY-MM-DD".
bool is_day(std::string_view text) noexcept {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    for (const usize i : {0U, 1U, 2U, 3U, 5U, 6U, 8U, 9U}) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
    }
    return true;
}

/// Gives the table of a name, or false.
bool table_of(std::string_view name, MirrorTable& table) noexcept {
    for (const auto& [value, text] : table_names) {
        if (text == name) {
            table = value;
            return true;
        }
    }
    return false;
}

/// Gives the apply order of a table.
usize table_order(MirrorTable table) noexcept {
    for (usize i = 0; i < table_names.size(); ++i) {
        if (table_names[i].first == table) {
            return i;
        }
    }
    return table_names.size();
}

}  // namespace

/// Gives the name of a table.
std::string_view to_string(MirrorTable table) noexcept {
    for (const auto& [value, text] : table_names) {
        if (value == table) {
            return text;
        }
    }
    return "unknown";
}

/// Reads the settings from JSON.
Result<AcoustIdMirrorSettings> parse_mirror_settings(std::string_view text) {
    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return fail(ErrorCode::parse, "The AcoustID settings are not a JSON object");
    }
    AcoustIdMirrorSettings settings;
    for (const auto& [key, value] : root.items()) {
        if (key == "enabled" && value.is_boolean()) {
            settings.enabled = value.get<bool>();
        } else if (key == "folder" && value.is_string()) {
            const auto folder = value.get<std::string>();
            settings.folder =
                std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(folder.data()), folder.size()));
        } else if (key == "since" && value.is_string()) {
            settings.since = value.get<std::string>();
            if (!settings.since.empty() && !is_day(settings.since)) {
                return fail(ErrorCode::invalid_argument, "The setting since must be a day YYYY-MM-DD");
            }
        } else if (key == "update_every_hours" && value.is_number_integer()) {
            settings.update_every_hours = value.get<s32>();
        } else if (key == "keep_free_bytes" && value.is_number_unsigned()) {
            settings.keep_free_bytes = value.get<u64>();
        } else if (key == "online_lookup" && value.is_boolean()) {
            settings.online_lookup = value.get<bool>();
        } else if (key == "user_key" && value.is_string()) {
            settings.user_key = value.get<std::string>();
        } else if (key == "app_key" && value.is_string()) {
            settings.app_key = value.get<std::string>();
        } else if (key == "base_url" && value.is_string()) {
            settings.base_url = value.get<std::string>();
        } else {
            return fail(ErrorCode::invalid_argument, "Unknown or wrong AcoustID setting: " + key);
        }
    }
    return settings;
}

/// Writes the settings as JSON.
std::string mirror_settings_json(const AcoustIdMirrorSettings& settings) {
    json root;
    root["enabled"] = settings.enabled;
    const auto folder = settings.folder.u8string();
    root["folder"] = std::string(folder.begin(), folder.end());
    root["since"] = settings.since;
    root["update_every_hours"] = settings.update_every_hours;
    root["keep_free_bytes"] = settings.keep_free_bytes;
    root["base_url"] = settings.base_url;
    root["online_lookup"] = settings.online_lookup;
    root["user_key"] = settings.user_key;
    root["app_key"] = settings.app_key;
    return root.dump(2);
}

/// Reads the index.json of one month folder.
Result<std::vector<MirrorFile>> parse_mirror_index(std::string_view text, std::string_view month_url) {
    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_array()) {
        return fail(ErrorCode::parse, "The AcoustID index is not a JSON array");
    }
    constexpr std::string_view suffix = "-update.jsonl.gz";
    std::vector<MirrorFile> files;
    for (const auto& entry : root) {
        if (!entry.is_object() || !entry.contains("name") || !entry["name"].is_string()) {
            continue;
        }
        const auto name = entry["name"].get<std::string>();
        if (name.size() <= 11 + suffix.size() || !name.ends_with(suffix) ||
            !is_day(std::string_view(name).substr(0, 10)) || name[10] != '-') {
            continue;
        }
        MirrorFile file;
        const auto table_name = std::string_view(name).substr(11, name.size() - 11 - suffix.size());
        if (!table_of(table_name, file.table)) {
            continue;
        }
        file.name = name;
        file.day = name.substr(0, 10);
        file.size = static_cast<u64>(std::max<s64>(0, int_of(entry, "size")));
        file.url = std::string(month_url);
        if (!file.url.empty() && file.url.back() != '/') {
            file.url += '/';
        }
        file.url += name;
        files.push_back(std::move(file));
    }
    std::sort(files.begin(), files.end(), [](const MirrorFile& a, const MirrorFile& b) {
        return a.day != b.day ? a.day < b.day : table_order(a.table) < table_order(b.table);
    });
    return files;
}

/// Gives a fetcher with libcurl.
MirrorFetcher mirror_fetcher(const std::string& user_agent) {
    MirrorFetcher fetcher;
#if defined(DC_LIBRARY_HAS_NET)
    net::CurlClientOptions options;
    options.user_agent = user_agent;
    options.max_body = 16U << 20U;
    std::shared_ptr<net::HttpClient> client = net::make_curl_client(options);
    fetcher.get_text = [client](const std::string& url) -> Result<std::string> {
        net::HttpRequest request;
        request.url = url;
        auto response = client->send(request);
        if (!response) {
            return response.error();
        }
        if (response.value().status == 404) {
            return fail(ErrorCode::not_found, url + " does not exist");
        }
        if (response.value().status >= 400) {
            return fail(ErrorCode::io, url + " gave the status " + std::to_string(response.value().status));
        }
        return std::move(response.value().body);
    };
    fetcher.download = [client](const std::string& url, const std::filesystem::path& file,
                                const std::function<bool(u64)>& progress) -> Result<void> {
        net::HttpRequest request;
        request.url = url;
        request.timeout = std::chrono::seconds(60);
        net::DownloadOptions download_options;
        if (progress) {
            download_options.progress = [&progress](u64 received, u64) { return progress(received); };
        }
        auto result = client->download(request, file, download_options);
        if (!result) {
            return result.error();
        }
        return {};
    };
#else
    (void)user_agent;
    fetcher.get_text = [](const std::string&) -> Result<std::string> {
        return fail(ErrorCode::unsupported, "This build has no dc_net");
    };
    fetcher.download = [](const std::string&, const std::filesystem::path&,
                          const std::function<bool(u64)>&) -> Result<void> {
        return fail(ErrorCode::unsupported, "This build has no dc_net");
    };
#endif
    return fetcher;
}

/// The connection and the statements of the copy.
struct AcoustIdMirror::Impl {
    std::filesystem::path file;                  ///< acoustid.sqlite.
    std::unique_ptr<db::Connection> connection;  ///< The connection.
    std::mutex mutex;                            ///< One call at a time on the connection.
};

/// Makes the object.
AcoustIdMirror::AcoustIdMirror(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

/// Closes the copy.
AcoustIdMirror::~AcoustIdMirror() = default;

/// Opens or makes the copy.
Result<std::unique_ptr<AcoustIdMirror>> AcoustIdMirror::open(const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot make the folder " + folder.string() + ": " + ec.message());
    }
    auto impl = std::make_unique<Impl>();
    impl->file = folder / "acoustid.sqlite";
    db::Config config;
    config.file = impl->file;
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    impl->connection = std::move(connection.value());
    if (auto migrated = db::migrate(*impl->connection, "acoustid", mirror_schema); !migrated) {
        return migrated.error();
    }
    return std::unique_ptr<AcoustIdMirror>(new AcoustIdMirror(std::move(impl)));
}

/// Gives the state of the copy.
Result<MirrorStatus> AcoustIdMirror::status() {
    const std::lock_guard lock(impl_->mutex);
    auto& c = *impl_->connection;
    MirrorStatus status;
    auto files = c.query("SELECT COUNT(*), MAX(name), MAX(applied_ms) FROM acoustid_file");
    if (!files) {
        return files.error();
    }
    if (!files.value().rows.empty()) {
        const auto& row = files.value().rows[0];
        status.files = static_cast<u64>(std::get<s64>(row[0]));
        if (const auto* name = std::get_if<std::string>(&row[1])) {
            status.last_day = name->substr(0, 10);
        }
        if (const auto* ms = std::get_if<s64>(&row[2])) {
            status.last_update_ms = *ms;
        }
    }
    // The line counts of the files, not COUNT(*): a count of a full copy reads many gigabytes.
    auto counts = c.query(
        "SELECT COALESCE(SUM(CASE WHEN name LIKE '%-fingerprint-update.jsonl.gz' THEN lines END), 0),"
        " COALESCE(SUM(CASE WHEN name LIKE '%-track-update.jsonl.gz' THEN lines END), 0) FROM acoustid_file");
    if (!counts) {
        return counts.error();
    }
    if (!counts.value().rows.empty()) {
        status.fingerprints = static_cast<u64>(std::get<s64>(counts.value().rows[0][0]));
        status.tracks = static_cast<u64>(std::get<s64>(counts.value().rows[0][1]));
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(impl_->file, ec);
    status.database_bytes = ec ? 0 : static_cast<u64>(size);
    return status;
}

/// Tells if the copy has the update file.
Result<bool> AcoustIdMirror::has_file(std::string_view name) {
    const std::lock_guard lock(impl_->mutex);
    auto rows = impl_->connection->query("SELECT 1 FROM acoustid_file WHERE name = ?", {std::string(name)});
    if (!rows) {
        return rows.error();
    }
    return !rows.value().rows.empty();
}

namespace {

/// Adds the lines of one file to the copy. The caller holds the transaction.
class LineApplier {
public:
    /// Prepares the statement of the table.
    static Result<LineApplier> create(db::Connection& c, MirrorTable table) {
        LineApplier a;
        a.table_ = table;
        const char* sql = nullptr;
        switch (table) {
            case MirrorTable::fingerprint:
                sql = "INSERT OR REPLACE INTO acoustid_fingerprint (id, length_s, items) VALUES (?, ?, ?)";
                break;
            case MirrorTable::meta:
                sql =
                    "INSERT OR REPLACE INTO acoustid_meta (id, track, artist, album, album_artist, track_no, year)"
                    " VALUES (?, ?, ?, ?, ?, ?, ?)";
                break;
            case MirrorTable::track: sql = "INSERT OR REPLACE INTO acoustid_track (id, gid) VALUES (?, ?)"; break;
            case MirrorTable::track_fingerprint:
                sql =
                    "INSERT OR REPLACE INTO acoustid_track_fingerprint (fingerprint_id, track_id, submission_count)"
                    " VALUES (?, ?, ?)";
                break;
            case MirrorTable::track_mbid:
                sql =
                    "INSERT OR REPLACE INTO acoustid_track_mbid (track_id, mbid, submission_count, disabled)"
                    " VALUES (?, ?, ?, ?)";
                break;
            case MirrorTable::track_meta:
                sql =
                    "INSERT OR REPLACE INTO acoustid_track_meta (track_id, meta_id, submission_count)"
                    " VALUES (?, ?, ?)";
                break;
        }
        auto statement = c.prepare(sql);
        if (!statement) {
            return statement.error();
        }
        a.row_ = std::move(statement.value());
        if (table == MirrorTable::fingerprint) {
            // Fingerprints of AcoustID do not change, so a key of an old version of a row is not
            // removed. A stale key gives only a candidate that the full compare refuses.
            auto key =
                c.prepare("INSERT OR IGNORE INTO acoustid_fingerprint_key (fp_key, fingerprint_id) VALUES (?, ?)");
            if (!key) {
                return key.error();
            }
            a.key_ = std::move(key.value());
        }
        return a;
    }

    /// Adds one line. A line that is not a JSON object with the needed members counts as bad.
    Result<void> add(std::string_view line, MirrorSyncResult& result) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            return {};
        }
        const json row = json::parse(line, nullptr, false);
        if (row.is_discarded() || !row.is_object()) {
            ++result.bad_lines;
            return {};
        }
        switch (table_) {
            case MirrorTable::fingerprint: {
                const auto it = row.find("fingerprint");
                if (!row.contains("id") || it == row.end() || !it->is_array()) {
                    ++result.bad_lines;
                    return {};
                }
                items_.clear();
                items_.reserve(it->size());
                for (const auto& item : *it) {
                    if (!item.is_number_integer()) {
                        ++result.bad_lines;
                        return {};
                    }
                    items_.push_back(static_cast<u32>(item.get<s64>()));
                }
                const s64 id = int_of(row, "id");
                const Value values[] = {id, int_of(row, "length"), items_blob(items_)};
                if (auto done = run_statement(*row_, values); !done) {
                    return done;
                }
                for (const u32 key : fingerprint_keys(items_, mirror_key_stride)) {
                    if (key == 0) {
                        continue;  // Silence.
                    }
                    const Value key_values[] = {s64{key}, id};
                    if (auto done = run_statement(*key_, key_values); !done) {
                        return done;
                    }
                }
                break;
            }
            case MirrorTable::meta: {
                if (!row.contains("id")) {
                    ++result.bad_lines;
                    return {};
                }
                const Value values[] = {
                    int_of(row, "id"),        text_of(row, "track"),        text_of(row, "artist"),
                    text_of(row, "album"),    text_of(row, "album_artist"), int_value_of(row, "track_no"),
                    int_value_of(row, "year")};
                if (auto done = run_statement(*row_, values); !done) {
                    return done;
                }
                break;
            }
            case MirrorTable::track: {
                const auto gid = text_of(row, "gid");
                if (!row.contains("id") || !std::holds_alternative<std::string>(gid)) {
                    ++result.bad_lines;
                    return {};
                }
                const Value values[] = {int_of(row, "id"), gid};
                if (auto done = run_statement(*row_, values); !done) {
                    return done;
                }
                break;
            }
            case MirrorTable::track_fingerprint: {
                if (!row.contains("track_id") || !row.contains("fingerprint_id")) {
                    ++result.bad_lines;
                    return {};
                }
                const Value values[] = {int_of(row, "fingerprint_id"), int_of(row, "track_id"),
                                        int_of(row, "submission_count")};
                if (auto done = run_statement(*row_, values); !done) {
                    return done;
                }
                break;
            }
            case MirrorTable::track_mbid: {
                const auto mbid = text_of(row, "mbid");
                if (!row.contains("track_id") || !std::holds_alternative<std::string>(mbid)) {
                    ++result.bad_lines;
                    return {};
                }
                const Value values[] = {int_of(row, "track_id"), mbid, int_of(row, "submission_count"),
                                        int_of(row, "disabled")};
                if (auto done = run_statement(*row_, values); !done) {
                    return done;
                }
                break;
            }
            case MirrorTable::track_meta: {
                if (!row.contains("track_id") || !row.contains("meta_id")) {
                    ++result.bad_lines;
                    return {};
                }
                const Value values[] = {int_of(row, "track_id"), int_of(row, "meta_id"),
                                        int_of(row, "submission_count")};
                if (auto done = run_statement(*row_, values); !done) {
                    return done;
                }
                break;
            }
        }
        ++result.lines;
        return {};
    }

private:
    MirrorTable table_{MirrorTable::fingerprint};
    std::unique_ptr<db::Statement> row_;
    std::unique_ptr<db::Statement> key_;
    std::vector<u32> items_;
};

/// Records a file as added. The caller holds the transaction.
Result<void> record_file(db::Connection& c, const MirrorFile& file, u64 lines) {
    auto done = c.run("INSERT OR REPLACE INTO acoustid_file (name, applied_ms, lines) VALUES (?, ?, ?)",
                      {file.name, now_ms(), static_cast<s64>(lines)});
    if (!done) {
        return done.error();
    }
    return {};
}

/// Opens a gzip file, also for a path with characters outside ASCII on Windows.
gzFile open_gzip(const std::filesystem::path& path) {
#if defined(_WIN32)
    return gzopen_w(path.c_str(), "rb");
#else
    return gzopen(path.c_str(), "rb");
#endif
}

}  // namespace

/// Adds the lines of one update file from text.
Result<MirrorSyncResult> AcoustIdMirror::apply_lines(const MirrorFile& file, std::string_view lines) {
    const std::lock_guard lock(impl_->mutex);
    auto& c = *impl_->connection;
    MirrorSyncResult result;
    auto transaction = db::Transaction::begin(c);
    if (!transaction) {
        return transaction.error();
    }
    auto have = c.query("SELECT 1 FROM acoustid_file WHERE name = ?", {file.name});
    if (!have) {
        return have.error();
    }
    if (!have.value().rows.empty()) {
        result.complete = true;
        return result;
    }
    auto applier = LineApplier::create(c, file.table);
    if (!applier) {
        return applier.error();
    }
    while (!lines.empty()) {
        const auto end = lines.find('\n');
        const auto line = lines.substr(0, end);
        if (auto added = applier.value().add(line, result); !added) {
            return added.error();
        }
        lines = end == std::string_view::npos ? std::string_view{} : lines.substr(end + 1);
    }
    if (auto recorded = record_file(c, file, result.lines); !recorded) {
        return recorded.error();
    }
    if (auto committed = transaction.value().commit(); !committed) {
        return committed.error();
    }
    result.files = 1;
    result.complete = true;
    return result;
}

/// Adds one gzip update file.
Result<MirrorSyncResult> AcoustIdMirror::apply_file(const MirrorFile& file, const std::filesystem::path& gz_file,
                                                    const std::function<bool(u64 lines)>& progress) {
    const std::lock_guard lock(impl_->mutex);
    auto& c = *impl_->connection;
    MirrorSyncResult result;
    auto transaction = db::Transaction::begin(c);
    if (!transaction) {
        return transaction.error();
    }
    auto have = c.query("SELECT 1 FROM acoustid_file WHERE name = ?", {file.name});
    if (!have) {
        return have.error();
    }
    if (!have.value().rows.empty()) {
        result.complete = true;
        return result;
    }
    auto applier = LineApplier::create(c, file.table);
    if (!applier) {
        return applier.error();
    }
    const std::unique_ptr<gzFile_s, int (*)(gzFile)> gz(open_gzip(gz_file), gzclose);
    if (!gz) {
        return fail(ErrorCode::io, "Cannot open " + gz_file.string());
    }
    std::vector<char> buffer(1U << 20U);
    std::string pending;
    u64 next_report = 1000;
    while (true) {
        const int count = gzread(gz.get(), buffer.data(), static_cast<unsigned>(buffer.size()));
        if (count < 0) {
            int code = 0;
            const char* text = gzerror(gz.get(), &code);
            return fail(ErrorCode::parse, gz_file.string() + " is not a complete gzip file: " +
                                              (text != nullptr ? text : "unknown error"));
        }
        if (count == 0) {
            break;
        }
        pending.append(buffer.data(), static_cast<usize>(count));
        usize start = 0;
        while (true) {
            const auto end = pending.find('\n', start);
            if (end == std::string::npos) {
                break;
            }
            if (auto added = applier.value().add(std::string_view(pending).substr(start, end - start), result);
                !added) {
                return added.error();
            }
            start = end + 1;
        }
        pending.erase(0, start);
        if (progress && result.lines >= next_report) {
            next_report = result.lines + 1000;
            if (!progress(result.lines)) {
                return fail(ErrorCode::conflict, "The update of " + file.name + " was stopped");
            }
        }
    }
    if (!pending.empty()) {
        if (auto added = applier.value().add(pending, result); !added) {
            return added.error();
        }
    }
    if (auto recorded = record_file(c, file, result.lines); !recorded) {
        return recorded.error();
    }
    if (auto committed = transaction.value().commit(); !committed) {
        return committed.error();
    }
    result.files = 1;
    result.complete = true;
    return result;
}

/// Finds the tracks with the same sound as a fingerprint.
Result<std::vector<MirrorMatch>> AcoustIdMirror::identify(std::span<const u32> items, usize limit, f64 min_coverage) {
    const std::lock_guard lock(impl_->mutex);
    auto& c = *impl_->connection;
    std::vector<MirrorMatch> matches;
    if (items.empty() || limit == 0) {
        return matches;
    }
    auto read = db::Transaction::begin_read(c);
    if (!read) {
        return read.error();
    }

    // 1. The fingerprints that share the most keys.
    auto by_key = c.prepare("SELECT fingerprint_id FROM acoustid_fingerprint_key WHERE fp_key = ? LIMIT ?");
    if (!by_key) {
        return by_key.error();
    }
    std::unordered_map<s64, u32> hits;
    for (const u32 key : fingerprint_keys(items, 1)) {
        if (key == 0) {
            continue;
        }
        const Value values[] = {s64{key}, max_rows_per_key};
        if (auto bound = by_key.value()->bind_all(values); !bound) {
            return bound.error();
        }
        while (true) {
            auto row = by_key.value()->step();
            if (!row) {
                return row.error();
            }
            if (!row.value()) {
                break;
            }
            ++hits[by_key.value()->column_int(0)];
        }
        if (auto reset = by_key.value()->reset(); !reset) {
            return reset.error();
        }
    }
    std::vector<std::pair<s64, u32>> ranked(hits.begin(), hits.end());
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    if (ranked.size() > max_candidates) {
        ranked.resize(max_candidates);
    }

    // 2. The full compare, and the tracks of each fingerprint that has the same sound.
    std::map<std::string, MirrorMatch> by_track;
    for (const auto& [fingerprint_id, count] : ranked) {
        if (count < 2) {
            continue;
        }
        auto stored = c.query("SELECT items, length_s FROM acoustid_fingerprint WHERE id = ?", {fingerprint_id});
        if (!stored) {
            return stored.error();
        }
        if (stored.value().rows.empty()) {
            continue;
        }
        const auto* blob = std::get_if<db::Blob>(&stored.value().rows[0][0]);
        if (blob == nullptr) {
            continue;
        }
        const auto compared = compare_fingerprints(items, blob_items(*blob));
        if (compared.coverage < min_coverage) {
            continue;
        }
        const auto* length = std::get_if<s64>(&stored.value().rows[0][1]);
        auto tracks = c.query(
            "SELECT t.id, t.gid FROM acoustid_track_fingerprint tf JOIN acoustid_track t ON t.id = tf.track_id"
            " WHERE tf.fingerprint_id = ? ORDER BY tf.submission_count DESC, t.id",
            {fingerprint_id});
        if (!tracks) {
            return tracks.error();
        }
        for (const auto& track_row : tracks.value().rows) {
            const s64 track_id = std::get<s64>(track_row[0]);
            const auto& gid = std::get<std::string>(track_row[1]);
            auto& match = by_track[gid];
            if (!match.acoustid.empty() && match.coverage >= compared.coverage) {
                continue;
            }
            match.acoustid = gid;
            match.coverage = compared.coverage;
            match.length_s = length != nullptr ? static_cast<s32>(*length) : 0;
            match.mbids.clear();
            auto mbids = c.query(
                "SELECT mbid FROM acoustid_track_mbid WHERE track_id = ? AND disabled = 0"
                " ORDER BY submission_count DESC, mbid",
                {track_id});
            if (!mbids) {
                return mbids.error();
            }
            for (const auto& m : mbids.value().rows) {
                match.mbids.push_back(std::get<std::string>(m[0]));
            }
            auto meta = c.query(
                "SELECT m.track, m.artist, m.album FROM acoustid_track_meta tm JOIN acoustid_meta m ON m.id = "
                "tm.meta_id"
                " WHERE tm.track_id = ? ORDER BY tm.submission_count DESC, m.id LIMIT 1",
                {track_id});
            if (!meta) {
                return meta.error();
            }
            if (!meta.value().rows.empty()) {
                const auto& m = meta.value().rows[0];
                const auto text = [](const Value& v) {
                    const auto* s = std::get_if<std::string>(&v);
                    return s != nullptr ? *s : std::string{};
                };
                match.title = text(m[0]);
                match.artist = text(m[1]);
                match.album = text(m[2]);
            }
        }
    }
    for (auto& [gid, match] : by_track) {
        matches.push_back(std::move(match));
    }
    std::sort(matches.begin(), matches.end(), [](const MirrorMatch& a, const MirrorMatch& b) {
        return a.coverage != b.coverage ? a.coverage > b.coverage : a.acoustid < b.acoustid;
    });
    if (matches.size() > limit) {
        matches.resize(limit);
    }
    return matches;
}

/// Lists the update files that the copy does not have.
Result<MirrorPlan> plan_mirror_sync(AcoustIdMirror& mirror, const MirrorFetcher& fetcher,
                                    const AcoustIdMirrorSettings& settings, std::string_view today) {
    if (!is_day(today)) {
        return fail(ErrorCode::invalid_argument, "today must be a day YYYY-MM-DD");
    }
    if (!settings.since.empty() && !is_day(settings.since)) {
        return fail(ErrorCode::invalid_argument, "The setting since must be a day YYYY-MM-DD");
    }
    if (!fetcher.get_text) {
        return fail(ErrorCode::invalid_argument, "The fetcher has no get_text function");
    }
    auto status = mirror.status();
    if (!status) {
        return status.error();
    }
    const std::string since = settings.since.empty() ? std::string(acoustid_first_day) : settings.since;
    // The sync adds the files in order and stops at a failure, so all months before the last day in
    // the copy are complete. The list starts at the month of that day.
    const std::string start = std::max(since, status.value().last_day);
    s32 year = std::stoi(start.substr(0, 4));
    s32 month = std::stoi(start.substr(5, 2));
    const s32 last_year = std::stoi(std::string(today.substr(0, 4)));
    const s32 last_month = std::stoi(std::string(today.substr(5, 2)));
    std::string base = settings.base_url;
    while (!base.empty() && base.back() == '/') {
        base.pop_back();
    }

    MirrorPlan plan;
    const u64 database_bytes = status.value().database_bytes;
    while (year < last_year || (year == last_year && month <= last_month)) {
        char folder[16];
        std::snprintf(folder, sizeof folder, "%04d/%04d-%02d", year, year, month);
        const std::string month_url = base + "/" + folder + "/";
        auto text = fetcher.get_text(month_url + "index.json");
        if (text) {
            auto files = parse_mirror_index(text.value(), month_url);
            if (!files) {
                return files.error();
            }
            for (auto& file : files.value()) {
                if (file.day < since || file.day > today) {
                    continue;
                }
                auto have = mirror.has_file(file.name);
                if (!have) {
                    return have.error();
                }
                if (!have.value()) {
                    plan.download_bytes += file.size;
                    plan.files.push_back(std::move(file));
                }
            }
        } else if (text.error().code != ErrorCode::not_found) {
            return text.error();
        }
        if (++month > 12) {
            month = 1;
            ++year;
        }
    }
    // The copy keeps the items as binary and adds the search keys: about 1.3 times the gzip size.
    plan.estimated_disk_bytes = database_bytes + plan.download_bytes / 10 * 13;
    return plan;
}

/// Downloads and adds the files of a plan.
Result<MirrorSyncResult> sync_mirror(AcoustIdMirror& mirror, const MirrorFetcher& fetcher,
                                     const AcoustIdMirrorSettings& settings, const MirrorPlan& plan,
                                     const std::function<bool(const MirrorProgress&)>& progress) {
    if (!fetcher.download) {
        return fail(ErrorCode::invalid_argument, "The fetcher has no download function");
    }
    const auto downloads = settings.folder / "downloads";
    std::error_code ec;
    std::filesystem::create_directories(downloads, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot make the folder " + downloads.string() + ": " + ec.message());
    }
    MirrorSyncResult total;
    MirrorProgress state;
    state.files = plan.files.size();
    state.total_bytes = plan.download_bytes;
    const auto stopped = [](const MirrorFile& file) {
        return fail(ErrorCode::conflict, "The update was stopped at " + file.name);
    };
    for (usize i = 0; i < plan.files.size(); ++i) {
        const auto& file = plan.files[i];
        state.file_index = i;
        state.file = file.name;
        state.applying = false;
        auto have = mirror.has_file(file.name);
        if (!have) {
            return have.error();
        }
        if (have.value()) {
            state.done_bytes += file.size;
            continue;
        }
        const auto space = std::filesystem::space(settings.folder, ec);
        if (!ec && space.available < file.size * 3 + settings.keep_free_bytes) {
            return fail(ErrorCode::io, "Not enough free space in " + settings.folder.string() + " for " + file.name);
        }
        if (progress && !progress(state)) {
            return stopped(file);
        }
        const auto target = downloads / file.name;
        const u64 before = state.done_bytes;
        auto got = fetcher.download(file.url, target, [&](u64 received) {
            if (!progress) {
                return true;
            }
            MirrorProgress now = state;
            now.done_bytes = before + std::min(received, file.size);
            return progress(now);
        });
        if (!got) {
            return got.error();
        }
        state.applying = true;
        state.done_bytes = before + file.size;
        auto applied = mirror.apply_file(file, target, [&](u64) { return !progress || progress(state); });
        if (!applied) {
            return applied.error();
        }
        std::filesystem::remove(target, ec);
        total.files += applied.value().files;
        total.lines += applied.value().lines;
        total.bad_lines += applied.value().bad_lines;
    }
    total.complete = true;
    if (progress) {
        state.file_index = plan.files.size();
        state.file.clear();
        state.done_bytes = state.total_bytes;
        (void)progress(state);
    }
    return total;
}

/// Tells if an update is due.
bool mirror_update_due(const AcoustIdMirrorSettings& settings, const MirrorStatus& status, s64 now) noexcept {
    if (!settings.enabled) {
        return false;
    }
    if (status.last_update_ms == 0) {
        return true;
    }
    const s64 interval = static_cast<s64>(std::max<s32>(1, settings.update_every_hours)) * 3600 * 1000;
    return now - status.last_update_ms >= interval;
}

/// Gives today in UTC.
std::string utc_today() {
    const auto days = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    const std::chrono::year_month_day ymd{days};
    char text[16];
    std::snprintf(text, sizeof text, "%04d-%02u-%02u", static_cast<int>(ymd.year()), static_cast<unsigned>(ymd.month()),
                  static_cast<unsigned>(ymd.day()));
    return text;
}

}  // namespace dc::library
