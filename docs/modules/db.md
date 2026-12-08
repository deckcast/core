# dc_db

`dc_db` is layer 3 of core. It gives one database API for all back ends: connections, prepared statements with bound values, transactions, schema migrations and a connection pool. It uses `dc_base`. `dc_library` keeps the music library in it.

SQLite is the default back end, and the only back end in this version. The MySQL and MariaDB, PostgreSQL and SQL Server back ends come later, behind the same API. The database clients are private dependencies: the public headers do not include their headers.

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

## Connection pool

`ConnectionPool::create(config, max)` makes a pool and opens the first connection. `acquire()` lends an idle connection, or opens a new one below the maximum, or waits. A wait that ends at the timeout gives `conflict`. When a lease is destroyed with a transaction open, the transaction is rolled back.

A SQLite database in memory is private to one connection. Thus its pool has a maximum of 1.

## Errors

| Code | SQLite cause |
| --- | --- |
| `conflict` | A constraint failed (unique key, foreign key, NOT NULL), or the database is locked after the busy timeout. |
| `io` | The file cannot be opened or written, it is read-only, or it is not a database. |
| `not_found` | The file does not exist and `create` is `false`. |
| `invalid_argument` | The SQL is not correct, a parameter index is out of range, or `prepare()` got more than one statement. |
| `unsupported` | The back end is not in this build, or the schema is newer than the program. |

## Tests

The ThreadSanitizer builds use `tools/tsan.supp`. SQLite reads the WAL index header without a lock and checks it with a checksum. ThreadSanitizer reports this as a data race, but it is the design of WAL mode.

## Build

vcpkg installs SQLite with the `fts5` feature (full-text search), which `dc_library` uses. Without vcpkg (`DC_FETCH_DEPS=ON`), `FetchContent` gets the SQLite amalgamation and builds it with `SQLITE_ENABLE_FTS5`. SQLite is in the public domain.
