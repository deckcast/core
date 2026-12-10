// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/identity.hpp>
#include <deckcast/base/folders.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/settings.hpp>

#include <cctype>
#include <chrono>
#include <fstream>
#include <mutex>
#include <random>
#include <system_error>

namespace dc::assets {

namespace {

/// Gives the time now in milliseconds since 1970.
std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives the name of the computer for people: COMPUTERNAME, HOSTNAME, /etc/hostname, or "host".
std::string computer_name() {
    for (const char* variable : {"COMPUTERNAME", "HOSTNAME"}) {
        if (auto value = environment_variable(variable); value && !value->empty()) {
            return *value;
        }
    }
    std::ifstream file("/etc/hostname");
    std::string line;
    if (file && std::getline(file, line)) {
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())) != 0) {
            line.pop_back();
        }
        if (!line.empty()) {
            return line;
        }
    }
    return "host";
}

/// Reads a host.json file. A missing file gives not_found.
Result<HostIdentity> read_identity_file(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return Error{ErrorCode::not_found, "The file \"" + path_to_utf8(file) + "\" does not exist."};
    }
    auto settings = Settings::load(file);
    if (!settings) {
        return settings.error();
    }
    HostIdentity identity;
    identity.uuid = settings.value().get_string("id", "");
    identity.name = settings.value().get_string("name", "");
    identity.file = file;
    if (!is_valid_uuid(identity.uuid)) {
        return Error{ErrorCode::parse, "The file \"" + path_to_utf8(file) + "\" has no correct \"id\" UUID."};
    }
    if (identity.name.empty()) {
        identity.name = computer_name();
    }
    return identity;
}

}  // namespace

/// Uses a random generator for each thread, seeded from std::random_device, and sets the version
/// and variant bits of RFC 9562.
std::string make_uuid() {
    thread_local std::mt19937_64 generator = [] {
        std::random_device device;
        std::seed_seq seed{device(), device(), device(), device(), device(), device(), device(), device()};
        return std::mt19937_64(seed);
    }();
    std::uint64_t high = generator();
    std::uint64_t low = generator();
    high = (high & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;  // Version 4.
    low = (low & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;    // Variant 10.
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(36);
    for (int i = 0; i < 32; ++i) {
        const std::uint64_t word = i < 16 ? high : low;
        const int shift = 60 - 4 * (i % 16);
        out += digits[(word >> static_cast<unsigned>(shift)) & 0xFU];
        if (i == 7 || i == 11 || i == 15 || i == 19) {
            out += '-';
        }
    }
    return out;
}

/// Checks the length, the hyphens and the digits.
bool is_valid_uuid(std::string_view text) noexcept {
    if (text.size() != 36) {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != '-') {
                return false;
            }
        } else if (std::isxdigit(static_cast<unsigned char>(text[i])) == 0) {
            return false;
        }
    }
    return true;
}

/// Uses the folders of dc_base. An unknown folder gives an empty path, which is skipped.
IdentityPlaces default_identity_places() {
    IdentityPlaces places;
    if (auto folder = system_settings_folder(); !folder.empty()) {
        places.system_file = folder / std::string(host_file_name);
    }
    if (auto folder = user_data_folder(); !folder.empty()) {
        places.user_file = folder / std::string(host_file_name);
    }
    return places;
}

/// Tries the variable, the system file and the user file, then writes a new identity.
Result<HostIdentity> load_host_identity(const IdentityPlaces& places) {
    if (places.use_environment) {
        if (auto value = environment_variable(host_id_variable); value && !value->empty()) {
            if (!is_valid_uuid(*value)) {
                return Error{ErrorCode::invalid_argument,
                             std::string(host_id_variable) + " is not a UUID: \"" + *value + "\"."};
            }
            return HostIdentity{*value, computer_name(), {}, false};
        }
    }
    for (const auto* file : {&places.system_file, &places.user_file}) {
        if (file->empty()) {
            continue;
        }
        auto identity = read_identity_file(*file);
        if (identity || identity.error().code != ErrorCode::not_found) {
            return identity;
        }
    }
    if (places.user_file.empty()) {
        return Error{ErrorCode::not_found,
                     "The data folder of the user is not known, so no host identity can be kept."};
    }
    // Two programs can start at the same time on one host. The lock stops a second UUID in one process;
    // the rename in Settings::save() stops a torn file between processes.
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    if (auto again = read_identity_file(places.user_file); again || again.error().code != ErrorCode::not_found) {
        return again;
    }
    HostIdentity identity{make_uuid(), computer_name(), places.user_file, true};
    if (auto saved = save_host_identity(places.user_file, identity.uuid, identity.name); !saved) {
        return saved.error();
    }
    return identity;
}

/// Makes the folder and writes {"format": 1, "id": ..., "name": ...}.
Result<void> save_host_identity(const std::filesystem::path& file, std::string_view uuid, std::string_view name) {
    if (!is_valid_uuid(uuid)) {
        return Error{ErrorCode::invalid_argument, "The host identity is not a UUID: \"" + std::string(uuid) + "\"."};
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) {
        return Error{ErrorCode::io,
                     "Cannot make the folder \"" + path_to_utf8(file.parent_path()) + "\": " + ec.message() + "."};
    }
    Settings settings;
    settings.set("format", 1);
    settings.set("id", uuid);
    settings.set("name", name);
    return settings.save(file);
}

namespace {

/// Gives the settings of a marker: format 1, or format 2 with the volume.
Settings marker_settings(std::string_view storage_uuid, std::string_view name, std::string_view volume_uuid) {
    Settings settings;
    settings.set("format", volume_uuid.empty() ? 1 : 2);
    settings.set("storage", storage_uuid);
    if (!volume_uuid.empty()) {
        settings.set("volume", volume_uuid);
    }
    settings.set("name", name);
    settings.set("created_ms", now_ms());
    return settings;
}

}  // namespace

/// Gives the JSON text of the marker of a storage.
std::string marker_json(std::string_view storage_uuid, std::string_view name, std::string_view volume_uuid) {
    return marker_settings(storage_uuid, name, volume_uuid).to_json();
}

namespace {

/// Reads the fields of a marker from settings.
Result<Marker> marker_of(const Settings& settings, std::string_view where) {
    Marker marker;
    marker.storage_uuid = settings.get_string("storage", "");
    marker.name = settings.get_string("name", "");
    marker.created_ms = settings.get_int("created_ms", 0);
    marker.volume_uuid = settings.get_string("volume", "");
    if (!is_valid_uuid(marker.storage_uuid)) {
        return Error{ErrorCode::parse, "The marker in \"" + std::string(where) + "\" has no correct storage UUID."};
    }
    return marker;
}

}  // namespace

/// Reads the JSON text of a marker.
Result<Marker> parse_marker(std::string_view json) {
    auto settings = Settings::parse(json);
    if (!settings) {
        return Error{ErrorCode::parse, settings.error().message};
    }
    return marker_of(settings.value(), "the marker object");
}

/// Loads the marker file of the root.
Result<Marker> read_marker(const std::filesystem::path& root) {
    const std::filesystem::path file = root / std::string(marker_file_name);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        return Error{ErrorCode::not_found, "The storage root \"" + path_to_utf8(root) + "\" has no marker."};
    }
    auto settings = Settings::load(file);
    if (!settings) {
        if (settings.error().code == ErrorCode::not_found || settings.error().code == ErrorCode::io) {
            return Error{ErrorCode::not_found, settings.error().message};
        }
        return Error{ErrorCode::parse, settings.error().message};
    }
    return marker_of(settings.value(), path_to_utf8(root));
}

/// Keeps a marker of the same storage, refuses a different one, and writes a new one.
Result<void> write_marker(const std::filesystem::path& root, std::string_view storage_uuid, std::string_view name,
                          std::string_view volume_uuid) {
    if (!is_valid_uuid(storage_uuid) || (!volume_uuid.empty() && !is_valid_uuid(volume_uuid))) {
        return Error{ErrorCode::invalid_argument, "The storage or volume UUID is not correct."};
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        return Error{ErrorCode::not_found, "The storage root \"" + path_to_utf8(root) + "\" is not a folder."};
    }
    auto existing = read_marker(root);
    if (existing) {
        if (existing.value().storage_uuid == storage_uuid) {
            if (existing.value().volume_uuid == volume_uuid) {
                return {};
            }
            return marker_settings(storage_uuid, name, volume_uuid).save(root / std::string(marker_file_name));
        }
        return Error{ErrorCode::conflict, "The root \"" + path_to_utf8(root) + "\" has the marker of the storage " +
                                              existing.value().storage_uuid + "."};
    }
    if (existing.error().code != ErrorCode::not_found) {
        return existing.error();
    }
    return marker_settings(storage_uuid, name, volume_uuid).save(root / std::string(marker_file_name));
}

}  // namespace dc::assets
