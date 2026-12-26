# dc_db

`dc_db` is layer 3 of core. It gives one database API for all back ends: connections, prepared statements with bound values, transactions, schema migrations and a connection pool. It uses `dc_base`, and zlib for the database archive. `dc_library` keeps the music library in it.

SQLite is the default back end. MySQL and MariaDB, PostgreSQL, SQL Server and Firebird are optional back ends behind the same API. The database clients are private dependencies: the public headers do not include their headers.

| Back end | Build option | Client library |
| --- | --- | --- |
| SQLite | always | SQLite |
| MySQL and MariaDB | `DC_WITH_MYSQL` | MariaDB Connector/C |
| PostgreSQL | `DC_WITH_POSTGRESQL` | libpq |
| SQL Server | `DC_WITH_SQLSERVER` | ODBC |
| Firebird (server or embedded) | `DC_WITH_FIREBIRD` | fbclient, loaded when the program runs |

Windows 9x builds have SQLite only.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/db/connection.hpp` | `Value`, `Blob`, `Backend`, `Config`, `Connection`, `Statement`, `Rows`, `Transaction`, `Batch`, `run_one()` and `lock_row()` |
| `deckcast/db/migrate.hpp` | `Migration`, `migrate` and `schema_version` |
| `deckcast/db/pool.hpp` | `ConnectionPool` and its `Lease` |
| `deckcast/db/profile.hpp` | `Profile`, `find_profile`, `open_profile` and the connection strings |
| `deckcast/db/changes.hpp` | `ChangeLog`, `ChangeReader` and `Change` |
| `deckcast/db/change_tracked.hpp` | `ChangeTracked`, the base class of a store that records its changes |
| `deckcast/db/store_link.hpp` | `StoreLink`: the base class that connects a window to a store on a worker thread |
| `deckcast/db/portable_schema.hpp` | `PortableSchema`: a schema with one SQL text for all back ends |
| `deckcast/db/read_rows.hpp` | `read_rows()` and `read_row()`: read the rows of a query into structures. `enum_value()` and `column_enum()`: enumerations in the database |
| `deckcast/db/archive.hpp` | `export_archive`, `import_archive`, `verify_archive`, `read_archive_manifest`, `test_restore`, `list_tables` and `archive_file_name` |

These classes are not for the audio thread, because they allocate and do file or network I/O.

## Threads

A `Connection` and its statements are for one thread at a time. To use a database from more than one thread, use a `ConnectionPool`. Each thread takes a `Lease`, uses the connection and destroys the lease.

## Values

`Value` holds one of: NULL (`nullptr`), a 64-bit integer, an `f64`, UTF-8 text or a `Blob`. Use `s64{5}` for an integer literal, so that the type is clear.

## Connect

`Connection::open(config)` opens a connection. `Config` has these SQLite settings:

| Setting | Default | Effect |
| --- | --- | --- |
| `file` | empty | The database file. An empty path gives a private database in memory. |
| `read_only` | `false` | Opens the file for reading only. |
| `create` | `true` | Makes the file when it does not exist. When `false`, a missing file gives `not_found`. |
| `wal` | `true` | Uses write-ahead logging, so that readers do not stop a writer. Set it to `false` for a file on a network share. |
| `busy_timeout` | 5 s | How long a statement waits for a lock that another connection holds. |

Each SQLite connection has foreign keys on. In WAL mode, `synchronous` is `NORMAL`.

These settings are for the server back ends:

| Setting | Default | Effect |
| --- | --- | --- |
| `host` | empty | The host name or address of the server. |
| `port` | 0 | The port. 0 gives the default: 3306, 5432, 1433 or 3050. |
| `database` | empty | The database name. |
| `user`, `password` | empty | The login. |
| `connect_timeout` | 10 s | How long to wait for the server when the connection opens. |
| `busy_timeout` | 5 s | How long a statement waits for a row lock. MySQL uses whole seconds, at least 1. |
| `odbc_driver` | empty | SQL Server: the ODBC driver name. Empty gives "ODBC Driver 18 for SQL Server". |
| `trust_server_certificate` | `false` | SQL Server: accept a self-signed TLS certificate. For test servers only. |
| `firebird_client` | empty | Firebird: the fbclient library to load. Empty gives `fbclient.dll`, `libfbclient.dylib` or `libfbclient.so.2`. |

`has_backend()` tells if the build has a back end. `open()` gives `unsupported` for a back end that the build does not have.

## Statements

`prepare()` prepares one statement. Parameters are `?` in the SQL text, for all back ends. Parameter indexes start at 1. Column indexes start at 0.

```cpp
auto insert = db->prepare("INSERT INTO track (path, title) VALUES (?, ?)");
const dc::db::Value values[] = {std::string(path), std::string(title)};
insert.value()->bind_all(values);
insert.value()->step();
insert.value()->reset();
```

- `step()` gives `true` when a row is ready, and `false` at the end.
- `reset()` makes the statement ready to run again and removes the bound values.
- `column()` gives a `Value`. `column_int()`, `column_double()` and `column_text()` convert the value.
- Destroy all statements before their connection.

`execute()` runs a script of one or more statements without parameters. `run()` runs one statement with values and gives the number of changed rows. `query()` gives all the rows of one query as `Rows`.

## Transactions

`Transaction::begin(connection)` starts a transaction. `commit()` commits it. When the `Transaction` is destroyed before `commit()`, it rolls back. Thus an early return or an error does not leave a transaction open.

`Batch::begin(connection)` starts a transaction only when the connection has none. `commit()` commits only the transaction that the `Batch` started. Thus a function that writes many rows is one transaction, and it also runs inside a transaction of the caller. `run_one(connection, sql, values, message)` runs a statement that must change one row, and gives `not_found` with the message when it changes none.

`lock_row(connection, table, id, message)` locks one row until the end of the transaction. Call it first in a transaction that reads and then writes, for example "add a request when the guest has none". Two programs that lock the same row do this one after the other, and the second one reads the changes of the first one. The table needs the key column `id`. SQLite needs no lock, because its transaction already has the write lock.

A SQLite transaction is `BEGIN IMMEDIATE`: it takes the write lock at the start. Thus two writers do not both fail later when each tries to get the write lock.

`Transaction::begin_read(connection)` starts a read-only transaction that sees one snapshot of the database. Use it for a long read that must be consistent, for example an export. Other connections can write during the transaction.

| Back end | Read transaction |
| --- | --- |
| SQLite | `BEGIN DEFERRED`. The first read takes the snapshot. Writers continue in WAL mode. |
| PostgreSQL | `REPEATABLE READ READ ONLY` |
| MySQL and MariaDB | `REPEATABLE READ` with `START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY` |
| SQL Server | `SNAPSHOT` when the database has `ALLOW_SNAPSHOT_ISOLATION ON`. Otherwise `SERIALIZABLE`: then writers wait until the transaction ends. The level goes back to `READ COMMITTED` after the transaction. |
| Firebird | A read-only snapshot transaction (`isc_tpb_concurrency`) |

## Migrations

A schema is a list of `Migration` steps. Each step has a version (1, 2, 3 and so on), a description and SQL. `migrate()` runs the steps that the database does not have yet. Each step runs in a transaction with the update of the version, so a failed step changes nothing.

The version is in the table `dc_schema_version`. When the database has a higher version than the last step, `migrate()` gives `unsupported`: a newer program made the database.

Each back end needs its own steps, because the SQL dialects are different.

### Modules

One database can hold the tables of many modules: the music library and the tables of each DeckCast program. `migrate(connection, module, steps)` keeps a version for each module in the table `dc_module_version`. Thus a new version of Air does not change the version of the tables of Floor. `schema_version(connection, module)` gives the version of a module, or 0.

- A module name has 1 to 100 characters: `a` to `z`, `0` to `9`, `.`, `_` and `-`. Use the name of the program or library, for example `library`, `air` or `floor.cues`. `is_valid_module()` checks a name.
- Many programs can migrate the same database at the same time. Each step updates the version of its module first, with a condition on the old version. The row lock stops a second program, which then finds the step done and continues. On MySQL and MariaDB, a DDL statement ends the transaction, so the module migration also takes a named lock (`GET_LOCK`) for each module.
- `LegacyVersion::adopt` starts a new module from the version in `dc_schema_version`. Only `dc_library` uses it, for databases of older programs.

The functions without a module still use `dc_schema_version`.

## Database archive

`archive.hpp` exports a database to a portable archive and imports it again (asset storage spec, section 17.3). The archive restores to each back end. Thus it is a backup, and it can also move a database from SQLite to PostgreSQL. Keep makes the backups with it. For the steps and the format, see [db-archive.md](db-archive.md).

## Shared database

All DeckCast programs (Air, Floor, Ripper, Label and Vox) can use one database. A station or a venue sets one database profile, and all the programs use it. Without a profile, the programs share one SQLite file of the user.

### Profile

`find_profile()` gives the profile of the program. It uses the first of these that exists:

1. The connection string in the environment variable `DECKCAST_DATABASE`.
2. The profile file in the environment variable `DECKCAST_DATABASE_PROFILE`. The file must exist.
3. `database.json` in the settings folder of the user (`user_profile_path()`).
4. `database.json` in the settings folder for all users (`system_profile_path()`).
5. The SQLite file `deckcast.sqlite` in the data folder of the user (`default_database_file()`).

A file that exists but is not correct gives an error. Thus a program does not use a different database without a message. `Profile::origin` tells which one was used. See [base.md](base.md#folders) for the folders.

A profile file is JSON:

```json
{
  "name": "Studio A",
  "backend": "postgresql",
  "host": "db.example.org",
  "database": "deckcast",
  "user": "studio_a",
  "password_env": "DECKCAST_DB_PASSWORD"
}
```

| Key | Value |
| --- | --- |
| `name` | A name for people. |
| `backend` | `sqlite`, `mysql` (or `mariadb`), `postgresql` (or `postgres`), `sqlserver` (or `mssql`) or `firebird`. |
| `file`, `host`, `port`, `database`, `user` | As in `Config`. |
| `driver`, `trust`, `client` | `odbc_driver`, `trust_server_certificate` and `firebird_client` of `Config`. |
| `wal`, `read_only`, `busy_timeout_ms`, `connect_timeout_s` | As in `Config`. |
| `password_env` | The environment variable with the password. |
| `password_file` | A file with the password on its first line. Only the user must be able to read it. |

A profile file does not keep a password: a `password` key gives `invalid_argument`. `save_profile()` does not write the password. Keys that the program does not know are ignored, for newer programs.

A connection string has the same keys as `key=value;` pairs, and it can have `password`. Example: `DECKCAST_DATABASE="backend=mariadb;host=10.0.0.5;database=deckcast;user=air;password=secret"`. `parse_connection_string()` reads it.

`resolve(profile)` gives the `Config` with the password. `open_profile(profile)` resolves the profile, makes the folder of a SQLite or embedded Firebird file, and opens the connection.

### Change log

When one program changes a row of the shared database, the other programs must show the change. The change log does this. It is the table `dc_change`, which the module `dc.changes` makes on all back ends.

- `ChangeLog::open(connection, origin)` makes the table when it is missing and prepares the insert. `record(module, entity, id, type)` records a change at the current time. Record the change in the transaction of the change of the row, so that both are permanent or neither is. A change does not hold the data of the row: a reader reads the row again.
- `ChangeReader` reads the new changes. Make it with `latest_change_id()` after the program reads its data, then call `poll()` from time to time, for example each second. `poll()` gives the changes in the order of their IDs, also the changes of this program: skip them by their origin.
- On a server, two transactions can commit in a different order than their IDs. Thus `ChangeReader` keeps each missing ID below the newest ID that it read (a gap), and reads the gaps again until they are older than `gap_timeout` (10 s). A gap that does not fill is a transaction that rolled back.
- `ChangeTracked` is the base class of a store that records its changes, for example `Library`, `AssetStore` and `NightStore`. It owns the connection and the change log. `logged_one()` changes one row and records the change in one transaction.
- `PortableSchema` makes the migration steps of each back end from one text. The text has marks for the words that are different, for example `{ID}` for the type of the key. `dc_venue` and `dc_broadcast` use it.
- `ChangeLog::prune(before_ms)` removes the changes that are older than the time, and records a prune mark. A reader that did not read the removed changes gets `ChangeBatch::reload`: the program must then read all its data again.

| Column | Contents |
| --- | --- |
| `id` | The automatic key. It increases with each change. |
| `module`, `entity`, `entity_id` | The row that changed, for example `library`, `track`, 42. |
| `change_type` | 1: insert, 2: update, 3: remove. |
| `changed_at_ms` | The time of the change, in ms since 1970 (UTC). |
| `origin` | The program that made the change, for example `ripper`. |

### Store link

`StoreLink<Store, Selection, View>` connects a window to a store. It does all the database work on a worker thread, one piece at a time. Thus a slow network does not stop the window.

1. Derive a class. `Selection` tells which rows the window shows, and `View` is all that it shows.
2. Write `connection_of()`, `concerns()` and `read()`.
3. Call `stop_worker()` in the destructor of the class.
4. Call `poll()` each second on the UI thread.

- `edit()` does a change and then reads the view again, also when the change failed. The changes run in the order of the calls. When a change fails, the selection stays.
- `poll()` reads the change log. The link reads the view again when `concerns()` is true for a change, or after the refresh time.
- When the connection is lost, `on_connection` gets one text. It gets an empty text when the connection is back.

`dc_broadcast_ui` and `dc_venue_ui` use this class.

## Server back ends

All back ends use `?` for parameters. The back ends change the SQL text where the server needs it. The schema SQL is different for each back end, but the API is the same.

| Topic | MySQL and MariaDB | PostgreSQL | SQL Server | Firebird |
| --- | --- | --- | --- | --- |
| Parameters | `?` | changed to `$1`, `$2` and so on | `?` | `?` |
| Text | `utf8mb4` | UTF-8 | UTF-16 (`NVARCHAR`), converted | UTF8 |
| Quoted names | `"name"` (`ANSI_QUOTES`) | `"name"` | `"name"` or `[name]` | `"name"` |
| `last_insert_id()` | `LAST_INSERT_ID()` | `lastval()` | `@@IDENTITY` | a hidden `RETURNING` of the identity column |
| `changes()` | rows that match, also with no change | changed rows | changed rows | rows that match |
| Query rows | read at once | read at once | read at once | read one by one |

Important differences:

- MySQL commits the open transaction before a DDL statement, for example `CREATE TABLE`. Do not put DDL in a transaction that must roll back. The migration steps of a MySQL schema must each be safe to run again.
- The MySQL session uses the SQL mode `ANSI_QUOTES,PIPES_AS_CONCAT,NO_BACKSLASH_ESCAPES,STRICT_ALL_TABLES,NO_ZERO_DATE,NO_ENGINE_SUBSTITUTION`. Thus `"` quotes a name, `||` joins text and `\` is not an escape character, as in standard SQL.
- The PostgreSQL change of `?` to `$n` does not read dollar-quoted text (`$$ ... $$`). Use `execute()` for SQL with dollar quotes, for example a function body.
- `prepare()` on SQL Server does not stop a batch of more than one statement. Give it one statement.
- `begin()` fails when a transaction is open, on all back ends.
- A statement can run while a query on the same connection still has rows to read, on all back ends.
- Integer columns give `s64`. Floating-point columns give `f64`. `DECIMAL` and `NUMERIC` give `f64`. Date and time columns give text.

### SQL dialects

The SQL text that is different for each back end is in one internal class, `detail::Dialect` (`src/dialect.hpp`). There is one subclass for each back end. The archive, the migrations and the change log call `detail::dialect_of(backend)` and do not use a switch on the back end. The dialects are in all builds, also without the client library of a back end.

| Function | Use |
| --- | --- |
| `key()`, `name()` | The key in profiles and manifests, and the name for people |
| `quote(name)` | A quoted table or column name |
| `limit_clause()` | `LIMIT ?` or `OFFSET 0 ROWS FETCH NEXT ? ROWS ONLY` |
| `create_table_if_missing(table, columns)` | `CREATE TABLE IF NOT EXISTS`, or the SQL Server and Firebird form |
| `table_count_sql()`, `user_tables_sql()`, `foreign_keys_sql()`, `table_foreign_keys_sql()`, `identity_columns_sql()` | The catalog queries |
| `identity_insert_sql()`, `identity_reset()`, `reset_identity()` | How the archive import keeps the IDs |
| `ddl_commits()` | True for MySQL: a migration runs its SQL first and takes a named lock |

To add a back end, add a `Dialect` subclass in `src/dialect.cpp` and put it in the table of dialects.

## Firebird

The Firebird back end uses the C API of fbclient. dc_db loads fbclient when the first Firebird connection opens. Thus the build needs no Firebird files, and a program without fbclient can still use the other back ends: `open()` then gives `unsupported`. Firebird 3 and later are supported.

- **Server.** Set `host`, `port` (0 gives 3050), `database` (a path on the server or an alias), `user` and `password`.
- **Embedded.** Leave `host` empty and set `file`. fbclient then opens the file with the embedded engine, which must be installed next to fbclient (the `plugins` folder). When the file does not exist and `create` is `true`, `open()` makes it with page size 16384 and the UTF8 character set.

Firebird runs each statement in a transaction. When no transaction of the API is open, the connection uses its own transaction and commits after each statement, so each statement is permanent at once, as in the other back ends. While a query has rows to read, the connection uses "commit retaining", which keeps the query open. `commit()` and `rollback()` close the open queries of the connection.

The transactions are READ COMMITTED with record versions: a reader does not wait for a writer. A writer waits for a locked row up to `busy_timeout`, in whole seconds, then gets `conflict`.

Other points:

- `execute()` splits a script at each `;` outside quotes, comments and `BEGIN ... END` blocks, and runs one statement at a time. Do not use `SET TERM`.
- `last_insert_id()`: an `INSERT ... VALUES` into a table with an identity column gets a hidden `RETURNING` clause. Other inserts do not change `last_insert_id()`.
- Column names without lower-case letters become lower case, because Firebird gives unquoted names in upper case. Names longer than 31 bytes are cut, because the C API has room for 31 bytes.
- On Firebird 4 and later, the connection sets `INT128` to `BIGINT`, `DECFLOAT` to `DOUBLE PRECISION` and times with a time zone to times without (`SET BIND ... TO LEGACY`).
- Text parameters go as `VARCHAR`, up to 32765 bytes. For longer values, use a `BLOB` column: a `BLOB` parameter gets a BLOB of any size.
- `BLOB SUB_TYPE TEXT` gives text. Other BLOBs give a `Blob`.

## Connection pool

`ConnectionPool::create(config, max)` makes a pool and opens the first connection. `acquire()` lends an idle connection, or opens a new one below the maximum, or waits. A wait that ends at the timeout gives `conflict`. When a lease is destroyed with a transaction open, the transaction is rolled back.

The pool uses `dc::ObjectPool` of `dc_base`.

A SQLite database in memory is private to one connection. Thus its pool has a maximum of 1.

## Errors

| Code | SQLite cause | Server cause |
| --- | --- | --- |
| `conflict` | A constraint failed (unique key, foreign key, NOT NULL), or the database is locked after the busy timeout. | A constraint failed, a lock wait ended at the busy timeout, a deadlock, or a serialization failure. |
| `io` | The file cannot be opened or written, it is read-only, or it is not a database. | The server cannot be reached, the connection was lost, or the login failed. |
| `not_found` | The file does not exist and `create` is `false`. | The database does not exist. |
| `invalid_argument` | The SQL is not correct, a parameter index is out of range, or `prepare()` got more than one statement. | The SQL is not correct, a table or column does not exist, a value does not fit, or a parameter index is out of range. |
| `unsupported` | The back end is not in this build, or the schema is newer than the program. | The same. |
| `internal` | | An error that has no other code. The message has the text of the server. |

## Benchmarks

`dc_db_bench` measures inserts and lookups of tracks, the SQL text changes of the server back ends, `ChangeLog::record()` for 1000 changes in one transaction, `ChangeReader::poll()` with no new changes and with 1000 new changes, and `migrate()` of a module that is up to date. Each program polls about once a second, and migrates each module when it starts.

## Tests

`archive_test.cpp` tests the archive on SQLite: a round trip with all value types, a full-text table and a newer schema, the refusals, and damaged archives. `Backends/Server.Archive` exports from each server back end, imports into the same server and into SQLite, and checks the identity counters. It runs only when the test database has no other tables.

`dc_db_tests` has the tests `Backends/Server.*`. They run on each server back end that the build has, when an environment variable names a test server. Otherwise they are skipped.

### Test servers

| Variable | Server |
| --- | --- |
| `DC_TEST_MYSQL` | MySQL or MariaDB |
| `DC_TEST_POSTGRESQL` | PostgreSQL |
| `DC_TEST_SQLSERVER` | SQL Server |
| `DC_TEST_FIREBIRD` | Firebird server |
| `DC_TEST_FIREBIRD_EMBEDDED` | `1` runs the test of the embedded Firebird engine |

The value is `key=value;` pairs. The keys are `host`, `port`, `database`, `user`, `password`, `driver` (the ODBC driver), `trust` (`1` accepts a self-signed certificate) and `client` (the fbclient library). Example:

```
DC_TEST_POSTGRESQL="host=127.0.0.1;port=5432;database=deckcast_test;user=deckcast;password=deckcast"
DC_TEST_SQLSERVER="host=127.0.0.1;port=1433;database=master;user=sa;password=DeckCast-Test-1;driver=FreeTDS;trust=1"
```

The tests make and remove tables with names that start with `dc_test_`, and the tables `dc_schema_version`, `dc_module_version` and `dc_change`. Use a database for tests only. The `linux-servers` CI job runs MariaDB 11, PostgreSQL 16, SQL Server 2022 and Firebird 5 in service containers. It uses the FreeTDS ODBC driver for SQL Server, and fbclient and the embedded engine of Ubuntu for Firebird.

The ThreadSanitizer builds use `tools/tsan.supp`. SQLite reads the WAL index header without a lock and checks it with a checksum. ThreadSanitizer reports this as a data race, but it is the design of WAL mode.

## Build

vcpkg installs zlib. Without vcpkg, the build uses the zlib of the system (`zlib1g-dev` on Debian and Ubuntu; macOS has it). zlib has the zlib licence.

vcpkg installs SQLite with the `fts5` feature (full-text search), which `dc_library` uses. Without vcpkg (`DC_FETCH_DEPS=ON`), `FetchContent` gets the SQLite amalgamation and builds it with `SQLITE_ENABLE_FTS5`. SQLite is in the public domain.

The server back ends need their client libraries. See [building.md](../building.md#database-server-back-ends) and [licensing.md](../licensing.md).
