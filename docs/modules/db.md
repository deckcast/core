# dc_db

`dc_db` is layer 3 of core. It gives one database API for all back ends: connections, prepared statements with bound values, transactions, schema migrations and a connection pool. It uses `dc_base`. `dc_library` keeps the music library in it.

SQLite is the default back end. MySQL and MariaDB, PostgreSQL and SQL Server are optional back ends behind the same API. A Firebird back end comes later. The database clients are private dependencies: the public headers do not include their headers.

| Back end | Build option | Client library |
| --- | --- | --- |
| SQLite | always | SQLite |
| MySQL and MariaDB | `DC_WITH_MYSQL` | MariaDB Connector/C |
| PostgreSQL | `DC_WITH_POSTGRESQL` | libpq |
| SQL Server | `DC_WITH_SQLSERVER` | ODBC |

Windows 9x builds have SQLite only.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/db/connection.hpp` | `Value`, `Blob`, `Backend`, `Config`, `Connection`, `Statement`, `Rows` and `Transaction` |
| `deckcast/db/migrate.hpp` | `Migration`, `migrate` and `schema_version` |
| `deckcast/db/pool.hpp` | `ConnectionPool` and its `Lease` |

These classes are not for the audio thread, because they allocate and do file or network I/O.

## Threads

A `Connection` and its statements are for one thread at a time. To use a database from more than one thread, use a `ConnectionPool`. Each thread takes a `Lease`, uses the connection and destroys the lease.

## Values

`Value` holds one of: NULL (`nullptr`), a 64-bit integer, a `double`, UTF-8 text or a `Blob`. Use `std::int64_t{5}` for an integer literal, so that the type is clear.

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
| `port` | 0 | The port. 0 gives the default: 3306, 5432 or 1433. |
| `database` | empty | The database name. |
| `user`, `password` | empty | The login. |
| `connect_timeout` | 10 s | How long to wait for the server when the connection opens. |
| `busy_timeout` | 5 s | How long a statement waits for a row lock. MySQL uses whole seconds, at least 1. |
| `odbc_driver` | empty | SQL Server: the ODBC driver name. Empty gives "ODBC Driver 18 for SQL Server". |
| `trust_server_certificate` | `false` | SQL Server: accept a self-signed TLS certificate. For test servers only. |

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

A SQLite transaction is `BEGIN IMMEDIATE`: it takes the write lock at the start. Thus two writers do not both fail later when each tries to get the write lock.

## Migrations

A schema is a list of `Migration` steps. Each step has a version (1, 2, 3 and so on), a description and SQL. `migrate()` runs the steps that the database does not have yet. Each step runs in a transaction with the update of the version, so a failed step changes nothing.

The version is in the table `dc_schema_version`. When the database has a higher version than the last step, `migrate()` gives `unsupported`: a newer program made the database.

Each back end needs its own steps, because the SQL dialects are different.

## Server back ends

All back ends use `?` for parameters. The back ends change the SQL text where the server needs it. The schema SQL is different for each back end, but the API is the same.

| Topic | MySQL and MariaDB | PostgreSQL | SQL Server |
| --- | --- | --- | --- |
| Parameters | `?` | changed to `$1`, `$2` and so on | `?` |
| Text | `utf8mb4` | UTF-8 | UTF-16 (`NVARCHAR`), converted |
| Quoted names | `"name"` (`ANSI_QUOTES`) | `"name"` | `"name"` or `[name]` |
| `last_insert_id()` | `LAST_INSERT_ID()` | `lastval()` | `@@IDENTITY` |
| `changes()` | rows that match, also with no change | changed rows | changed rows |

Important differences:

- MySQL commits the open transaction before a DDL statement, for example `CREATE TABLE`. Do not put DDL in a transaction that must roll back. The migration steps of a MySQL schema must each be safe to run again.
- The MySQL session uses the SQL mode `ANSI_QUOTES,PIPES_AS_CONCAT,NO_BACKSLASH_ESCAPES,STRICT_ALL_TABLES,NO_ZERO_DATE,NO_ENGINE_SUBSTITUTION`. Thus `"` quotes a name, `||` joins text and `\` is not an escape character, as in standard SQL.
- The PostgreSQL change of `?` to `$n` does not read dollar-quoted text (`$$ ... $$`). Use `execute()` for SQL with dollar quotes, for example a function body.
- `prepare()` on SQL Server does not stop a batch of more than one statement. Give it one statement.
- `begin()` fails when a transaction is open, on all back ends.
- Integer columns give `std::int64_t`. Floating-point columns give `double`. `DECIMAL` and `NUMERIC` give `double`. Date and time columns give text.

## Connection pool

`ConnectionPool::create(config, max)` makes a pool and opens the first connection. `acquire()` lends an idle connection, or opens a new one below the maximum, or waits. A wait that ends at the timeout gives `conflict`. When a lease is destroyed with a transaction open, the transaction is rolled back.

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

## Tests

`dc_db_tests` has the tests `Backends/Server.*`. They run on each server back end that the build has, when an environment variable names a test server. Otherwise they are skipped.

### Test servers

| Variable | Server |
| --- | --- |
| `DC_TEST_MYSQL` | MySQL or MariaDB |
| `DC_TEST_POSTGRESQL` | PostgreSQL |
| `DC_TEST_SQLSERVER` | SQL Server |

The value is `key=value;` pairs. The keys are `host`, `port`, `database`, `user`, `password`, `driver` (the ODBC driver) and `trust` (`1` accepts a self-signed certificate). Example:

```
DC_TEST_POSTGRESQL="host=127.0.0.1;port=5432;database=deckcast_test;user=deckcast;password=deckcast"
DC_TEST_SQLSERVER="host=127.0.0.1;port=1433;database=master;user=sa;password=DeckCast-Test-1;driver=FreeTDS;trust=1"
```

The tests make and remove tables with names that start with `dc_test_`, and the table `dc_schema_version`. Use a database for tests only. The `linux-servers` CI job runs MariaDB 11, PostgreSQL 16 and SQL Server 2022 in service containers. It uses the FreeTDS ODBC driver for SQL Server.

The ThreadSanitizer builds use `tools/tsan.supp`. SQLite reads the WAL index header without a lock and checks it with a checksum. ThreadSanitizer reports this as a data race, but it is the design of WAL mode.

## Build

vcpkg installs SQLite with the `fts5` feature (full-text search), which `dc_library` uses. Without vcpkg (`DC_FETCH_DEPS=ON`), `FetchContent` gets the SQLite amalgamation and builds it with `SQLITE_ENABLE_FTS5`. SQLite is in the public domain.

The server back ends need their client libraries. See [building.md](../building.md#database-server-back-ends) and [licensing.md](../licensing.md).
