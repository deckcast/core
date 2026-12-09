// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/folders.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/settings.hpp>
#include <deckcast/db/profile.hpp>

#include <charconv>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <system_error>
#include <utility>

namespace dc::db {

namespace {

/// The name of the profile file in a settings folder.
constexpr const char* profile_file_name = "database.json";

/// Removes spaces and tabs at the start and the end of the text.
std::string_view trim(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

/// Reads a whole number from min to max. Gives no value for other text.
Result<std::int64_t> parse_number(std::string_view key, std::string_view text, std::int64_t min, std::int64_t max) {
    std::int64_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size() || value < min || value > max) {
        return Error{ErrorCode::invalid_argument, "The value of " + std::string(key) + " must be a number from " +
                                                      std::to_string(min) + " to " + std::to_string(max) + "."};
    }
    return value;
}

/// Reads "0" or "1".
Result<bool> parse_flag(std::string_view key, std::string_view text) {
    if (text == "1" || text == "true") {
        return true;
    }
    if (text == "0" || text == "false") {
        return false;
    }
    return Error{ErrorCode::invalid_argument, "The value of " + std::string(key) + " must be 0 or 1."};
}

/// Sets one key of a connection string in the configuration.
Result<void> set_key(Config& config, std::string_view key, std::string_view value) {
    if (key == "backend") {
        auto backend = parse_backend(value);
        if (!backend) {
            return backend.error();
        }
        config.backend = backend.value();
    } else if (key == "file") {
        config.file = path_from_utf8(value);
    } else if (key == "host") {
        config.host = std::string(value);
    } else if (key == "port") {
        auto port = parse_number(key, value, 0, std::numeric_limits<std::uint16_t>::max());
        if (!port) {
            return port.error();
        }
        config.port = static_cast<std::uint16_t>(port.value());
    } else if (key == "database") {
        config.database = std::string(value);
    } else if (key == "user") {
        config.user = std::string(value);
    } else if (key == "password") {
        config.password = std::string(value);
    } else if (key == "driver") {
        config.odbc_driver = std::string(value);
    } else if (key == "client") {
        config.firebird_client = path_from_utf8(value);
    } else if (key == "trust" || key == "wal" || key == "read_only") {
        auto flag = parse_flag(key, value);
        if (!flag) {
            return flag.error();
        }
        (key == "trust" ? config.trust_server_certificate
         : key == "wal" ? config.wal
                        : config.read_only) = flag.value();
    } else if (key == "busy_timeout_ms") {
        auto ms = parse_number(key, value, 0, std::numeric_limits<std::int32_t>::max());
        if (!ms) {
            return ms.error();
        }
        config.busy_timeout = std::chrono::milliseconds(ms.value());
    } else if (key == "connect_timeout_s") {
        auto s = parse_number(key, value, 0, 3600);
        if (!s) {
            return s.error();
        }
        config.connect_timeout = std::chrono::seconds(s.value());
    } else {
        return Error{ErrorCode::invalid_argument, "The key \"" + std::string(key) + "\" is not known."};
    }
    return {};
}

/// Reads a text value of a profile into the configuration, when the key is in the profile.
Result<void> read_text(const Settings& json, Config& config, const char* key) {
    if (!json.contains(key)) {
        return {};
    }
    return set_key(config, key, json.get_string(key, ""));
}

/// Reads a number value of a profile into the configuration, when the key is in the profile.
Result<void> read_number(const Settings& json, Config& config, const char* key) {
    if (!json.contains(key)) {
        return {};
    }
    return set_key(config, key, std::to_string(json.get_int(key, -1)));
}

/// Reads a Boolean value of a profile into the configuration, when the key is in the profile.
Result<void> read_flag(const Settings& json, Config& config, const char* key) {
    if (!json.contains(key)) {
        return {};
    }
    return set_key(config, key, json.get_bool(key, false) ? "1" : "0");
}

/// Tells if the configuration is for a file and not for a server.
bool uses_file(const Config& config) noexcept {
    return config.backend == Backend::sqlite || (config.backend == Backend::firebird && config.host.empty());
}

/// Reads the first line of a password file.
Result<std::string> read_password_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return Error{ErrorCode::not_found, "The password file " + path_to_utf8(file) + " cannot be read."};
    }
    std::string line;
    std::getline(in, line);
    return std::string(trim(line));
}

/// Gives the profile of the default SQLite file.
Profile default_profile() {
    Profile profile;
    profile.config.backend = Backend::sqlite;
    profile.config.file = default_database_file();
    profile.origin = "default";
    return profile;
}

}  // namespace

/// Gives the key names of the back ends.
const char* backend_key(Backend backend) noexcept {
    switch (backend) {
        case Backend::sqlite: return "sqlite";
        case Backend::mysql: return "mysql";
        case Backend::postgresql: return "postgresql";
        case Backend::sqlserver: return "sqlserver";
        case Backend::firebird: return "firebird";
    }
    return "sqlite";
}

/// Accepts the key names and some other common names.
Result<Backend> parse_backend(std::string_view key) {
    if (key == "sqlite") {
        return Backend::sqlite;
    }
    if (key == "mysql" || key == "mariadb") {
        return Backend::mysql;
    }
    if (key == "postgresql" || key == "postgres") {
        return Backend::postgresql;
    }
    if (key == "sqlserver" || key == "mssql") {
        return Backend::sqlserver;
    }
    if (key == "firebird") {
        return Backend::firebird;
    }
    return Error{ErrorCode::invalid_argument, "The database back end \"" + std::string(key) + "\" is not known."};
}

/// Splits the text at ";" and each pair at the first "=".
Result<Config> parse_connection_string(std::string_view text) {
    Config config;
    while (!text.empty()) {
        const std::size_t end = text.find(';');
        const std::string_view pair = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (pair.empty()) {
            continue;
        }
        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos) {
            return Error{ErrorCode::invalid_argument, "\"" + std::string(pair) + "\" is not a key=value pair."};
        }
        if (auto set = set_key(config, trim(pair.substr(0, eq)), trim(pair.substr(eq + 1))); !set) {
            return set.error();
        }
    }
    return config;
}

/// Reads the keys of the JSON object. Keys that the profile does not know are kept for newer
/// programs and are not an error, but "password" is.
Result<Profile> parse_profile(std::string_view json) {
    auto parsed = Settings::parse(json);
    if (!parsed) {
        return parsed.error();
    }
    const Settings& s = parsed.value();
    if (s.contains("password")) {
        return Error{ErrorCode::invalid_argument,
                     "A database profile does not keep a password. Use password_env or password_file."};
    }
    Profile profile;
    profile.name = s.get_string("name", "");
    profile.password_env = s.get_string("password_env", "");
    profile.password_file = path_from_utf8(s.get_string("password_file", ""));
    for (const char* key : {"backend", "file", "host", "database", "user", "driver", "client"}) {
        if (auto read = read_text(s, profile.config, key); !read) {
            return read.error();
        }
    }
    for (const char* key : {"port", "busy_timeout_ms", "connect_timeout_s"}) {
        if (auto read = read_number(s, profile.config, key); !read) {
            return read.error();
        }
    }
    for (const char* key : {"trust", "wal", "read_only"}) {
        if (auto read = read_flag(s, profile.config, key); !read) {
            return read.error();
        }
    }
    return profile;
}

/// Reads the file into text, then parses it.
Result<Profile> load_profile(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return Error{ErrorCode::not_found, "The database profile " + path_to_utf8(file) + " does not exist."};
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return Error{ErrorCode::io, "The database profile " + path_to_utf8(file) + " cannot be read."};
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto profile = parse_profile(text);
    if (!profile) {
        return Error{profile.error().code,
                     "The database profile " + path_to_utf8(file) + " is not correct. " + profile.error().message};
    }
    profile.value().origin = path_to_utf8(file);
    return profile;
}

/// Writes only the keys that differ from the default configuration.
std::string profile_to_json(const Profile& profile) {
    const Config defaults;
    const Config& c = profile.config;
    Settings s;
    if (!profile.name.empty()) {
        s.set("name", profile.name);
    }
    s.set("backend", backend_key(c.backend));
    if (!c.file.empty()) {
        s.set("file", path_to_utf8(c.file));
    }
    for (const auto& [key, value] : {std::pair<const char*, const std::string*>{"host", &c.host},
                                     {"database", &c.database},
                                     {"user", &c.user},
                                     {"driver", &c.odbc_driver},
                                     {"password_env", &profile.password_env}}) {
        if (!value->empty()) {
            s.set(key, *value);
        }
    }
    if (!profile.password_file.empty()) {
        s.set("password_file", path_to_utf8(profile.password_file));
    }
    if (!c.firebird_client.empty()) {
        s.set("client", path_to_utf8(c.firebird_client));
    }
    if (c.port != 0) {
        s.set("port", static_cast<std::int64_t>(c.port));
    }
    if (c.busy_timeout != defaults.busy_timeout) {
        s.set("busy_timeout_ms", static_cast<std::int64_t>(c.busy_timeout.count()));
    }
    if (c.connect_timeout != defaults.connect_timeout) {
        s.set("connect_timeout_s", static_cast<std::int64_t>(c.connect_timeout.count()));
    }
    if (c.trust_server_certificate) {
        s.set("trust", true);
    }
    if (c.wal != defaults.wal) {
        s.set("wal", c.wal);
    }
    if (c.read_only) {
        s.set("read_only", true);
    }
    return s.to_json();
}

/// Makes the folder, then saves the JSON with the write-and-rename of Settings.
Result<void> save_profile(const std::filesystem::path& file, const Profile& profile) {
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
        if (ec) {
            return Error{ErrorCode::io, "The folder " + path_to_utf8(file.parent_path()) + " cannot be made."};
        }
    }
    auto settings = Settings::parse(profile_to_json(profile));
    if (!settings) {
        return settings.error();
    }
    return settings.value().save(file);
}

/// database.json in the settings folder of the user.
std::filesystem::path user_profile_path() {
    const auto folder = user_settings_folder();
    return folder.empty() ? folder : folder / profile_file_name;
}

/// database.json in the settings folder for all users.
std::filesystem::path system_profile_path() {
    const auto folder = system_settings_folder();
    return folder.empty() ? folder : folder / profile_file_name;
}

/// deckcast.sqlite in the data folder of the user, or in the current folder when it is not known.
std::filesystem::path default_database_file() {
    const auto folder = user_data_folder();
    return folder.empty() ? std::filesystem::path("deckcast.sqlite") : folder / "deckcast.sqlite";
}

/// Tries each place in order. A file that does not exist goes to the next place.
Result<Profile> find_profile() {
    if (auto text = environment_variable(connection_variable); text && !text->empty()) {
        auto config = parse_connection_string(*text);
        if (!config) {
            return Error{config.error().code, std::string("The variable ") + connection_variable + " is not correct. " +
                                                  config.error().message};
        }
        Profile profile;
        profile.config = std::move(config).value();
        profile.origin = connection_variable;
        return profile;
    }
    if (auto file = environment_variable(profile_variable); file && !file->empty()) {
        return load_profile(path_from_utf8(*file));  // A named file must exist.
    }
    for (const auto& file : {user_profile_path(), system_profile_path()}) {
        std::error_code ec;
        if (!file.empty() && std::filesystem::exists(file, ec)) {
            return load_profile(file);
        }
    }
    return default_profile();
}

/// Copies the configuration and adds the password.
Result<Config> resolve(const Profile& profile) {
    Config config = profile.config;
    if (!profile.password_env.empty()) {
        auto value = environment_variable(profile.password_env.c_str());
        if (!value) {
            return Error{ErrorCode::not_found, "The password variable " + profile.password_env + " is not set."};
        }
        config.password = std::move(*value);
    } else if (!profile.password_file.empty()) {
        auto value = read_password_file(profile.password_file);
        if (!value) {
            return value.error();
        }
        config.password = std::move(value).value();
    }
    return config;
}

/// Resolves the password, makes the folder of a database file, then opens the connection.
Result<std::unique_ptr<Connection>> open_profile(const Profile& profile) {
    auto config = resolve(profile);
    if (!config) {
        return config.error();
    }
    if (uses_file(config.value()) && config.value().create && config.value().file.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(config.value().file.parent_path(), ec);
        if (ec) {
            return Error{ErrorCode::io,
                         "The folder " + path_to_utf8(config.value().file.parent_path()) + " cannot be made."};
        }
    }
    return Connection::open(config.value());
}

}  // namespace dc::db
