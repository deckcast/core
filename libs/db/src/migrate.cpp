// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/migrate.hpp>

#include <optional>
#include <string>
#include <utility>

namespace dc::db {

namespace {

/// Gives the SQL that makes the table of the schema version when it does not exist. SQL Server and
/// Firebird do not have CREATE TABLE IF NOT EXISTS.
std::string_view create_version_table(Backend backend) noexcept {
    if (backend == Backend::firebird) {
        return "EXECUTE BLOCK AS BEGIN "
               "IF (NOT EXISTS (SELECT 1 FROM RDB$RELATIONS WHERE RDB$RELATION_NAME = 'DC_SCHEMA_VERSION')) THEN "
               "EXECUTE STATEMENT 'CREATE TABLE dc_schema_version (version INTEGER NOT NULL)'; END";
    }
    if (backend == Backend::sqlserver) {
        return "IF OBJECT_ID(N'dc_schema_version', N'U') IS NULL "
               "CREATE TABLE dc_schema_version (version INTEGER NOT NULL)";
    }
    return "CREATE TABLE IF NOT EXISTS dc_schema_version (version INTEGER NOT NULL)";
}

/// Makes the version table and its one row when they do not exist.
Result<void> ensure_version_table(Connection& connection) {
    if (auto made = connection.execute(create_version_table(connection.backend())); !made) {
        return made;
    }
    auto rows = connection.query("SELECT COUNT(*) FROM dc_schema_version");
    if (!rows) {
        return rows.error();
    }
    const auto* count = std::get_if<std::int64_t>(&rows.value().rows.at(0).at(0));
    if (count == nullptr || *count == 0) {
        if (auto inserted = connection.run("INSERT INTO dc_schema_version (version) VALUES (0)"); !inserted) {
            return inserted.error();
        }
    }
    return {};
}

/// Gives the SQL that makes the table of the module versions when it does not exist.
std::string_view create_module_table(Backend backend) noexcept {
    if (backend == Backend::firebird) {
        return "EXECUTE BLOCK AS BEGIN "
               "IF (NOT EXISTS (SELECT 1 FROM RDB$RELATIONS WHERE RDB$RELATION_NAME = 'DC_MODULE_VERSION')) THEN "
               "EXECUTE STATEMENT 'CREATE TABLE dc_module_version (module VARCHAR(100) NOT NULL PRIMARY KEY, "
               "version INTEGER NOT NULL)'; END";
    }
    if (backend == Backend::sqlserver) {
        return "IF OBJECT_ID(N'dc_module_version', N'U') IS NULL "
               "CREATE TABLE dc_module_version (module VARCHAR(100) NOT NULL PRIMARY KEY, version INTEGER NOT NULL)";
    }
    return "CREATE TABLE IF NOT EXISTS dc_module_version (module VARCHAR(100) NOT NULL PRIMARY KEY, "
           "version INTEGER NOT NULL)";
}

/// Gives the SQL that counts the tables with the name. The name is a parameter in lower case.
std::string_view count_tables_sql(Backend backend) noexcept {
    switch (backend) {
        case Backend::sqlite: return "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name = ?";
        case Backend::mysql:
            return "SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() "
                   "AND LOWER(table_name) = ?";
        case Backend::postgresql:
            return "SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = current_schema() "
                   "AND table_name = ?";
        case Backend::sqlserver: return "SELECT COUNT(*) FROM sys.tables WHERE LOWER(name) = ?";
        case Backend::firebird: return "SELECT COUNT(*) FROM RDB$RELATIONS WHERE LOWER(TRIM(RDB$RELATION_NAME)) = ?";
    }
    return "";
}

/// Tells if a table exists, without making it. The name is in lower case.
Result<bool> table_exists(Connection& connection, std::string_view name) {
    auto rows = connection.query(count_tables_sql(connection.backend()), {std::string(name)});
    if (!rows) {
        return rows.error();
    }
    const auto* count = std::get_if<std::int64_t>(&rows.value().rows.at(0).at(0));
    return count != nullptr && *count > 0;
}

/// Makes the table of the module versions when it does not exist. When two programs make it at the
/// same time, the CREATE of one can fail (on PostgreSQL with a duplicate key in pg_type). That is not
/// an error when the table exists after the failure.
Result<void> make_module_table(Connection& connection) {
    auto made = connection.execute(create_module_table(connection.backend()));
    if (made) {
        return made;
    }
    auto exists = table_exists(connection, "dc_module_version");
    if (exists && exists.value()) {
        return {};
    }
    return made;
}

/// Reads the version of a module. Gives no value when the module has no row.
Result<std::optional<int>> read_module_version(Connection& connection, std::string_view module) {
    auto rows = connection.query("SELECT version FROM dc_module_version WHERE module = ?", {std::string(module)});
    if (!rows) {
        return rows.error();
    }
    if (rows.value().rows.empty()) {
        return std::optional<int>{};
    }
    const auto* version = std::get_if<std::int64_t>(&rows.value().rows.front().at(0));
    return std::optional<int>(version != nullptr ? static_cast<int>(*version) : 0);
}

/// Makes the module table, and the row of the module when it is missing. A row that a different
/// program inserts at the same time is not an error. Gives the version of the module.
Result<int> ensure_module_row(Connection& connection, std::string_view module, LegacyVersion legacy) {
    if (auto made = make_module_table(connection); !made) {
        return made.error();
    }
    auto current = read_module_version(connection, module);
    if (!current) {
        return current.error();
    }
    if (current.value()) {
        return *current.value();
    }
    int start = 0;
    if (legacy == LegacyVersion::adopt) {
        auto exists = table_exists(connection, "dc_schema_version");
        if (!exists) {
            return exists.error();
        }
        if (exists.value()) {
            auto old = schema_version(connection);
            if (!old) {
                return old;
            }
            start = old.value();
        }
    }
    auto inserted = connection.run("INSERT INTO dc_module_version (module, version) VALUES (?, ?)",
                                   {std::string(module), std::int64_t{start}});
    if (!inserted && inserted.error().code != ErrorCode::conflict) {
        return inserted.error();
    }
    // Read again: when a different program inserted the row first, its version counts.
    auto now = read_module_version(connection, module);
    if (!now) {
        return now.error();
    }
    return now.value().value_or(start);
}

/// Holds a MySQL named lock for the migration of a module, and releases it on destruction. On MySQL
/// each DDL statement commits, so the row lock of the version does not stop a second program that
/// runs the same step. The named lock does. The other back ends do not need it.
class MySqlMigrationLock {
public:
    /// Takes the lock of the module on MySQL, and does nothing on the other back ends. Waits at most
    /// 60 s for a different program that migrates the module.
    [[nodiscard]] static Result<MySqlMigrationLock> take(Connection& connection, std::string_view module) {
        if (connection.backend() != Backend::mysql) {
            return MySqlMigrationLock(nullptr, {});
        }
        // The name of a lock is at most 64 characters.
        std::string name = "dc_migrate." + std::string(module.substr(0, 53));
        auto rows = connection.query("SELECT GET_LOCK(?, 60)", {name});
        if (!rows) {
            return rows.error();
        }
        const auto* got = std::get_if<std::int64_t>(&rows.value().rows.at(0).at(0));
        if (got == nullptr || *got != 1) {
            return Error{ErrorCode::conflict,
                         "A different program migrates the module " + std::string(module) + " for too long."};
        }
        return MySqlMigrationLock(&connection, std::move(name));
    }

    /// Releases the lock.
    ~MySqlMigrationLock() {
        if (connection_ != nullptr) {
            (void)connection_->query("SELECT RELEASE_LOCK(?)", {name_});
        }
    }

    /// Moves the lock. The source no longer releases it.
    MySqlMigrationLock(MySqlMigrationLock&& other) noexcept
        : connection_(std::exchange(other.connection_, nullptr)), name_(std::move(other.name_)) {}

    MySqlMigrationLock(const MySqlMigrationLock&) = delete;
    MySqlMigrationLock& operator=(const MySqlMigrationLock&) = delete;
    MySqlMigrationLock& operator=(MySqlMigrationLock&&) = delete;

private:
    /// Keeps the connection that holds the lock, or nullptr.
    MySqlMigrationLock(Connection* connection, std::string name) noexcept
        : connection_(connection), name_(std::move(name)) {}

    Connection* connection_;
    std::string name_;
};

/// Checks that the versions of the steps are 1, 2, 3 and so on.
Result<void> check_steps(std::span<const Migration> steps) {
    for (std::size_t i = 0; i < steps.size(); ++i) {
        if (steps[i].version != static_cast<int>(i) + 1) {
            return Error{ErrorCode::invalid_argument, "The migration versions must be 1, 2, 3 and so on."};
        }
    }
    return {};
}

/// Gives the error of a database that a newer program made.
Error newer_error(std::string_view what, int version, int latest) {
    return Error{ErrorCode::unsupported, std::string(what) + " has schema version " + std::to_string(version) +
                                             ". This program knows versions up to " + std::to_string(latest) +
                                             ". A newer program made the database."};
}

/// The result of one attempt at a module step.
enum class StepOutcome {
    done,     ///< This connection ran the step and set the version.
    skipped,  ///< A different program changed the version first. Read it again.
};

/// Runs one step of a module in a transaction. The version update comes first, so that its row lock
/// stops a different program that runs the same step. MySQL commits at each DDL statement, so there
/// the step runs first and the version update comes last.
Result<StepOutcome> run_module_step(Connection& connection, std::string_view module, const Migration& step, int from) {
    auto transaction = Transaction::begin(connection);
    if (!transaction) {
        return transaction.error();
    }
    const auto run_sql = [&]() -> Result<void> {
        if (step.sql.empty()) {
            return {};
        }
        if (auto ran = connection.execute(step.sql); !ran) {
            return Error{ran.error().code, "Migration " + std::string(module) + " " + std::to_string(step.version) +
                                               " (" + std::string(step.description) + ") failed. " +
                                               ran.error().message};
        }
        return {};
    };
    const bool sql_first = connection.backend() == Backend::mysql;
    if (sql_first) {
        if (auto ran = run_sql(); !ran) {
            return ran.error();
        }
    }
    auto updated = connection.run("UPDATE dc_module_version SET version = ? WHERE module = ? AND version = ?",
                                  {std::int64_t{step.version}, std::string(module), std::int64_t{from}});
    if (!updated) {
        if (updated.error().code == ErrorCode::conflict) {
            return StepOutcome::skipped;  // Firebird: a different program updated the row.
        }
        return updated.error();
    }
    if (updated.value() == 0) {
        return StepOutcome::skipped;  // The transaction rolls back when it is destroyed.
    }
    if (!sql_first) {
        if (auto ran = run_sql(); !ran) {
            return ran.error();
        }
    }
    if (auto committed = transaction.value().commit(); !committed) {
        return committed.error();
    }
    return StepOutcome::done;
}

}  // namespace

/// Reads the version from dc_schema_version, or 0 when the table does not exist yet.
Result<int> schema_version(Connection& connection) {
    if (auto made = ensure_version_table(connection); !made) {
        return made.error();
    }
    auto rows = connection.query("SELECT MAX(version) FROM dc_schema_version");
    if (!rows) {
        return rows.error();
    }
    const auto* version = std::get_if<std::int64_t>(&rows.value().rows.at(0).at(0));
    return version != nullptr ? static_cast<int>(*version) : 0;
}

/// Checks the order of the steps, then runs each missing step and its version update in one
/// transaction.
Result<int> migrate(Connection& connection, std::span<const Migration> steps) {
    if (auto checked = check_steps(steps); !checked) {
        return checked.error();
    }
    auto current = schema_version(connection);
    if (!current) {
        return current;
    }
    int version = current.value();
    const int latest = static_cast<int>(steps.size());
    if (version > latest) {
        return newer_error("The database", version, latest);
    }
    for (const Migration& step : steps.subspan(static_cast<std::size_t>(version))) {
        auto transaction = Transaction::begin(connection);
        if (!transaction) {
            return transaction.error();
        }
        // An empty step only sets the version, for example when another back end needs the step.
        if (auto ran = step.sql.empty() ? Result<void>{} : connection.execute(step.sql); !ran) {
            return Error{ran.error().code, "Migration " + std::to_string(step.version) + " (" +
                                               std::string(step.description) + ") failed. " + ran.error().message};
        }
        if (auto updated = connection.run("UPDATE dc_schema_version SET version = ?", {std::int64_t{step.version}});
            !updated) {
            return updated.error();
        }
        if (auto committed = transaction.value().commit(); !committed) {
            return committed.error();
        }
        version = step.version;
    }
    return version;
}

/// Accepts lower-case ASCII letters, digits, ".", "_" and "-".
bool is_valid_module(std::string_view module) noexcept {
    if (module.empty() || module.size() > 100) {
        return false;
    }
    for (const char c : module) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// Reads the version of the module, or 0 when the module has no row.
Result<int> schema_version(Connection& connection, std::string_view module) {
    if (!is_valid_module(module)) {
        return Error{ErrorCode::invalid_argument, "The module name \"" + std::string(module) + "\" is not valid."};
    }
    if (auto made = make_module_table(connection); !made) {
        return made.error();
    }
    auto version = read_module_version(connection, module);
    if (!version) {
        return version.error();
    }
    return version.value().value_or(0);
}

/// Makes the row of the module, then runs each missing step. A step that a different program ran
/// first is not run again: the loop reads the version again and continues.
Result<int> migrate(Connection& connection, std::string_view module, std::span<const Migration> steps,
                    LegacyVersion legacy) {
    if (!is_valid_module(module)) {
        return Error{ErrorCode::invalid_argument, "The module name \"" + std::string(module) + "\" is not valid."};
    }
    if (auto checked = check_steps(steps); !checked) {
        return checked.error();
    }
    auto lock = MySqlMigrationLock::take(connection, module);
    if (!lock) {
        return lock.error();
    }
    auto current = ensure_module_row(connection, module, legacy);
    if (!current) {
        return current;
    }
    const int latest = static_cast<int>(steps.size());
    int version = current.value();
    // Each skip means that a different program made progress, so the loop ends. The limit only stops
    // a loop on a database that changes in a way that this code does not expect.
    int skips_left = 2 * latest + 10;
    while (true) {
        if (version > latest) {
            return newer_error("The module " + std::string(module), version, latest);
        }
        if (version == latest) {
            return version;
        }
        auto outcome = run_module_step(connection, module, steps[static_cast<std::size_t>(version)], version);
        if (!outcome) {
            return outcome.error();
        }
        if (outcome.value() == StepOutcome::done) {
            ++version;
            continue;
        }
        if (--skips_left == 0) {
            return Error{ErrorCode::conflict,
                         "The version of the module " + std::string(module) + " changes while it migrates."};
        }
        auto again = read_module_version(connection, module);
        if (!again) {
            return again.error();
        }
        version = again.value().value_or(0);
    }
}

}  // namespace dc::db
