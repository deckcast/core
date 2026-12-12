// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The portable database archive (asset storage spec, section 17.3): an export of all the tables of
/// a DeckCast database that restores to each back end. Thus an archive is a backup, and it can also
/// move a station from SQLite to PostgreSQL.
///
/// The archive is a tar file, compressed with gzip. Its first file is manifest.json. Then there is
/// one file for each table, "tables/<name>.jsonl", with one JSON object for each row. See
/// docs/modules/db.md for the format.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::db {

/// The version of the archive format that this build writes and reads.
inline constexpr int archive_format = 1;

/// The file name extension of an archive.
inline constexpr std::string_view archive_extension = ".dcbak";

/// One table of an archive.
struct ArchiveTable {
    std::string name;    ///< The table name, in lower case.
    s64 rows{0};         ///< The number of rows.
    std::string sha256;  ///< The SHA-256 hash of the table file, as 64 lower-case hexadecimal digits.
};

/// The schema version of one module in an archive.
struct ArchiveModule {
    std::string module;  ///< The module name, for example "library" or "assets".
    int version{0};      ///< The schema version of the module.
};

/// The contents of manifest.json.
struct ArchiveManifest {
    int format{archive_format};          ///< The archive format version.
    s64 created_ms{0};                   ///< When the export started, in milliseconds since 1970 (UTC).
    std::string host;                    ///< The name of the computer that made the archive.
    Backend backend{Backend::sqlite};    ///< The back end of the exported database.
    std::vector<ArchiveModule> modules;  ///< The schema version of each module, by name.
    std::vector<ArchiveTable> tables;    ///< The tables, parents before the tables that refer to them.
};

/// The settings of an export.
struct ExportOptions {
    std::string host;  ///< The name of this computer, for the manifest.
    s64 now_ms{0};     ///< The time of the export. 0 gives the system clock.
};

/// The schema of one module, for an import: its migration steps for the back end of the target.
struct ModuleSchema {
    std::string_view module;                      ///< The module name.
    std::span<const Migration> steps;             ///< All the steps of the module, from version 1.
    LegacyVersion legacy{LegacyVersion::ignore};  ///< As for migrate().
};

/// Gives the file name of an archive: "deckcast-db-<host>-<yyyymmddThhmmssZ>.dcbak". Characters of
/// the host name that are not a to z, A to Z, 0 to 9 or "-" become "-".
[[nodiscard]] std::string archive_file_name(std::string_view host, s64 time_ms);

/// Gives the user tables of the database, in lower case, with each table after the tables that it
/// refers to with a foreign key. The tables of the module versions and of SQLite full-text search
/// are not in the list.
[[nodiscard]] Result<std::vector<std::string>> list_tables(Connection& connection);

/// Exports all the tables to an archive file, in one read-only snapshot transaction
/// (Connection::begin_read()). The archive is first written to "<file>.part", and then renamed.
/// Gives the manifest.
[[nodiscard]] Result<ArchiveManifest> export_archive(Connection& connection, const std::filesystem::path& file,
                                                     const ExportOptions& options = {});

/// Reads the manifest of an archive. It does not read the tables.
[[nodiscard]] Result<ArchiveManifest> read_archive_manifest(const std::filesystem::path& file);

/// Reads all of an archive and compares the row count and the hash of each table with the
/// manifest. A difference gives ErrorCode::parse. Gives the manifest.
[[nodiscard]] Result<ArchiveManifest> verify_archive(const std::filesystem::path& file);

/// Imports an archive into an empty database (section 17.3, item 5).
///
/// 1. The database must have no tables, else ErrorCode::conflict.
/// 2. Each module of the archive is migrated to the version in the archive. A module of the archive
///    that is not in modules gives ErrorCode::unsupported, and so does a version that is higher than
///    the last step of the module.
/// 3. The rows are inserted in one transaction, parents first. The rows that the migrations added
///    are replaced. The identity counters are set after the highest ID.
/// 4. All modules are migrated to their last version.
///
/// A row count or a hash that is different from the manifest gives ErrorCode::parse, and the
/// transaction of step 3 is rolled back. Gives the manifest.
[[nodiscard]] Result<ArchiveManifest> import_archive(Connection& connection, const std::filesystem::path& file,
                                                     std::span<const ModuleSchema> modules);

/// Tests that an archive restores (section 17.6, item 3): imports it into a new SQLite database in
/// memory with the SQLite steps of the modules. Gives the manifest.
[[nodiscard]] Result<ArchiveManifest> test_restore(const std::filesystem::path& file,
                                                   std::span<const ModuleSchema> sqlite_modules);

}  // namespace dc::db
