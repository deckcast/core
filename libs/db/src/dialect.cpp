// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "dialect.hpp"

#include <deckcast/base/text.hpp>

#include <array>
#include <cctype>

namespace dc::db::detail {

namespace {

using text::ascii_upper;

/// SQLite: a file on this computer.
class SqliteDialect final : public Dialect {
public:
    /// Gives Backend::sqlite.
    Backend backend() const noexcept override { return Backend::sqlite; }
    /// Gives "sqlite".
    std::string_view key() const noexcept override { return "sqlite"; }
    /// Gives "SQLite".
    std::string_view name() const noexcept override { return "SQLite"; }

    /// Gives the words that are different from the standard.
    SchemaWords schema_words() const noexcept override {
        SchemaWords w;
        w.id = "INTEGER PRIMARY KEY";
        return w;
    }

    /// Has no lock clause: BEGIN IMMEDIATE already locks the database for writes.
    std::string lock_row_sql(std::string_view table) const override {
        return "SELECT id FROM " + std::string(table) + " WHERE id = ?";
    }

    /// Counts the tables in sqlite_master.
    std::string_view table_count_sql() const noexcept override {
        return "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name = ?";
    }

    /// Lists the tables of the main schema. pragma_table_list marks the shadow tables of full-text search as
    /// "shadow" and the full-text tables as "virtual". The triggers of the schema fill them again on import.
    std::string_view user_tables_sql() const noexcept override {
        return "SELECT name FROM pragma_table_list WHERE schema = 'main' AND type = 'table' "
               "AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\'";
    }

    /// Gives an empty text: SQLite lists the foreign keys of each table.
    std::string_view foreign_keys_sql() const noexcept override { return {}; }

    /// Lists the referenced tables of one table with pragma_foreign_key_list.
    std::string_view table_foreign_keys_sql() const noexcept override {
        return "SELECT DISTINCT \"table\" FROM pragma_foreign_key_list(?)";
    }
};

/// MySQL and MariaDB.
class MysqlDialect final : public Dialect {
public:
    /// Gives Backend::mysql.
    Backend backend() const noexcept override { return Backend::mysql; }
    /// Gives "mysql".
    std::string_view key() const noexcept override { return "mysql"; }
    /// Gives "MySQL".
    std::string_view name() const noexcept override { return "MySQL"; }

    /// Gives the words that are different from the standard.
    SchemaWords schema_words() const noexcept override {
        SchemaWords w;
        // The step must be safe to run again, because MySQL commits at each table.
        w.table = "CREATE TABLE IF NOT EXISTS";
        w.id = "BIGINT AUTO_INCREMENT PRIMARY KEY";
        w.end = " ENGINE = InnoDB DEFAULT CHARSET = utf8mb4";
        w.foreign_key_indexes = true;
        return w;
    }

    /// Uses back quotes.
    std::string quote(std::string_view identifier) const override { return "`" + std::string(identifier) + "`"; }

    /// Counts the tables of the current database. The names can be in upper case on some file systems.
    std::string_view table_count_sql() const noexcept override {
        return "SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() "
               "AND LOWER(table_name) = ?";
    }

    /// Lists the base tables of the current database.
    std::string_view user_tables_sql() const noexcept override {
        return "SELECT table_name FROM information_schema.tables WHERE table_schema = DATABASE() "
               "AND table_type = 'BASE TABLE'";
    }

    /// Lists the foreign keys from information_schema.
    std::string_view foreign_keys_sql() const noexcept override {
        return "SELECT table_name, referenced_table_name FROM information_schema.key_column_usage "
               "WHERE table_schema = DATABASE() AND referenced_table_name IS NOT NULL";
    }

    /// Gives true: each DDL statement commits on MySQL.
    bool ddl_commits() const noexcept override { return true; }
};

/// PostgreSQL.
class PostgresqlDialect final : public Dialect {
public:
    /// Gives Backend::postgresql.
    Backend backend() const noexcept override { return Backend::postgresql; }
    /// Gives "postgresql".
    std::string_view key() const noexcept override { return "postgresql"; }
    /// Gives "PostgreSQL".
    std::string_view name() const noexcept override { return "PostgreSQL"; }

    /// Counts the tables of the current schema.
    std::string_view table_count_sql() const noexcept override {
        return "SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = current_schema() "
               "AND table_name = ?";
    }

    /// Lists the base tables of the current schema.
    std::string_view user_tables_sql() const noexcept override {
        return "SELECT table_name FROM information_schema.tables WHERE table_schema = current_schema() "
               "AND table_type = 'BASE TABLE'";
    }

    /// Lists the foreign keys from pg_constraint.
    std::string_view foreign_keys_sql() const noexcept override {
        return "SELECT cl.relname, pr.relname FROM pg_constraint c JOIN pg_class cl ON cl.oid = c.conrelid "
               "JOIN pg_class pr ON pr.oid = c.confrelid JOIN pg_namespace n ON n.oid = cl.relnamespace "
               "WHERE c.contype = 'f' AND n.nspname = current_schema()";
    }

    /// Lists the identity and serial columns of the current schema.
    std::string_view identity_columns_sql() const noexcept override {
        return "SELECT table_name, column_name FROM information_schema.columns WHERE table_schema = current_schema() "
               "AND (is_identity = 'YES' OR column_default LIKE 'nextval(%')";
    }

    /// Gives IdentityReset::in_transaction: a sequence changes in the transaction of the rows.
    IdentityReset identity_reset() const noexcept override { return IdentityReset::in_transaction; }

    /// Sets the sequence of the column with setval.
    Result<void> reset_identity(Connection& connection, std::string_view table, std::string_view column,
                                s64 next) const override {
        auto set = connection.query("SELECT setval(pg_get_serial_sequence(?, ?), ?, false)",
                                    {quote(table), std::string(column), next});
        if (!set) {
            return set.error();
        }
        return {};
    }
};

/// Microsoft SQL Server.
class SqlserverDialect final : public Dialect {
public:
    /// Gives Backend::sqlserver.
    Backend backend() const noexcept override { return Backend::sqlserver; }
    /// Gives "sqlserver".
    std::string_view key() const noexcept override { return "sqlserver"; }
    /// Gives "SQL Server".
    std::string_view name() const noexcept override { return "SQL Server"; }

    /// Gives the words that are different from the standard.
    SchemaWords schema_words() const noexcept override {
        SchemaWords w;
        w.id = "BIGINT IDENTITY(1,1) PRIMARY KEY";
        w.text = "NVARCHAR";
        return w;
    }

    /// Uses square brackets.
    std::string quote(std::string_view identifier) const override { return "[" + std::string(identifier) + "]"; }

    /// Uses OFFSET and FETCH: SQL Server has no LIMIT.
    std::string_view limit_clause() const noexcept override { return " OFFSET 0 ROWS FETCH NEXT ? ROWS ONLY"; }

    /// Uses table hints: SQL Server has no FOR UPDATE outside a cursor. UPDLOCK stays until the transaction ends.
    std::string lock_row_sql(std::string_view table) const override {
        return "SELECT id FROM " + std::string(table) + " WITH (UPDLOCK, ROWLOCK) WHERE id = ?";
    }

    /// Uses OBJECT_ID: SQL Server has no CREATE TABLE IF NOT EXISTS.
    std::string create_table_if_missing(std::string_view table, std::string_view columns) const override {
        return "IF OBJECT_ID(N'" + std::string(table) + "', N'U') IS NULL CREATE TABLE " + std::string(table) + " (" +
               std::string(columns) + ")";
    }

    /// Counts the tables in sys.tables.
    std::string_view table_count_sql() const noexcept override {
        return "SELECT COUNT(*) FROM sys.tables WHERE LOWER(name) = ?";
    }

    /// Lists the user tables of the default schema.
    std::string_view user_tables_sql() const noexcept override {
        return "SELECT name FROM sys.tables WHERE schema_id = SCHEMA_ID() AND is_ms_shipped = 0";
    }

    /// Lists the foreign keys from sys.foreign_keys.
    std::string_view foreign_keys_sql() const noexcept override {
        return "SELECT OBJECT_NAME(parent_object_id), OBJECT_NAME(referenced_object_id) FROM sys.foreign_keys "
               "WHERE schema_id = SCHEMA_ID()";
    }

    /// Lists the identity columns of the default schema.
    std::string_view identity_columns_sql() const noexcept override {
        return "SELECT OBJECT_NAME(c.object_id), c.name FROM sys.identity_columns c "
               "JOIN sys.tables t ON t.object_id = c.object_id WHERE t.schema_id = SCHEMA_ID()";
    }

    /// Uses SET IDENTITY_INSERT. An insert with the IDs also moves the counter.
    std::string identity_insert_sql(std::string_view table, bool on) const override {
        return "SET IDENTITY_INSERT " + quote(table) + (on ? " ON" : " OFF");
    }
};

/// Firebird, as a server or embedded.
class FirebirdDialect final : public Dialect {
public:
    /// Gives Backend::firebird.
    Backend backend() const noexcept override { return Backend::firebird; }
    /// Gives "firebird".
    std::string_view key() const noexcept override { return "firebird"; }
    /// Gives "Firebird".
    std::string_view name() const noexcept override { return "Firebird"; }

    /// Gives the words that are different from the standard.
    SchemaWords schema_words() const noexcept override {
        SchemaWords w;
        w.foreign_key_indexes = true;
        return w;
    }

    /// Uses double quotes in upper case: Firebird keeps unquoted names in upper case.
    std::string quote(std::string_view identifier) const override { return "\"" + ascii_upper(identifier) + "\""; }

    /// Uses OFFSET and FETCH.
    std::string_view limit_clause() const noexcept override { return " OFFSET 0 ROWS FETCH NEXT ? ROWS ONLY"; }

    /// Uses WITH LOCK, which waits for the other transaction and then reads the new row.
    std::string lock_row_sql(std::string_view table) const override {
        return "SELECT id FROM " + std::string(table) + " WHERE id = ? WITH LOCK";
    }

    /// Uses an EXECUTE BLOCK: Firebird has no CREATE TABLE IF NOT EXISTS.
    std::string create_table_if_missing(std::string_view table, std::string_view columns) const override {
        return "EXECUTE BLOCK AS BEGIN IF (NOT EXISTS (SELECT 1 FROM RDB$RELATIONS WHERE RDB$RELATION_NAME = '" +
               ascii_upper(table) + "')) THEN EXECUTE STATEMENT 'CREATE TABLE " + std::string(table) + " (" +
               std::string(columns) + ")'; END";
    }

    /// Counts the tables in RDB$RELATIONS. Firebird pads the names.
    std::string_view table_count_sql() const noexcept override {
        return "SELECT COUNT(*) FROM RDB$RELATIONS WHERE LOWER(TRIM(RDB$RELATION_NAME)) = ?";
    }

    /// Lists the user tables that are not views.
    std::string_view user_tables_sql() const noexcept override {
        return "SELECT RDB$RELATION_NAME FROM RDB$RELATIONS WHERE COALESCE(RDB$SYSTEM_FLAG, 0) = 0 "
               "AND RDB$VIEW_BLR IS NULL AND COALESCE(RDB$RELATION_TYPE, 0) = 0";
    }

    /// Lists the foreign keys from the relation constraints.
    std::string_view foreign_keys_sql() const noexcept override {
        return "SELECT rc.RDB$RELATION_NAME, pk.RDB$RELATION_NAME FROM RDB$RELATION_CONSTRAINTS rc "
               "JOIN RDB$REF_CONSTRAINTS ref ON ref.RDB$CONSTRAINT_NAME = rc.RDB$CONSTRAINT_NAME "
               "JOIN RDB$RELATION_CONSTRAINTS pk ON pk.RDB$CONSTRAINT_NAME = ref.RDB$CONST_NAME_UQ "
               "WHERE rc.RDB$CONSTRAINT_TYPE = 'FOREIGN KEY'";
    }

    /// Lists the identity columns.
    std::string_view identity_columns_sql() const noexcept override {
        return "SELECT RDB$RELATION_NAME, RDB$FIELD_NAME FROM RDB$RELATION_FIELDS WHERE RDB$IDENTITY_TYPE IS NOT NULL";
    }

    /// Gives IdentityReset::after_commit: Firebird changes an identity with DDL.
    IdentityReset identity_reset() const noexcept override { return IdentityReset::after_commit; }

    /// Restarts the identity. Firebird 3 gives the value after the restart value, so that the next ID can be one
    /// higher than necessary.
    Result<void> reset_identity(Connection& connection, std::string_view table, std::string_view column,
                                s64 next) const override {
        return connection.execute("ALTER TABLE " + quote(table) + " ALTER COLUMN " + quote(column) + " RESTART WITH " +
                                  std::to_string(next));
    }
};

const SqliteDialect sqlite_dialect;          ///< The SQLite dialect.
const MysqlDialect mysql_dialect;            ///< The MySQL dialect.
const PostgresqlDialect postgresql_dialect;  ///< The PostgreSQL dialect.
const SqlserverDialect sqlserver_dialect;    ///< The SQL Server dialect.
const FirebirdDialect firebird_dialect;      ///< The Firebird dialect.

/// All dialects, in the order of Backend.
const std::array<const Dialect*, 5> all_dialects{&sqlite_dialect, &mysql_dialect, &postgresql_dialect,
                                                 &sqlserver_dialect, &firebird_dialect};

}  // namespace

/// Releases the dialect. The destructor is here, so that the vtable of Dialect is in one object file.
Dialect::~Dialect() = default;

/// Uses double quotes, as the SQL standard says.
std::string Dialect::quote(std::string_view identifier) const {
    return "\"" + std::string(identifier) + "\"";
}

/// Gives " LIMIT ?".
std::string_view Dialect::limit_clause() const noexcept {
    return " LIMIT ?";
}

/// Gives SELECT ... FOR UPDATE.
std::string Dialect::lock_row_sql(std::string_view table) const {
    return "SELECT id FROM " + std::string(table) + " WHERE id = ? FOR UPDATE";
}

/// Gives CREATE TABLE IF NOT EXISTS.
std::string Dialect::create_table_if_missing(std::string_view table, std::string_view columns) const {
    return "CREATE TABLE IF NOT EXISTS " + std::string(table) + " (" + std::string(columns) + ")";
}

/// Gives an empty text.
std::string_view Dialect::table_foreign_keys_sql() const noexcept {
    return {};
}

/// Gives an empty text.
std::string_view Dialect::identity_columns_sql() const noexcept {
    return {};
}

/// Gives an empty text.
std::string Dialect::identity_insert_sql(std::string_view /*table*/, bool /*on*/) const {
    return {};
}

/// Gives IdentityReset::none.
IdentityReset Dialect::identity_reset() const noexcept {
    return IdentityReset::none;
}

/// Does nothing.
Result<void> Dialect::reset_identity(Connection& /*connection*/, std::string_view /*table*/,
                                     std::string_view /*column*/, s64 /*next*/) const {
    return {};
}

/// Gives the standard words.
SchemaWords Dialect::schema_words() const noexcept {
    return {};
}

/// Gives false.
bool Dialect::ddl_commits() const noexcept {
    return false;
}

/// Finds the dialect of the back end in the table.
const Dialect& dialect_of(Backend backend) noexcept {
    for (const Dialect* d : all_dialects) {
        if (d->backend() == backend) {
            return *d;
        }
    }
    return sqlite_dialect;
}

/// Compares the key with the key of each dialect.
std::optional<Backend> backend_of_key(std::string_view key) noexcept {
    for (const Dialect* d : all_dialects) {
        if (d->key() == key) {
            return d->backend();
        }
    }
    return std::nullopt;
}

}  // namespace dc::db::detail
