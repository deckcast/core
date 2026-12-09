// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The database profile: the connection settings that all DeckCast programs share. A station or a
/// venue sets one profile, and Air, Floor, Ripper, Label and Vox then use the same database. Without
/// a profile, the programs share one SQLite file in the data folder of the user.
///
/// A profile is a JSON file. Example:
///
///   {
///     "name": "Studio A",
///     "backend": "postgresql",
///     "host": "db.example.org",
///     "database": "deckcast",
///     "user": "studio_a",
///     "password_env": "DECKCAST_DB_PASSWORD"
///   }
///
/// The file does not keep the password. The password comes from an environment variable
/// (password_env) or from a file (password_file), which only the user can read.

#include <deckcast/base/result.hpp>
#include <deckcast/db/connection.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace dc::db {

/// The connection settings of the shared database.
struct Profile {
    std::string name;  ///< A name for people, for example "Studio A". Can be empty.
    /// The connection settings. config.password is empty after load_profile(): use resolve().
    Config config;
    std::string password_env;             ///< The environment variable with the password, or empty.
    std::filesystem::path password_file;  ///< The file with the password on its first line, or empty.
    /// Where the profile came from, for people: a file path, an environment variable or "default".
    /// It is not saved.
    std::string origin;
};

/// The environment variable with a connection string. It comes before all profile files.
inline constexpr const char* connection_variable = "DECKCAST_DATABASE";

/// The environment variable with the path of a profile file. It comes before the other files.
inline constexpr const char* profile_variable = "DECKCAST_DATABASE_PROFILE";

/// Gives the lower-case name of a back end in profiles and connection strings, for example
/// "postgresql".
[[nodiscard]] const char* backend_key(Backend backend) noexcept;

/// Reads the name of a back end: sqlite, mysql (also mariadb), postgresql (also postgres),
/// sqlserver (also mssql) or firebird. Gives ErrorCode::invalid_argument for other names.
[[nodiscard]] Result<Backend> parse_backend(std::string_view key);

/// Reads a connection string of "key=value;" pairs. The keys are backend, file, host, port,
/// database, user, password, driver (the ODBC driver), trust (1 accepts a self-signed certificate),
/// client (the fbclient library), wal (0 or 1), read_only (0 or 1), busy_timeout_ms and
/// connect_timeout_s. Space around keys and values is removed. An unknown key or a bad number gives
/// ErrorCode::invalid_argument.
[[nodiscard]] Result<Config> parse_connection_string(std::string_view text);

/// Reads a profile from JSON text. An unknown back end or a "password" key gives
/// ErrorCode::invalid_argument: a profile does not keep a password.
[[nodiscard]] Result<Profile> parse_profile(std::string_view json);

/// Reads a profile file. A missing file gives ErrorCode::not_found.
[[nodiscard]] Result<Profile> load_profile(const std::filesystem::path& file);

/// Gives a profile as JSON text, without the password and without the settings that have their
/// default value.
[[nodiscard]] std::string profile_to_json(const Profile& profile);

/// Writes a profile file. The function makes the folder when it does not exist.
[[nodiscard]] Result<void> save_profile(const std::filesystem::path& file, const Profile& profile);

/// Gives the profile file of the user: database.json in dc::user_settings_folder().
[[nodiscard]] std::filesystem::path user_profile_path();

/// Gives the profile file for all users: database.json in dc::system_settings_folder().
[[nodiscard]] std::filesystem::path system_profile_path();

/// Gives the default SQLite file of the shared database: deckcast.sqlite in dc::user_data_folder().
[[nodiscard]] std::filesystem::path default_database_file();

/// Gives the profile of this program. The first one that exists is used:
///   1. the connection string in the variable DECKCAST_DATABASE,
///   2. the file in the variable DECKCAST_DATABASE_PROFILE,
///   3. the profile file of the user,
///   4. the profile file for all users,
///   5. the default SQLite file.
/// A file that exists but is not correct gives an error, so that a program does not use a different
/// database without a message.
[[nodiscard]] Result<Profile> find_profile();

/// Gives the connection settings of a profile with the password from password_env or
/// password_file. A missing variable or file gives ErrorCode::not_found.
[[nodiscard]] Result<Config> resolve(const Profile& profile);

/// Opens a connection with the settings of a profile. For SQLite and embedded Firebird, the function
/// makes the folder of the file when it does not exist.
[[nodiscard]] Result<std::unique_ptr<Connection>> open_profile(const Profile& profile);

}  // namespace dc::db
