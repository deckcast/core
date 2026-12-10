// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/archive.hpp>
#include <deckcast/db/changes.hpp>

#include "db_test_util.hpp"

#include <gtest/gtest.h>
#include <zlib.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::db::ArchiveManifest;
using dc::db::Blob;
using dc::db::Connection;
using dc::db::Migration;
using dc::db::ModuleSchema;
using dc::db::Value;
using dc::db::test::TempDatabase;

// A module with two tables: a_item refers to z_group, so that the order of the names is not the
// order of the foreign keys. z_group has a full-text table that its triggers fill.
constexpr std::string_view v1 = R"(
CREATE TABLE z_group (id INTEGER PRIMARY KEY, name TEXT NOT NULL, data BLOB, value REAL, parent_id INTEGER REFERENCES z_group (id));
CREATE TABLE a_item (id INTEGER PRIMARY KEY, group_id INTEGER NOT NULL REFERENCES z_group (id), note TEXT);
CREATE VIRTUAL TABLE z_group_fts USING fts5 (name, content = 'z_group', content_rowid = 'id');
CREATE TRIGGER z_group_fts_insert AFTER INSERT ON z_group BEGIN
    INSERT INTO z_group_fts (rowid, name) VALUES (new.id, new.name);
END;
INSERT INTO z_group (id, name) VALUES (1, 'default group');
)";
constexpr std::string_view v2 = "CREATE INDEX a_item_group ON a_item (group_id)";
constexpr std::string_view v3 = "ALTER TABLE a_item ADD COLUMN rank INTEGER NOT NULL DEFAULT 5";

constexpr Migration steps_v2[] = {{1, "tables", v1}, {2, "index", v2}};
constexpr Migration steps_v3[] = {{1, "tables", v1}, {2, "index", v2}, {3, "rank", v3}};

/// Gives a BLOB from text.
Blob blob_of(std::string_view text) {
    Blob blob(text.size());
    std::memcpy(blob.data(), text.data(), text.size());
    return blob;
}

/// Makes a database file with the module at version 2, rows of all value types and a change log.
void fill(Connection& db) {
    ASSERT_TRUE(dc::db::migrate(db, "test.archive", steps_v2).ok());
    ASSERT_TRUE(dc::db::install_change_log(db).ok());
    const std::string binary("\0\x01\xff\n\"x", 6);
    ASSERT_TRUE(db.run("INSERT INTO z_group (id, name, data, value, parent_id) VALUES (?, ?, ?, ?, ?)",
                       {std::int64_t{7}, std::string("Ünïcode \"line\"\nnext"), blob_of(binary), 0.1, std::int64_t{1}})
                    .ok());
    ASSERT_TRUE(db.run("INSERT INTO z_group (id, name, data, value) VALUES (?, ?, ?, ?)",
                       {std::int64_t{9}, std::string("big"), nullptr, std::numeric_limits<double>::infinity()})
                    .ok());
    ASSERT_TRUE(db.run("INSERT INTO a_item (id, group_id, note) VALUES (?, ?, ?)",
                       {std::numeric_limits<std::int64_t>::max(), std::int64_t{7}, nullptr})
                    .ok());
    ASSERT_TRUE(db.run("INSERT INTO a_item (id, group_id, note) VALUES (?, ?, ?)",
                       {std::int64_t{-3}, std::int64_t{9}, std::string("minus")})
                    .ok());
    auto log = dc::db::ChangeLog::open(db, "test");
    ASSERT_TRUE(log.ok());
    ASSERT_TRUE(log.value().record("test.archive", "group", 7, dc::db::ChangeType::insert).ok());
}

/// Gives all the rows of a table as text, for a comparison.
std::string dump(Connection& db, const std::string& sql) {
    auto rows = db.query(sql);
    EXPECT_TRUE(rows.ok()) << (rows.ok() ? "" : rows.error().message);
    std::string out;
    if (!rows.ok()) {
        return out;
    }
    for (const auto& row : rows.value().rows) {
        for (const auto& value : row) {
            std::visit(
                [&](const auto& v) {
                    using T = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<T, std::nullptr_t>) {
                        out += "null";
                    } else if constexpr (std::is_same_v<T, std::string>) {
                        out += "s:" + v;
                    } else if constexpr (std::is_same_v<T, Blob>) {
                        out += "b:" + std::to_string(v.size());
                        for (const auto byte : v) {
                            out += "," + std::to_string(std::to_integer<int>(byte));
                        }
                    } else {
                        out += std::to_string(v);
                    }
                },
                value);
            out += "|";
        }
        out += "\n";
    }
    return out;
}

/// Reads a whole file.
std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes a whole file.
void write_file(const std::filesystem::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

/// Gives the tar data of a gzip archive.
std::string gunzip(const std::string& data) {
    z_stream z{};
    EXPECT_EQ(inflateInit2(&z, 15 + 32), Z_OK);
    std::string out;
    std::vector<char> buffer(1 << 16);
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    z.avail_in = static_cast<uInt>(data.size());
    int result = Z_OK;
    while (result == Z_OK) {
        z.next_out = reinterpret_cast<Bytef*>(buffer.data());
        z.avail_out = static_cast<uInt>(buffer.size());
        result = inflate(&z, Z_NO_FLUSH);
        out.append(buffer.data(), buffer.size() - z.avail_out);
    }
    EXPECT_EQ(result, Z_STREAM_END);
    inflateEnd(&z);
    return out;
}

/// Compresses tar data as gzip.
std::string gzip(const std::string& data) {
    z_stream z{};
    EXPECT_EQ(deflateInit2(&z, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY), Z_OK);
    std::string out(deflateBound(&z, static_cast<uLong>(data.size())), '\0');
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    z.avail_in = static_cast<uInt>(data.size());
    z.next_out = reinterpret_cast<Bytef*>(out.data());
    z.avail_out = static_cast<uInt>(out.size());
    EXPECT_EQ(deflate(&z, Z_FINISH), Z_STREAM_END);
    out.resize(out.size() - z.avail_out);
    deflateEnd(&z);
    return out;
}

/// An archive file in the temporary folder, removed at the end of the test.
class ArchiveFile {
public:
    /// Takes a name that is unique to the test.
    explicit ArchiveFile(std::string_view name)
        : path_(std::filesystem::temp_directory_path() / ("dc_db_test_" + std::string(name) + ".dcbak")) {
        std::filesystem::remove(path_);
    }

    /// Removes the file.
    ~ArchiveFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }

    ArchiveFile(const ArchiveFile&) = delete;
    ArchiveFile& operator=(const ArchiveFile&) = delete;

    /// Gives the path.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// The archive name has the host and the UTC time, and only safe characters.
TEST(Archive, FileName) {
    EXPECT_EQ(dc::db::archive_file_name("studio-1", 1796891405000), "deckcast-db-studio-1-20261210T083005Z.dcbak");
    EXPECT_EQ(dc::db::archive_file_name("a b/../c", 0), "deckcast-db-a-b----c-19700101T000000Z.dcbak");
    EXPECT_EQ(dc::db::archive_file_name("", -1000), "deckcast-db-host-19691231T235959Z.dcbak");
}

/// The table list has the parents first and no version or full-text tables.
TEST(Archive, ListTables) {
    auto db = dc::db::test::open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(dc::db::migrate(*db, "test.archive", steps_v2).ok());
    auto tables = dc::db::list_tables(*db);
    ASSERT_TRUE(tables.ok()) << tables.error().message;
    EXPECT_EQ(tables.value(), (std::vector<std::string>{"z_group", "a_item"}));
}

/// An export and an import give the same rows, the full-text index and the last schema version.
TEST(Archive, RoundTrip) {
    TempDatabase source_file("archive_source");
    auto source = Connection::open(source_file.config());
    ASSERT_TRUE(source.ok());
    fill(*source.value());
    ArchiveFile archive("round_trip");
    dc::db::ExportOptions options;
    options.host = "studio-1";
    options.now_ms = 1796891405000;
    auto exported = dc::db::export_archive(*source.value(), archive.path(), options);
    ASSERT_TRUE(exported.ok()) << exported.error().message;
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(archive.path()).concat(".part")));
    const ArchiveManifest& m = exported.value();
    EXPECT_EQ(m.host, "studio-1");
    EXPECT_EQ(m.created_ms, 1796891405000);
    ASSERT_EQ(m.tables.size(), 3U);
    EXPECT_EQ(m.tables[0].name, "dc_change");
    EXPECT_EQ(m.tables[1].name, "z_group");
    EXPECT_EQ(m.tables[1].rows, 3);
    EXPECT_EQ(m.tables[2].name, "a_item");
    ASSERT_EQ(m.modules.size(), 2U);
    EXPECT_EQ(m.modules[0].module, "dc.changes");
    EXPECT_EQ(m.modules[1].module, "test.archive");
    EXPECT_EQ(m.modules[1].version, 2);

    auto read = dc::db::read_archive_manifest(archive.path());
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_EQ(read.value().tables[2].sha256, m.tables[2].sha256);
    EXPECT_TRUE(dc::db::verify_archive(archive.path()).ok());

    auto target = dc::db::test::open_memory();
    ASSERT_TRUE(target);
    const ModuleSchema modules[] = {{"test.archive", steps_v3}};
    auto imported = dc::db::import_archive(*target, archive.path(), modules);
    ASSERT_TRUE(imported.ok()) << imported.error().message;
    const std::string groups = "SELECT id, name, data, value, parent_id FROM z_group ORDER BY id";
    EXPECT_EQ(dump(*target, groups), dump(*source.value(), groups));
    EXPECT_EQ(dump(*target, "SELECT id, group_id, note FROM a_item ORDER BY id"),
              dump(*source.value(), "SELECT id, group_id, note FROM a_item ORDER BY id"));
    EXPECT_EQ(dump(*target, "SELECT module, entity, entity_id FROM dc_change"),
              dump(*source.value(), "SELECT module, entity, entity_id FROM dc_change"));
    // The step after the archive version ran on the imported rows.
    EXPECT_EQ(dc::db::schema_version(*target, "test.archive").value(), 3);
    EXPECT_EQ(dump(*target, "SELECT rank FROM a_item WHERE id = -3"), "5|\n");
    // The triggers filled the full-text table again.
    EXPECT_EQ(dump(*target, "SELECT rowid FROM z_group_fts WHERE z_group_fts MATCH 'next'"), "7|\n");
    // A new row gets an ID after the highest ID.
    ASSERT_TRUE(target->run("INSERT INTO z_group (name) VALUES ('new')").ok());
    EXPECT_EQ(target->last_insert_id(), 10);

    auto tested = dc::db::test_restore(archive.path(), modules);
    EXPECT_TRUE(tested.ok()) << tested.error().message;
}

/// A NaN and the infinities go through JSON.
TEST(Archive, SpecialDoubles) {
    auto source = dc::db::test::open_memory();
    ASSERT_TRUE(source);
    ASSERT_TRUE(dc::db::migrate(*source, "test.archive", steps_v2).ok());
    ASSERT_TRUE(source
                    ->run("INSERT INTO z_group (id, name, value) VALUES (2, 'minus', ?)",
                          {-std::numeric_limits<double>::infinity()})
                    .ok());
    ASSERT_TRUE(source->run("INSERT INTO z_group (id, name, value) VALUES (3, 'tiny', ?)", {5e-324}).ok());
    ArchiveFile archive("doubles");
    ASSERT_TRUE(dc::db::export_archive(*source, archive.path()).ok());
    auto target = dc::db::test::open_memory();
    const ModuleSchema modules[] = {{"test.archive", steps_v2}};
    auto imported = dc::db::import_archive(*target, archive.path(), modules);
    ASSERT_TRUE(imported.ok()) << imported.error().message;
    auto rows = target->query("SELECT value FROM z_group WHERE id IN (2, 3) ORDER BY id");
    ASSERT_TRUE(rows.ok());
    EXPECT_EQ(std::get<double>(rows.value().rows[0][0]), -std::numeric_limits<double>::infinity());
    EXPECT_EQ(std::get<double>(rows.value().rows[1][0]), 5e-324);
}

/// An import refuses a database with tables, an unknown module and a module version that is too new.
TEST(Archive, ImportRefusals) {
    auto source = dc::db::test::open_memory();
    ASSERT_TRUE(source);
    ASSERT_TRUE(dc::db::migrate(*source, "test.archive", steps_v3).ok());
    ArchiveFile archive("refusals");
    ASSERT_TRUE(dc::db::export_archive(*source, archive.path()).ok());

    const ModuleSchema older[] = {{"test.archive", steps_v2}};
    auto target = dc::db::test::open_memory();
    EXPECT_EQ(dc::db::import_archive(*target, archive.path(), older).error().code, ErrorCode::unsupported);
    target = dc::db::test::open_memory();
    EXPECT_EQ(dc::db::import_archive(*target, archive.path(), {}).error().code, ErrorCode::unsupported);
    const ModuleSchema modules[] = {{"test.archive", steps_v3}};
    EXPECT_EQ(dc::db::import_archive(*source, archive.path(), modules).error().code, ErrorCode::conflict);
    EXPECT_EQ(dc::db::read_archive_manifest(archive.path().string() + ".missing").error().code, ErrorCode::not_found);
}

/// A changed row, a changed manifest and a short file are found.
TEST(Archive, DamagedArchives) {
    auto source = dc::db::test::open_memory();
    ASSERT_TRUE(source);
    ASSERT_TRUE(dc::db::migrate(*source, "test.archive", steps_v2).ok());
    ASSERT_TRUE(source->run("INSERT INTO a_item (id, group_id, note) VALUES (1, 1, 'hello')").ok());
    ArchiveFile archive("damaged");
    ASSERT_TRUE(dc::db::export_archive(*source, archive.path()).ok());
    const std::string tar = gunzip(read_file(archive.path()));
    const ModuleSchema modules[] = {{"test.archive", steps_v2}};

    // A changed row, with the same size, so that the tar header stays valid.
    std::string changed = tar;
    const auto at = changed.find("hello");
    ASSERT_NE(at, std::string::npos);
    changed[at + 4] = 'p';
    write_file(archive.path(), gzip(changed));
    EXPECT_TRUE(dc::db::read_archive_manifest(archive.path()).ok());
    EXPECT_EQ(dc::db::verify_archive(archive.path()).error().code, ErrorCode::parse);
    auto target = dc::db::test::open_memory();
    EXPECT_EQ(dc::db::import_archive(*target, archive.path(), modules).error().code, ErrorCode::parse);
    // The rows of the failed import were rolled back.
    EXPECT_EQ(dump(*target, "SELECT COUNT(*) FROM a_item"), "0|\n");

    // A table name in the manifest that is not a plain name.
    std::string renamed = tar;
    const auto name = renamed.find("\"a_item\"");
    ASSERT_NE(name, std::string::npos);
    renamed.replace(name, 8, "\"a;item\"");
    write_file(archive.path(), gzip(renamed));
    EXPECT_EQ(dc::db::read_archive_manifest(archive.path()).error().code, ErrorCode::parse);

    // A short archive.
    write_file(archive.path(), gzip(tar.substr(0, tar.size() / 2)));
    EXPECT_EQ(dc::db::verify_archive(archive.path()).error().code, ErrorCode::parse);
    write_file(archive.path(), "not gzip");
    EXPECT_EQ(dc::db::read_archive_manifest(archive.path()).error().code, ErrorCode::parse);
}

/// A read transaction keeps its snapshot while a different connection writes (SQLite WAL mode).
TEST(Archive, ReadSnapshot) {
    TempDatabase file("archive_snapshot");
    auto reader = Connection::open(file.config());
    auto writer = Connection::open(file.config());
    ASSERT_TRUE(reader.ok() && writer.ok());
    ASSERT_TRUE(writer.value()->execute("CREATE TABLE t (i INTEGER)").ok());
    ASSERT_TRUE(writer.value()->run("INSERT INTO t (i) VALUES (1)").ok());
    auto transaction = dc::db::Transaction::begin_read(*reader.value());
    ASSERT_TRUE(transaction.ok()) << transaction.error().message;
    EXPECT_EQ(dump(*reader.value(), "SELECT COUNT(*) FROM t"), "1|\n");
    ASSERT_TRUE(writer.value()->run("INSERT INTO t (i) VALUES (2)").ok());
    EXPECT_EQ(dump(*reader.value(), "SELECT COUNT(*) FROM t"), "1|\n");
    ASSERT_TRUE(transaction.value().rollback().ok());
    EXPECT_EQ(dump(*reader.value(), "SELECT COUNT(*) FROM t"), "2|\n");
}

}  // namespace
