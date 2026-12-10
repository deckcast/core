# Database archive

The database archive of `dc_db` (`deckcast/db/archive.hpp`) holds all the tables of a DeckCast database in a portable form. It restores to each back end: SQLite, MySQL and MariaDB, PostgreSQL, SQL Server and Firebird. The asset storage spec (section 17.3) gives the rules. Keep makes the nightly backups with it.

## Functions

| Function | What it does |
| --- | --- |
| `archive_file_name(host, time_ms)` | Gives `deckcast-db-<host>-<yyyymmddThhmmssZ>.dcbak`. The time is UTC. A character of the host name that is not `a` to `z`, `A` to `Z`, `0` to `9` or `-` becomes `-`. |
| `list_tables(connection)` | Gives the user tables in lower case. Each table comes after the tables that it refers to with a foreign key. |
| `export_archive(connection, file, options)` | Exports all the tables. Gives the manifest. |
| `read_archive_manifest(file)` | Reads only the manifest. |
| `verify_archive(file)` | Reads all the table files, and compares the row count and the SHA-256 hash of each with the manifest. |
| `import_archive(connection, file, modules)` | Imports the archive into an empty database. |
| `test_restore(file, sqlite_modules)` | Imports the archive into a new SQLite database in memory (the monthly restore test of spec section 17.6). |

## Format

The archive is a tar file (POSIX ustar), compressed with gzip. Each tool that reads `.tar.gz` files can open it. The files are in this order:

1. `manifest.json`.
2. `tables/<name>.jsonl` for each table, in the order of the manifest.

### manifest.json

```json
{
  "format": 1,
  "created_ms": 1796891405000,
  "host": "studio-1",
  "backend": "sqlite",
  "modules": { "assets": 3, "dc.changes": 1, "library": 4 },
  "tables": [
    { "name": "track", "rows": 12000, "sha256": "a061…" }
  ]
}
```

| Field | Contents |
| --- | --- |
| `format` | The format version. This version is 1. A reader refuses a different version with `unsupported`. |
| `created_ms` | When the export started: milliseconds since 1970, UTC. |
| `host` | The name of the computer that made the archive (`ExportOptions::host`). |
| `backend` | `sqlite`, `mysql`, `postgresql`, `sqlserver` or `firebird`. |
| `modules` | The schema version of each module, from `dc_module_version`. A database that has only `dc_schema_version` gives the module `library`. |
| `tables` | The name, the row count and the SHA-256 hash (64 lower-case hexadecimal digits) of each table file. The order puts each table after the tables that it refers to. |

The tables of the module versions (`dc_module_version` and `dc_schema_version`) are not in `tables`: the migrations make them. A SQLite full-text table and its shadow tables are not in `tables` either: the triggers of the schema fill them again when the rows are inserted.

### Table files

A table file has one JSON object for each row, and a line feed after each object (JSON Lines). The keys are the column names in lower case. The rows are in the order of the first column.

| Value in the database | JSON |
| --- | --- |
| NULL | `null` |
| Integer | A number without a decimal point |
| Double | A number with a decimal point or an exponent, with enough digits to give the same double again |
| NaN, +∞, −∞ | `{"double": "nan"}`, `{"double": "inf"}`, `{"double": "-inf"}` |
| Text | A string (UTF-8) |
| BLOB | `{"base64": "<Base64 text, RFC 4648, with padding>"}` |

Times stay as integers. The IDs stay as they are, so that the references between the tables stay correct.

The names of tables and columns are 1 to 100 characters: `a` to `z`, `0` to `9` and `_`. The export refuses other names, and the import refuses them with `parse`. The names go into SQL text, so this rule also stops SQL injection from a changed archive.

## Export

1. `Transaction::begin_read()` starts a read-only snapshot transaction (see [db.md](db.md#transactions)). All the reads see the same data, also while other programs write.
2. The export writes each table to a temporary file next to the archive, and calculates its hash.
3. The export writes the archive to `<file>.part`, and then renames it to the file. Thus a stopped export does not leave an archive that looks complete.
4. The temporary files are removed on all paths.

The export needs free disk space for the table files and for the archive. JSON text is larger than the database, but gzip makes the archive smaller than the database file in most cases.

## Import

`import_archive()` takes the migration steps of each module for the back end of the target. The change log (`dc.changes`) is a module of `dc_db`: its steps are included.

1. The database must have no tables. Otherwise the import gives `conflict`. Thus an import never mixes rows with an existing database.
2. Each module of the archive is migrated to the version in the archive. A module that is not in `modules` gives `unsupported`. A version that is higher than the last step of the module gives `unsupported`: a newer program made the archive.
3. In one transaction:
   1. The rows that the migrations added (for example default rows) are removed. The archive has its own copy of them.
   2. The rows of each table are inserted, in the order of the manifest. SQL Server uses `SET IDENTITY_INSERT` for a table with an identity column.
   3. The row count and the hash of each table file are compared with the manifest. A difference gives `parse`, and the transaction rolls back.
   4. PostgreSQL: each sequence is set after the highest ID of its column.
4. Firebird: each identity column restarts after the highest ID. Firebird 3 can skip one ID after this step. SQLite and MySQL move their counters when the rows are inserted.
5. All modules are migrated to their last version. Thus an archive of an older program restores into a newer program.

When the import fails after step 2, the database has the schema but no rows. Remove the database (or its tables) before the next import.

## Encryption

The archive itself is not encrypted. The backup plans of Keep encrypt it before it leaves the computer (spec section 17.3, item 6).

## Errors

| Code | Cause |
| --- | --- |
| `not_found` | The archive file does not exist. |
| `io` | A file cannot be written or renamed. |
| `parse` | The archive is not gzip or tar data, it ends too early, the manifest is not valid, a name is not valid, or a row count or hash is different from the manifest. |
| `conflict` | The target database has tables. |
| `unsupported` | A different format version, an unknown module, a module version that is too new, a table that the schema does not make, or a name or text (not UTF-8) that an archive cannot hold. |
