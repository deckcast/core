// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/db/archive.hpp>
#include <deckcast/db/changes.hpp>

#include "common.hpp"

#include <zlib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace dc::db {

namespace {

using Json = nlohmann::ordered_json;

constexpr std::string_view manifest_name = "manifest.json";
constexpr std::string_view table_folder = "tables/";
constexpr std::string_view table_suffix = ".jsonl";
constexpr std::size_t tar_block = 512;
constexpr std::size_t chunk_bytes = std::size_t{64} << 10U;

/// Gives text in lower case (ASCII).
std::string lower(std::string text) {
    for (auto& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

/// Gives text in upper case (ASCII).
std::string upper(std::string text) {
    for (auto& c : text) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return text;
}

/// Tells if a name is a table or column name that an archive can hold: 1 to 100 characters of a to
/// z, 0 to 9 and "_". The names go into SQL text, so this check stops SQL injection from an archive.
bool is_plain_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 100) {
        return false;
    }
    return std::all_of(name.begin(), name.end(),
                       [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}

/// Gives a table or column name as a quoted identifier of the back end. Firebird keeps unquoted names
/// in upper case, so its quoted name is in upper case.
std::string quote(Backend backend, std::string_view name) {
    switch (backend) {
        case Backend::mysql: return "`" + std::string(name) + "`";
        case Backend::sqlserver: return "[" + std::string(name) + "]";
        case Backend::firebird: return "\"" + upper(std::string(name)) + "\"";
        default: return "\"" + std::string(name) + "\"";
    }
}

/// Tells if a table is a table of the module versions, which the migrations own.
bool is_version_table(std::string_view name) noexcept {
    return name == "dc_module_version" || name == "dc_schema_version";
}

/// Gives the time in milliseconds since 1970, from the system clock.
std::int64_t system_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives the name of a back end in the manifest.
std::string_view backend_key(Backend backend) noexcept {
    switch (backend) {
        case Backend::sqlite: return "sqlite";
        case Backend::mysql: return "mysql";
        case Backend::postgresql: return "postgresql";
        case Backend::sqlserver: return "sqlserver";
        case Backend::firebird: return "firebird";
    }
    return "sqlite";
}

/// Reads the name of a back end in the manifest.
std::optional<Backend> backend_of(std::string_view key) noexcept {
    for (const auto backend :
         {Backend::sqlite, Backend::mysql, Backend::postgresql, Backend::sqlserver, Backend::firebird}) {
        if (backend_key(backend) == key) {
            return backend;
        }
    }
    return std::nullopt;
}

/// Gives the text of a value that a catalog query gave.
std::string text_of(const Value& value) {
    if (const auto* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    if (const auto* number = std::get_if<std::int64_t>(&value)) {
        return std::to_string(*number);
    }
    return {};
}

/// Trims the spaces at the end of a name. Firebird pads the names in its catalog.
std::string trimmed(std::string text) {
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
    return text;
}

/// Gives all the user tables of the database, in lower case, also the version tables.
Result<std::vector<std::string>> all_tables(Connection& connection) {
    std::string_view sql;
    switch (connection.backend()) {
        case Backend::sqlite:
            // pragma_table_list marks the shadow tables of full-text search as "shadow" and the
            // full-text tables as "virtual". The triggers of the schema fill them again on import.
            sql =
                "SELECT name FROM pragma_table_list WHERE schema = 'main' AND type = 'table' "
                "AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\'";
            break;
        case Backend::postgresql:
            sql =
                "SELECT table_name FROM information_schema.tables WHERE table_schema = current_schema() "
                "AND table_type = 'BASE TABLE'";
            break;
        case Backend::mysql:
            sql =
                "SELECT table_name FROM information_schema.tables WHERE table_schema = DATABASE() "
                "AND table_type = 'BASE TABLE'";
            break;
        case Backend::sqlserver:
            sql = "SELECT name FROM sys.tables WHERE schema_id = SCHEMA_ID() AND is_ms_shipped = 0";
            break;
        case Backend::firebird:
            sql =
                "SELECT RDB$RELATION_NAME FROM RDB$RELATIONS WHERE COALESCE(RDB$SYSTEM_FLAG, 0) = 0 "
                "AND RDB$VIEW_BLR IS NULL AND COALESCE(RDB$RELATION_TYPE, 0) = 0";
            break;
    }
    auto rows = connection.query(sql);
    if (!rows) {
        return rows.error();
    }
    std::vector<std::string> names;
    for (const auto& row : rows.value().rows) {
        names.push_back(lower(trimmed(text_of(row.at(0)))));
    }
    std::sort(names.begin(), names.end());
    return names;
}

/// Gives the foreign keys of the database as (table, referenced table) pairs, in lower case.
Result<std::vector<std::pair<std::string, std::string>>> foreign_keys(Connection& connection,
                                                                      const std::vector<std::string>& tables) {
    std::vector<std::pair<std::string, std::string>> keys;
    if (connection.backend() == Backend::sqlite) {
        for (const auto& table : tables) {
            auto rows = connection.query("SELECT DISTINCT \"table\" FROM pragma_foreign_key_list(?)", {table});
            if (!rows) {
                return rows.error();
            }
            for (const auto& row : rows.value().rows) {
                keys.emplace_back(table, lower(text_of(row.at(0))));
            }
        }
        return keys;
    }
    std::string_view sql;
    switch (connection.backend()) {
        case Backend::postgresql:
            sql =
                "SELECT cl.relname, pr.relname FROM pg_constraint c JOIN pg_class cl ON cl.oid = c.conrelid "
                "JOIN pg_class pr ON pr.oid = c.confrelid JOIN pg_namespace n ON n.oid = cl.relnamespace "
                "WHERE c.contype = 'f' AND n.nspname = current_schema()";
            break;
        case Backend::mysql:
            sql =
                "SELECT table_name, referenced_table_name FROM information_schema.key_column_usage "
                "WHERE table_schema = DATABASE() AND referenced_table_name IS NOT NULL";
            break;
        case Backend::sqlserver:
            sql =
                "SELECT OBJECT_NAME(parent_object_id), OBJECT_NAME(referenced_object_id) FROM sys.foreign_keys "
                "WHERE schema_id = SCHEMA_ID()";
            break;
        case Backend::firebird:
            sql =
                "SELECT rc.RDB$RELATION_NAME, pk.RDB$RELATION_NAME FROM RDB$RELATION_CONSTRAINTS rc "
                "JOIN RDB$REF_CONSTRAINTS ref ON ref.RDB$CONSTRAINT_NAME = rc.RDB$CONSTRAINT_NAME "
                "JOIN RDB$RELATION_CONSTRAINTS pk ON pk.RDB$CONSTRAINT_NAME = ref.RDB$CONST_NAME_UQ "
                "WHERE rc.RDB$CONSTRAINT_TYPE = 'FOREIGN KEY'";
            break;
        default: return keys;
    }
    auto rows = connection.query(sql);
    if (!rows) {
        return rows.error();
    }
    for (const auto& row : rows.value().rows) {
        keys.emplace_back(lower(trimmed(text_of(row.at(0)))), lower(trimmed(text_of(row.at(1)))));
    }
    return keys;
}

/// Sorts tables so that each table comes after the tables that it refers to. A table that refers
/// to itself is not a problem: the rows are in the order of the first column. In a cycle, the
/// remaining tables keep the order of their names.
std::vector<std::string> parents_first(const std::vector<std::string>& tables,
                                       const std::vector<std::pair<std::string, std::string>>& keys) {
    std::map<std::string, std::set<std::string>> parents;
    for (const auto& table : tables) {
        parents[table];
    }
    for (const auto& [table, parent] : keys) {
        if (table != parent && parents.contains(table) && parents.contains(parent)) {
            parents[table].insert(parent);
        }
    }
    std::vector<std::string> order;
    std::set<std::string> done;
    while (order.size() < tables.size()) {
        bool progress = false;
        for (const auto& table : tables) {
            if (done.contains(table)) {
                continue;
            }
            const auto& need = parents[table];
            if (std::all_of(need.begin(), need.end(), [&](const std::string& p) { return done.contains(p); })) {
                order.push_back(table);
                done.insert(table);
                progress = true;
            }
        }
        if (!progress) {
            for (const auto& table : tables) {
                if (!done.contains(table)) {
                    order.push_back(table);
                    done.insert(table);
                }
            }
        }
    }
    return order;
}

/// Converts a value of a column to JSON. A BLOB becomes {"base64": "..."}. A double that is not
/// finite becomes {"double": "nan"}, {"double": "inf"} or {"double": "-inf"}, because JSON has no
/// such numbers.
Json json_of(const Value& value) {
    if (std::holds_alternative<std::nullptr_t>(value)) {
        return nullptr;
    }
    if (const auto* number = std::get_if<std::int64_t>(&value)) {
        return *number;
    }
    if (const auto* real = std::get_if<double>(&value)) {
        if (std::isnan(*real)) {
            return Json{{"double", "nan"}};
        }
        if (std::isinf(*real)) {
            return Json{{"double", *real > 0 ? "inf" : "-inf"}};
        }
        return *real;
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    const auto& blob = std::get<Blob>(value);
    return Json{{"base64", to_base64({reinterpret_cast<const std::uint8_t*>(blob.data()), blob.size()})}};
}

/// Converts JSON from a table file back to a value. Gives no value for JSON that json_of() does not make.
std::optional<Value> value_of(const Json& json) {
    if (json.is_null()) {
        return Value{nullptr};
    }
    if (json.is_number_integer()) {
        if (json.is_number_unsigned() &&
            json.get<std::uint64_t>() > std::uint64_t{std::numeric_limits<std::int64_t>::max()}) {
            return std::nullopt;
        }
        return Value{json.get<std::int64_t>()};
    }
    if (json.is_number_float()) {
        return Value{json.get<double>()};
    }
    if (json.is_string()) {
        return Value{json.get<std::string>()};
    }
    if (json.is_object() && json.size() == 1) {
        if (const auto it = json.find("base64"); it != json.end() && it->is_string()) {
            auto bytes = from_base64(it->get_ref<const std::string&>());
            if (!bytes) {
                return std::nullopt;
            }
            Blob blob(bytes->size());
            if (!bytes->empty()) {
                std::memcpy(blob.data(), bytes->data(), bytes->size());
            }
            return Value{std::move(blob)};
        }
        if (const auto it = json.find("double"); it != json.end() && it->is_string()) {
            const auto& text = it->get_ref<const std::string&>();
            if (text == "nan") {
                return Value{std::numeric_limits<double>::quiet_NaN()};
            }
            if (text == "inf") {
                return Value{std::numeric_limits<double>::infinity()};
            }
            if (text == "-inf") {
                return Value{-std::numeric_limits<double>::infinity()};
            }
        }
    }
    return std::nullopt;
}

/// Converts a manifest to JSON.
Json manifest_json(const ArchiveManifest& manifest) {
    Json modules = Json::object();
    for (const auto& m : manifest.modules) {
        modules[m.module] = m.version;
    }
    Json tables = Json::array();
    for (const auto& t : manifest.tables) {
        tables.push_back(Json{{"name", t.name}, {"rows", t.rows}, {"sha256", t.sha256}});
    }
    return Json{{"format", manifest.format}, {"created_ms", manifest.created_ms},
                {"host", manifest.host},     {"backend", backend_key(manifest.backend)},
                {"modules", modules},        {"tables", tables}};
}

/// Reads a manifest from JSON text, and checks its names.
Result<ArchiveManifest> parse_manifest(std::string_view text) {
    const auto json = Json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        return fail(ErrorCode::parse, "The manifest of the archive is not a JSON object.");
    }
    ArchiveManifest manifest;
    const auto format = json.find("format");
    if (format == json.end() || !format->is_number_integer()) {
        return fail(ErrorCode::parse, "The manifest of the archive has no format version.");
    }
    manifest.format = format->get<int>();
    if (manifest.format != archive_format) {
        return fail(ErrorCode::unsupported, "The archive has format " + std::to_string(manifest.format) +
                                                ". This program reads format " + std::to_string(archive_format) + ".");
    }
    try {
        manifest.created_ms = json.at("created_ms").get<std::int64_t>();
        manifest.host = json.at("host").get<std::string>();
        const auto backend = backend_of(json.at("backend").get<std::string>());
        if (!backend) {
            return fail(ErrorCode::parse, "The manifest of the archive has an unknown back end.");
        }
        manifest.backend = *backend;
        for (const auto& [module, version] : json.at("modules").items()) {
            if (!is_valid_module(module)) {
                return fail(ErrorCode::parse, "The manifest of the archive has an invalid module name.");
            }
            manifest.modules.push_back({module, version.get<int>()});
        }
        std::set<std::string> seen;
        for (const auto& table : json.at("tables")) {
            ArchiveTable t{table.at("name").get<std::string>(), table.at("rows").get<std::int64_t>(),
                           table.at("sha256").get<std::string>()};
            if (!is_plain_name(t.name) || is_version_table(t.name) || !seen.insert(t.name).second) {
                return fail(ErrorCode::parse, "The manifest of the archive has an invalid table name.");
            }
            if (t.rows < 0 || t.sha256.size() != 64) {
                return fail(ErrorCode::parse,
                            "The manifest of the archive has an invalid entry for the table " + t.name + ".");
            }
            manifest.tables.push_back(std::move(t));
        }
    } catch (const nlohmann::json::exception&) {
        return fail(ErrorCode::parse, "The manifest of the archive has a missing or wrong field.");
    }
    return manifest;
}

// ---------------------------------------------------------------------------------------------
// gzip and tar

/// Writes a gzip file in parts.
class GzipWriter {
public:
    /// Opens the file for writing.
    Result<void> open(const std::filesystem::path& path) {
        out_.open(path, std::ios::binary | std::ios::trunc);
        if (!out_) {
            return fail(ErrorCode::io, "Cannot write the file " + path.string() + ".");
        }
        // 15 + 16: a gzip header and trailer around the deflate data.
        if (deflateInit2(&z_, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
            return fail(ErrorCode::internal, "Cannot start the gzip compression.");
        }
        started_ = true;
        return {};
    }

    /// Ends the compression.
    ~GzipWriter() {
        if (started_) {
            deflateEnd(&z_);
        }
    }

    /// Makes an object with nothing open yet.
    GzipWriter() = default;
    GzipWriter(const GzipWriter&) = delete;
    GzipWriter& operator=(const GzipWriter&) = delete;

    /// Compresses and writes bytes.
    Result<void> write(std::string_view data) { return pump(data, Z_NO_FLUSH); }

    /// Writes the end of the gzip data and closes the file.
    Result<void> finish() {
        if (auto r = pump({}, Z_FINISH); !r) {
            return r;
        }
        out_.close();
        if (!out_) {
            return fail(ErrorCode::io, "Cannot write the archive.");
        }
        return {};
    }

private:
    /// Runs deflate on the input, and writes all the output.
    Result<void> pump(std::string_view data, int flush) {
        // zlib takes a pointer to non-const data, but deflate does not change the input.
        z_.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
        z_.avail_in = static_cast<uInt>(data.size());
        std::array<char, chunk_bytes> buffer{};
        while (true) {
            z_.next_out = reinterpret_cast<Bytef*>(buffer.data());
            z_.avail_out = static_cast<uInt>(buffer.size());
            const int result = deflate(&z_, flush);
            if (result == Z_STREAM_ERROR) {
                return fail(ErrorCode::internal, "The gzip compression failed.");
            }
            const std::size_t made = buffer.size() - z_.avail_out;
            out_.write(buffer.data(), static_cast<std::streamsize>(made));
            if (!out_) {
                return fail(ErrorCode::io, "Cannot write the archive.");
            }
            if (flush == Z_FINISH ? result == Z_STREAM_END : z_.avail_out != 0) {
                return {};
            }
        }
    }

    std::ofstream out_;
    z_stream z_{};
    bool started_{false};
};

/// Writes a number as octal digits into a field of a tar header, with a NUL at the end. A size
/// that does not fit uses the base-256 form of GNU tar.
void put_octal(char* field, std::size_t width, std::uint64_t value) {
    const std::uint64_t limit = std::uint64_t{1} << (3U * (width - 1));
    if (value >= limit) {
        std::memset(field, 0, width);
        field[0] = static_cast<char>(0x80);
        for (std::size_t i = width - 1; i > 0 && value != 0; --i) {
            field[i] = static_cast<char>(value & 0xffU);
            value >>= 8U;
        }
        return;
    }
    for (std::size_t i = width - 1; i > 0; --i) {
        field[i - 1] = static_cast<char>('0' + (value & 7U));
        value >>= 3U;
    }
    field[width - 1] = '\0';
}

/// Reads a number field of a tar header: octal digits, or the base-256 form of GNU tar.
std::optional<std::uint64_t> get_octal(const char* field, std::size_t width) {
    std::uint64_t value = 0;
    if ((static_cast<unsigned char>(field[0]) & 0x80U) != 0) {
        for (std::size_t i = 1; i < width; ++i) {
            if (value >> 56U != 0) {
                return std::nullopt;
            }
            value = (value << 8U) | static_cast<unsigned char>(field[i]);
        }
        return value;
    }
    std::size_t i = 0;
    while (i < width && field[i] == ' ') {
        ++i;
    }
    bool digits = false;
    for (; i < width && field[i] >= '0' && field[i] <= '7'; ++i) {
        value = (value << 3U) | static_cast<std::uint64_t>(field[i] - '0');
        digits = true;
    }
    if (!digits) {
        return std::nullopt;
    }
    return value;
}

/// Makes the ustar header of a regular file.
std::array<char, tar_block> tar_header(std::string_view name, std::uint64_t size, std::int64_t time_s) {
    std::array<char, tar_block> h{};
    std::memcpy(h.data(), name.data(), std::min<std::size_t>(name.size(), 100));
    put_octal(h.data() + 100, 8, 0644);
    put_octal(h.data() + 108, 8, 0);
    put_octal(h.data() + 116, 8, 0);
    put_octal(h.data() + 124, 12, size);
    put_octal(h.data() + 136, 12, static_cast<std::uint64_t>(std::max<std::int64_t>(time_s, 0)));
    h[156] = '0';
    std::memcpy(h.data() + 257, "ustar", 6);
    std::memcpy(h.data() + 263, "00", 2);
    std::memset(h.data() + 148, ' ', 8);
    unsigned sum = 0;
    for (const char c : h) {
        sum += static_cast<unsigned char>(c);
    }
    put_octal(h.data() + 148, 7, sum);
    h[155] = ' ';
    return h;
}

/// Reads a gzip file in parts.
class GzipReader {
public:
    /// Opens the file for reading.
    Result<void> open(const std::filesystem::path& path) {
        in_.open(path, std::ios::binary);
        if (!in_) {
            return fail(ErrorCode::not_found, "Cannot read the archive " + path.string() + ".");
        }
        // 15 + 32: find the gzip or zlib header automatically.
        if (inflateInit2(&z_, 15 + 32) != Z_OK) {
            return fail(ErrorCode::internal, "Cannot start the gzip decompression.");
        }
        started_ = true;
        return {};
    }

    /// Ends the decompression.
    ~GzipReader() {
        if (started_) {
            inflateEnd(&z_);
        }
    }

    /// Makes an object with nothing open yet.
    GzipReader() = default;
    GzipReader(const GzipReader&) = delete;
    GzipReader& operator=(const GzipReader&) = delete;

    /// Reads exactly size bytes. The end of the data before that gives ErrorCode::parse.
    Result<void> read(char* data, std::size_t size) {
        while (size > 0) {
            if (z_.avail_in == 0 && !ended_) {
                in_.read(input_.data(), static_cast<std::streamsize>(input_.size()));
                const auto got = static_cast<std::size_t>(in_.gcount());
                if (got == 0) {
                    return fail(ErrorCode::parse, "The archive ends too early.");
                }
                z_.next_in = reinterpret_cast<Bytef*>(input_.data());
                z_.avail_in = static_cast<uInt>(got);
            }
            if (ended_) {
                return fail(ErrorCode::parse, "The archive ends too early.");
            }
            z_.next_out = reinterpret_cast<Bytef*>(data);
            z_.avail_out = static_cast<uInt>(std::min<std::size_t>(size, std::numeric_limits<uInt>::max()));
            const uInt asked = z_.avail_out;
            const int result = inflate(&z_, Z_NO_FLUSH);
            if (result != Z_OK && result != Z_STREAM_END && result != Z_BUF_ERROR) {
                return fail(ErrorCode::parse, "The archive is not valid gzip data.");
            }
            const std::size_t made = asked - z_.avail_out;
            data += made;
            size -= made;
            if (result == Z_STREAM_END) {
                ended_ = true;
            }
        }
        return {};
    }

private:
    std::ifstream in_;
    z_stream z_{};
    std::array<char, chunk_bytes> input_{};
    bool started_{false};
    bool ended_{false};
};

/// One file of a tar archive.
struct TarEntry {
    std::string name;       ///< The path in the archive.
    std::uint64_t size{0};  ///< The size in bytes.
};

/// Reads the files of a tar archive in order.
class TarReader {
public:
    /// Keeps the gzip reader.
    explicit TarReader(GzipReader& in) noexcept : in_(in) {}

    /// Goes to the next file. Gives no value at the end of the archive. Skips the rest of the file before.
    Result<std::optional<TarEntry>> next() {
        if (auto skipped = skip(left_ + padding_); !skipped) {
            return skipped.error();
        }
        left_ = 0;
        padding_ = 0;
        std::array<char, tar_block> h{};
        if (auto r = in_.read(h.data(), h.size()); !r) {
            return r.error();
        }
        if (std::all_of(h.begin(), h.end(), [](char c) { return c == '\0'; })) {
            return std::optional<TarEntry>{};
        }
        unsigned sum = 0;
        for (std::size_t i = 0; i < h.size(); ++i) {
            sum += (i >= 148 && i < 156) ? unsigned{' '} : static_cast<unsigned char>(h[i]);
        }
        const auto stored = get_octal(h.data() + 148, 8);
        const auto size = get_octal(h.data() + 124, 12);
        if (!stored || *stored != sum || !size) {
            return fail(ErrorCode::parse, "The archive has a damaged tar header.");
        }
        if (h[156] != '0' && h[156] != '\0') {
            return fail(ErrorCode::parse, "The archive has an entry that is not a file.");
        }
        TarEntry entry;
        entry.name.assign(h.data(), static_cast<std::size_t>(std::find(h.data(), h.data() + 100, '\0') - h.data()));
        entry.size = *size;
        left_ = *size;
        padding_ = (tar_block - (*size % tar_block)) % tar_block;
        return std::optional<TarEntry>{std::move(entry)};
    }

    /// Reads up to size bytes of the current file. Gives the number of bytes; 0 at the end of the file.
    Result<std::size_t> read(char* data, std::size_t size) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(size, left_));
        if (n == 0) {
            return std::size_t{0};
        }
        if (auto r = in_.read(data, n); !r) {
            return r.error();
        }
        left_ -= n;
        return n;
    }

private:
    /// Reads and discards bytes.
    Result<void> skip(std::uint64_t bytes) {
        std::array<char, tar_block * 16> buffer{};
        while (bytes > 0) {
            const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(bytes, buffer.size()));
            if (auto r = in_.read(buffer.data(), n); !r) {
                return r;
            }
            bytes -= n;
        }
        return {};
    }

    GzipReader& in_;
    std::uint64_t left_{0};
    std::uint64_t padding_{0};
};

/// Reads the lines of the current tar file, and the SHA-256 of all its bytes.
class LineReader {
public:
    /// Keeps the tar reader.
    explicit LineReader(TarReader& tar) noexcept : tar_(tar) {}

    /// Gives the next line without its line feed, or no value at the end of the file.
    Result<std::optional<std::string>> next() {
        while (true) {
            if (const auto end = buffer_.find('\n', start_); end != std::string::npos) {
                std::string line = buffer_.substr(start_, end - start_);
                start_ = end + 1;
                return std::optional<std::string>{std::move(line)};
            }
            buffer_.erase(0, start_);
            start_ = 0;
            std::array<char, chunk_bytes> chunk{};
            auto got = tar_.read(chunk.data(), chunk.size());
            if (!got) {
                return got.error();
            }
            if (got.value() == 0) {
                if (buffer_.empty()) {
                    return std::optional<std::string>{};
                }
                std::string line = std::move(buffer_);
                buffer_.clear();
                return std::optional<std::string>{std::move(line)};
            }
            hash_.update(std::string_view(chunk.data(), got.value()));
            buffer_.append(chunk.data(), got.value());
        }
    }

    /// Gives the hash of the bytes. Call it after the end of the file.
    [[nodiscard]] std::string hash() { return to_hex(hash_.finish()); }

private:
    TarReader& tar_;
    Sha256 hash_;
    std::string buffer_;
    std::size_t start_{0};
};

/// Reads a whole tar file as text, for the manifest (at most 16 MiB).
Result<std::string> read_text(TarReader& tar, const TarEntry& entry) {
    if (entry.size > (std::uint64_t{16} << 20U)) {
        return fail(ErrorCode::parse, "The manifest of the archive is too large.");
    }
    std::string text(static_cast<std::size_t>(entry.size), '\0');
    std::size_t at = 0;
    while (at < text.size()) {
        auto got = tar.read(text.data() + at, text.size() - at);
        if (!got) {
            return got.error();
        }
        if (got.value() == 0) {
            break;
        }
        at += got.value();
    }
    return text;
}

/// Opens an archive and reads its manifest, which must be the first file.
Result<ArchiveManifest> open_manifest(TarReader& tar) {
    auto entry = tar.next();
    if (!entry) {
        return entry.error();
    }
    if (!entry.value() || entry.value()->name != manifest_name) {
        return fail(ErrorCode::parse, "The first file of the archive is not manifest.json.");
    }
    auto text = read_text(tar, *entry.value());
    if (!text) {
        return text.error();
    }
    return parse_manifest(text.value());
}

/// Gives the table name of a table file name, or no value.
std::optional<std::string> table_of(std::string_view name) {
    if (!name.starts_with(table_folder) || !name.ends_with(table_suffix)) {
        return std::nullopt;
    }
    std::string table(name.substr(table_folder.size(), name.size() - table_folder.size() - table_suffix.size()));
    if (!is_plain_name(table)) {
        return std::nullopt;
    }
    return table;
}

// ---------------------------------------------------------------------------------------------
// Export

/// Removes the temporary files of an export on all paths.
struct TempFiles {
    std::vector<std::filesystem::path> paths;  ///< The files to remove.

    /// Removes the files.
    ~TempFiles() {
        for (const auto& path : paths) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    }

    /// Makes an object with nothing open yet.
    TempFiles() = default;
    TempFiles(const TempFiles&) = delete;
    TempFiles& operator=(const TempFiles&) = delete;
};

/// Reads the module versions of the database.
Result<std::vector<ArchiveModule>> read_modules(Connection& connection, const std::vector<std::string>& tables) {
    std::vector<ArchiveModule> modules;
    const auto has = [&](std::string_view name) {
        return std::find(tables.begin(), tables.end(), name) != tables.end();
    };
    if (has("dc_module_version")) {
        auto rows = connection.query("SELECT module, version FROM dc_module_version");
        if (!rows) {
            return rows.error();
        }
        for (const auto& row : rows.value().rows) {
            const auto* version = std::get_if<std::int64_t>(&row.at(1));
            modules.push_back({trimmed(text_of(row.at(0))), version != nullptr ? static_cast<int>(*version) : 0});
        }
    }
    // A database of the older functions without a module has its version in dc_schema_version. It
    // is the version of the library module (migrate.hpp).
    const bool has_library =
        std::any_of(modules.begin(), modules.end(), [](const ArchiveModule& m) { return m.module == legacy_module; });
    if (!has_library && has("dc_schema_version")) {
        auto rows = connection.query("SELECT MAX(version) FROM dc_schema_version");
        if (!rows) {
            return rows.error();
        }
        if (const auto* version = std::get_if<std::int64_t>(&rows.value().rows.at(0).at(0));
            version != nullptr && *version > 0) {
            modules.push_back({std::string(legacy_module), static_cast<int>(*version)});
        }
    }
    std::sort(modules.begin(), modules.end(),
              [](const ArchiveModule& a, const ArchiveModule& b) { return a.module < b.module; });
    return modules;
}

/// Writes the rows of one table to a JSON Lines file, and gives its row count and hash.
Result<ArchiveTable> export_table(Connection& connection, const std::string& table, const std::filesystem::path& path) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write the file " + path.string() + ".");
    }
    auto statement = connection.prepare("SELECT * FROM " + quote(connection.backend(), table) + " ORDER BY 1");
    if (!statement) {
        return statement.error();
    }
    Statement& s = *statement.value();
    ArchiveTable result{table, 0, {}};
    Sha256 hash;
    std::vector<std::string> columns;
    std::string line;
    while (true) {
        auto row = s.step();
        if (!row) {
            return row.error();
        }
        if (!row.value()) {
            break;
        }
        if (columns.empty()) {
            for (int i = 0; i < s.column_count(); ++i) {
                columns.push_back(lower(s.column_name(i)));
                if (!is_plain_name(columns.back())) {
                    return fail(ErrorCode::unsupported,
                                "The table " + table + " has a column name that an archive cannot hold.");
                }
            }
        }
        Json object = Json::object();
        for (int i = 0; i < s.column_count(); ++i) {
            object[columns[static_cast<std::size_t>(i)]] = json_of(s.column(i));
        }
        try {
            line = object.dump(-1, ' ', false, Json::error_handler_t::strict);
        } catch (const nlohmann::json::exception&) {
            return fail(ErrorCode::unsupported, "The table " + table + " has text that is not valid UTF-8.");
        }
        line += '\n';
        hash.update(line);
        out.write(line.data(), static_cast<std::streamsize>(line.size()));
        ++result.rows;
    }
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write the file " + path.string() + ".");
    }
    result.sha256 = to_hex(hash.finish());
    return result;
}

/// Copies a file into the archive as one tar file.
Result<void> add_file(GzipWriter& gz, std::string_view name, const std::filesystem::path& path, std::int64_t time_s) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot read the file " + path.string() + ".");
    }
    const auto header = tar_header(name, size, time_s);
    if (auto r = gz.write({header.data(), header.size()}); !r) {
        return r;
    }
    std::ifstream in(path, std::ios::binary);
    std::array<char, chunk_bytes> buffer{};
    std::uint64_t copied = 0;
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) {
            break;
        }
        if (auto r = gz.write({buffer.data(), got}); !r) {
            return r;
        }
        copied += got;
    }
    if (copied != size) {
        return fail(ErrorCode::io, "Cannot read the file " + path.string() + ".");
    }
    const std::array<char, tar_block> zeros{};
    const std::size_t padding = (tar_block - (size % tar_block)) % tar_block;
    return gz.write({zeros.data(), padding});
}

// ---------------------------------------------------------------------------------------------
// Import

/// The identity columns of the database: table to column, in lower case.
Result<std::map<std::string, std::string>> identity_columns(Connection& connection) {
    std::string_view sql;
    switch (connection.backend()) {
        case Backend::postgresql:
            sql =
                "SELECT table_name, column_name FROM information_schema.columns WHERE table_schema = current_schema() "
                "AND (is_identity = 'YES' OR column_default LIKE 'nextval(%')";
            break;
        case Backend::sqlserver:
            sql =
                "SELECT OBJECT_NAME(c.object_id), c.name FROM sys.identity_columns c "
                "JOIN sys.tables t ON t.object_id = c.object_id WHERE t.schema_id = SCHEMA_ID()";
            break;
        case Backend::firebird:
            sql =
                "SELECT RDB$RELATION_NAME, RDB$FIELD_NAME FROM RDB$RELATION_FIELDS WHERE RDB$IDENTITY_TYPE IS NOT NULL";
            break;
        default:
            // SQLite and MySQL move the counter when a row with a higher ID is inserted.
            return std::map<std::string, std::string>{};
    }
    auto rows = connection.query(sql);
    if (!rows) {
        return rows.error();
    }
    std::map<std::string, std::string> columns;
    for (const auto& row : rows.value().rows) {
        columns[lower(trimmed(text_of(row.at(0))))] = lower(trimmed(text_of(row.at(1))));
    }
    return columns;
}

/// Gives the highest value of a column, or 0 for an empty table.
Result<std::int64_t> highest(Connection& connection, const std::string& table, const std::string& column) {
    const auto b = connection.backend();
    auto rows = connection.query("SELECT MAX(" + quote(b, column) + ") FROM " + quote(b, table));
    if (!rows) {
        return rows.error();
    }
    const auto& value = rows.value().rows.at(0).at(0);
    if (const auto* number = std::get_if<std::int64_t>(&value)) {
        return *number;
    }
    if (const auto* real = std::get_if<double>(&value)) {
        return static_cast<std::int64_t>(*real);
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return detail::parse_int(*text);
    }
    return std::int64_t{0};
}

/// Inserts the rows of one table file. Gives the row count; the caller compares the hash.
Result<std::int64_t> import_rows(Connection& connection, const std::string& table, LineReader& lines) {
    const auto b = connection.backend();
    std::vector<std::string> columns;
    std::unique_ptr<Statement> insert;
    std::int64_t count = 0;
    while (true) {
        auto line = lines.next();
        if (!line) {
            return line.error();
        }
        if (!line.value()) {
            return count;
        }
        const auto row = Json::parse(*line.value(), nullptr, false);
        if (row.is_discarded() || !row.is_object()) {
            return fail(ErrorCode::parse,
                        "Row " + std::to_string(count + 1) + " of the table " + table + " is not a JSON object.");
        }
        std::vector<std::string> keys;
        std::vector<Value> values;
        for (const auto& [key, json] : row.items()) {
            auto value = value_of(json);
            if (!is_plain_name(key) || !value) {
                return fail(ErrorCode::parse,
                            "Row " + std::to_string(count + 1) + " of the table " + table + " has an invalid value.");
            }
            keys.push_back(key);
            values.push_back(std::move(*value));
        }
        if (keys.empty()) {
            return fail(ErrorCode::parse, "Row " + std::to_string(count + 1) + " of the table " + table + " is empty.");
        }
        if (!insert || keys != columns) {
            std::string sql = "INSERT INTO " + quote(b, table) + " (";
            std::string marks;
            for (std::size_t i = 0; i < keys.size(); ++i) {
                sql += (i == 0 ? "" : ", ") + quote(b, keys[i]);
                marks += i == 0 ? "?" : ", ?";
            }
            sql += ") VALUES (" + marks + ")";
            insert.reset();
            auto prepared = connection.prepare(sql);
            if (!prepared) {
                return prepared.error();
            }
            insert = std::move(prepared.value());
            columns = keys;
        }
        if (auto reset = insert->reset(); !reset) {
            return reset.error();
        }
        if (auto bound = insert->bind_all(values); !bound) {
            return bound.error();
        }
        if (auto stepped = insert->step(); !stepped) {
            return stepped.error();
        }
        ++count;
    }
}

/// Finds the schema of a module.
const ModuleSchema* find_module(std::span<const ModuleSchema> modules, std::string_view name) noexcept {
    for (const auto& m : modules) {
        if (m.module == name) {
            return &m;
        }
    }
    return nullptr;
}

}  // namespace

/// Gives the file name of an archive from the host name and the UTC time.
std::string archive_file_name(std::string_view host, std::int64_t time_ms) {
    std::string clean;
    for (const char c : host) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        clean += ok ? c : '-';
    }
    if (clean.empty()) {
        clean = "host";
    }
    // Days to a civil date (Howard Hinnant's algorithm), so that no time zone or locale is used.
    const std::int64_t seconds = time_ms >= 0 ? time_ms / 1000 : (time_ms - 999) / 1000;
    std::int64_t days = seconds >= 0 ? seconds / 86400 : (seconds - 86399) / 86400;
    const std::int64_t rest = seconds - days * 86400;
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const std::int64_t doe = days - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const std::int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const std::int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const std::int64_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    std::array<char, 128> stamp{};
    std::snprintf(stamp.data(), stamp.size(), "%04lld%02lld%02lldT%02lld%02lld%02lldZ", static_cast<long long>(year),
                  static_cast<long long>(month), static_cast<long long>(day), static_cast<long long>(rest / 3600),
                  static_cast<long long>(rest / 60 % 60), static_cast<long long>(rest % 60));
    return "deckcast-db-" + clean + "-" + stamp.data() + std::string(archive_extension);
}

/// Gives the user tables without the version tables, parents first.
Result<std::vector<std::string>> list_tables(Connection& connection) {
    auto tables = all_tables(connection);
    if (!tables) {
        return tables.error();
    }
    std::vector<std::string> names;
    for (auto& name : tables.value()) {
        if (!is_version_table(name)) {
            names.push_back(std::move(name));
        }
    }
    auto keys = foreign_keys(connection, names);
    if (!keys) {
        return keys.error();
    }
    return parents_first(names, keys.value());
}

/// Exports all tables in one snapshot transaction to "<file>.part", then renames it.
Result<ArchiveManifest> export_archive(Connection& connection, const std::filesystem::path& file,
                                       const ExportOptions& options) {
    ArchiveManifest manifest;
    manifest.created_ms = options.now_ms != 0 ? options.now_ms : system_now_ms();
    manifest.host = options.host;
    manifest.backend = connection.backend();
    TempFiles temp;
    {
        auto transaction = Transaction::begin_read(connection);
        if (!transaction) {
            return transaction.error();
        }
        auto everything = all_tables(connection);
        if (!everything) {
            return everything.error();
        }
        auto modules = read_modules(connection, everything.value());
        if (!modules) {
            return modules.error();
        }
        manifest.modules = std::move(modules.value());
        auto tables = list_tables(connection);
        if (!tables) {
            return tables.error();
        }
        for (const auto& table : tables.value()) {
            if (!is_plain_name(table)) {
                return fail(ErrorCode::unsupported, "The table name " + table + " cannot be in an archive.");
            }
            auto path = file;
            path += ".part-" + std::to_string(temp.paths.size());
            temp.paths.push_back(path);
            auto exported = export_table(connection, table, path);
            if (!exported) {
                return exported.error();
            }
            manifest.tables.push_back(std::move(exported.value()));
        }
        // The transaction only read, so a rollback ends it with no change.
        (void)transaction.value().rollback();
    }
    auto part = file;
    part += ".part";
    temp.paths.push_back(part);
    {
        GzipWriter gz;
        if (auto r = gz.open(part); !r) {
            return r.error();
        }
        const std::int64_t time_s = manifest.created_ms / 1000;
        const std::string text = manifest_json(manifest).dump(2) + "\n";
        const auto header = tar_header(manifest_name, text.size(), time_s);
        const std::array<char, tar_block> zeros{};
        if (auto r = gz.write({header.data(), header.size()}); !r) {
            return r.error();
        }
        if (auto r = gz.write(text); !r) {
            return r.error();
        }
        if (auto r = gz.write({zeros.data(), (tar_block - text.size() % tar_block) % tar_block}); !r) {
            return r.error();
        }
        for (std::size_t i = 0; i < manifest.tables.size(); ++i) {
            const std::string name = std::string(table_folder) + manifest.tables[i].name + std::string(table_suffix);
            if (auto r = add_file(gz, name, temp.paths[i], time_s); !r) {
                return r.error();
            }
        }
        // The end of a tar archive: two blocks of zeros.
        if (auto r = gz.write({zeros.data(), zeros.size()}); !r) {
            return r.error();
        }
        if (auto r = gz.write({zeros.data(), zeros.size()}); !r) {
            return r.error();
        }
        if (auto r = gz.finish(); !r) {
            return r.error();
        }
    }
    std::error_code ec;
    std::filesystem::rename(part, file, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot rename the archive to " + file.string() + ": " + ec.message());
    }
    return manifest;
}

/// Reads only the manifest.
Result<ArchiveManifest> read_archive_manifest(const std::filesystem::path& file) {
    GzipReader gz;
    if (auto r = gz.open(file); !r) {
        return r.error();
    }
    TarReader tar(gz);
    return open_manifest(tar);
}

/// Reads all tables and compares the counts and hashes with the manifest.
Result<ArchiveManifest> verify_archive(const std::filesystem::path& file) {
    GzipReader gz;
    if (auto r = gz.open(file); !r) {
        return r.error();
    }
    TarReader tar(gz);
    auto manifest = open_manifest(tar);
    if (!manifest) {
        return manifest;
    }
    for (const auto& expected : manifest.value().tables) {
        auto entry = tar.next();
        if (!entry) {
            return entry.error();
        }
        if (!entry.value() || table_of(entry.value()->name) != expected.name) {
            return fail(ErrorCode::parse, "The archive has no file for the table " + expected.name + " in its place.");
        }
        LineReader lines(tar);
        std::int64_t count = 0;
        while (true) {
            auto line = lines.next();
            if (!line) {
                return line.error();
            }
            if (!line.value()) {
                break;
            }
            ++count;
        }
        if (count != expected.rows || lines.hash() != expected.sha256) {
            return fail(ErrorCode::parse,
                        "The file of the table " + expected.name + " is not the same as in the manifest.");
        }
    }
    return manifest;
}

/// Imports an archive into an empty database: migrations to the versions of the archive, the rows
/// parents first, the identity counters, then the migrations to the last versions.
Result<ArchiveManifest> import_archive(Connection& connection, const std::filesystem::path& file,
                                       std::span<const ModuleSchema> modules) {
    const auto b = connection.backend();
    auto existing = all_tables(connection);
    if (!existing) {
        return existing.error();
    }
    if (!existing.value().empty()) {
        return fail(ErrorCode::conflict,
                    "The database has tables. An archive is imported only into an empty database.");
    }
    GzipReader gz;
    if (auto r = gz.open(file); !r) {
        return r.error();
    }
    TarReader tar(gz);
    auto manifest = open_manifest(tar);
    if (!manifest) {
        return manifest;
    }
    // 1. The schema at the versions of the archive.
    std::vector<ModuleSchema> schemas(modules.begin(), modules.end());
    // The change log is a module of dc_db, so the program does not need to give its steps.
    const bool has_change_log = std::any_of(manifest.value().modules.begin(), manifest.value().modules.end(),
                                            [](const ArchiveModule& m) { return m.module == change_log_module; });
    if (has_change_log && find_module(schemas, change_log_module) == nullptr) {
        schemas.push_back({change_log_module, detail::change_log_steps(b), LegacyVersion::ignore});
    }
    for (const auto& m : manifest.value().modules) {
        const auto* schema = find_module(schemas, m.module);
        if (schema == nullptr) {
            return fail(ErrorCode::unsupported,
                        "The archive has the module " + m.module + ", which this program does not know.");
        }
        if (m.version < 0 || static_cast<std::size_t>(m.version) > schema->steps.size()) {
            return fail(ErrorCode::unsupported, "The archive has version " + std::to_string(m.version) +
                                                    " of the module " + m.module +
                                                    ", which is newer than this program.");
        }
        if (m.version == 0) {
            continue;
        }
        auto migrated = migrate(connection, schema->module, schema->steps.first(static_cast<std::size_t>(m.version)),
                                schema->legacy);
        if (!migrated) {
            return migrated.error();
        }
    }
    auto tables = list_tables(connection);
    if (!tables) {
        return tables.error();
    }
    for (const auto& t : manifest.value().tables) {
        if (std::find(tables.value().begin(), tables.value().end(), t.name) == tables.value().end()) {
            return fail(ErrorCode::unsupported,
                        "The archive has the table " + t.name + ", which the schema of the modules does not make.");
        }
    }
    auto identities = identity_columns(connection);
    if (!identities) {
        return identities.error();
    }
    // 2. The rows, in one transaction.
    {
        auto transaction = Transaction::begin(connection);
        if (!transaction) {
            return transaction.error();
        }
        // The migrations can add rows (for example default values). The archive has its own copy.
        for (auto it = tables.value().rbegin(); it != tables.value().rend(); ++it) {
            if (auto removed = connection.run("DELETE FROM " + quote(b, *it)); !removed) {
                return removed.error();
            }
        }
        for (const auto& expected : manifest.value().tables) {
            auto entry = tar.next();
            if (!entry) {
                return entry.error();
            }
            if (!entry.value() || table_of(entry.value()->name) != expected.name) {
                return fail(ErrorCode::parse,
                            "The archive has no file for the table " + expected.name + " in its place.");
            }
            const bool identity_insert = b == Backend::sqlserver && identities.value().contains(expected.name);
            if (identity_insert) {
                if (auto on = connection.execute("SET IDENTITY_INSERT " + quote(b, expected.name) + " ON"); !on) {
                    return on.error();
                }
            }
            LineReader lines(tar);
            auto count = import_rows(connection, expected.name, lines);
            if (identity_insert) {
                (void)connection.execute("SET IDENTITY_INSERT " + quote(b, expected.name) + " OFF");
            }
            if (!count) {
                return count.error();
            }
            if (count.value() != expected.rows || lines.hash() != expected.sha256) {
                return fail(ErrorCode::parse,
                            "The file of the table " + expected.name + " is not the same as in the manifest.");
            }
        }
        if (b == Backend::postgresql) {
            for (const auto& [table, column] : identities.value()) {
                auto top = highest(connection, table, column);
                if (!top) {
                    return top.error();
                }
                auto set = connection.query("SELECT setval(pg_get_serial_sequence(?, ?), ?, false)",
                                            {quote(b, table), column, top.value() + 1});
                if (!set) {
                    return set.error();
                }
            }
        }
        if (auto committed = transaction.value().commit(); !committed) {
            return committed.error();
        }
    }
    // Firebird changes an identity with DDL, after the rows are committed. Firebird 3 gives the
    // value after the restart value, so that the next ID can be one higher than necessary.
    if (b == Backend::firebird) {
        for (const auto& [table, column] : identities.value()) {
            auto top = highest(connection, table, column);
            if (!top) {
                return top.error();
            }
            if (auto restarted =
                    connection.execute("ALTER TABLE " + quote(b, table) + " ALTER COLUMN " + quote(b, column) +
                                       " RESTART WITH " + std::to_string(top.value() + 1));
                !restarted) {
                return restarted.error();
            }
        }
    }
    // 3. The schema at the last versions of all modules.
    for (const auto& schema : schemas) {
        auto migrated = migrate(connection, schema.module, schema.steps, schema.legacy);
        if (!migrated) {
            return migrated.error();
        }
    }
    return manifest;
}

/// Imports an archive into a new SQLite database in memory.
Result<ArchiveManifest> test_restore(const std::filesystem::path& file, std::span<const ModuleSchema> sqlite_modules) {
    Config config;
    auto connection = Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return import_archive(*connection.value(), file, sqlite_modules);
}

}  // namespace dc::db
