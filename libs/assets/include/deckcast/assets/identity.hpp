// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Identities: UUIDs, the identity of this host (host.json) and the marker of a storage
/// (.deckcast-storage.json). See sections 3.6 and 5 of docs/specs/asset-storage.md.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace dc::assets {

/// The name of the marker file in the root of a storage.
inline constexpr std::string_view marker_file_name = ".deckcast-storage.json";

/// The environment variable that gives the UUID of the host.
inline constexpr const char* host_id_variable = "DECKCAST_HOST_ID";

/// The name of the identity file of the host.
inline constexpr std::string_view host_file_name = "host.json";

/// Makes a new random UUID (version 4), in lower case with hyphens.
[[nodiscard]] std::string make_uuid();

/// Tells if the text is a UUID: 36 characters, hexadecimal digits and hyphens at 8, 13, 18 and 23.
[[nodiscard]] bool is_valid_uuid(std::string_view text) noexcept;

/// The identity of this host.
struct HostIdentity {
    std::string uuid;            ///< The UUID.
    std::string name;            ///< A name for people. The default is the computer name.
    std::filesystem::path file;  ///< The file that holds the identity, or empty for the variable.
    bool created{false};         ///< True when this call made the identity.
};

/// The places where load_host_identity() looks. Empty paths are skipped. The defaults are the
/// folders of dc_base. Tests set other paths.
struct IdentityPlaces {
    bool use_environment{true};         ///< Reads DECKCAST_HOST_ID first.
    std::filesystem::path system_file;  ///< The file for all users.
    std::filesystem::path user_file;    ///< The file of the user. A new identity is written here.
};

/// Gives the default places: host.json in system_settings_folder() and in user_data_folder().
[[nodiscard]] IdentityPlaces default_identity_places();

/// Finds the identity of this host: the variable, then the system file, then the user file. When
/// none exists, makes a new UUID and writes it to the user file. A file that exists but is not
/// correct gives an error, so that a host does not change its identity without a message.
[[nodiscard]] Result<HostIdentity> load_host_identity(const IdentityPlaces& places = default_identity_places());

/// Writes an identity file, for example for a service that runs as a system account.
[[nodiscard]] Result<void> save_host_identity(const std::filesystem::path& file, std::string_view uuid,
                                              std::string_view name);

/// The content of the marker of a storage.
struct Marker {
    std::string storage_uuid;  ///< The UUID of the storage.
    std::string name;          ///< The name of the storage when the marker was written.
    s64 created_ms{0};         ///< When the marker was written, in ms since 1970.
    std::string volume_uuid;   ///< The UUID of the volume of the storage (format 2), or empty.
};

/// Gives the JSON text of the marker of a storage, as write_marker() writes it. The marker object of
/// an object storage has the same text. With a volume UUID, the marker has format 2 and the field
/// "volume" (spec 18.1); else it has format 1.
[[nodiscard]] std::string marker_json(std::string_view storage_uuid, std::string_view name,
                                      std::string_view volume_uuid = {});

/// Reads the JSON text of a marker. A marker that is not correct gives ErrorCode::parse.
[[nodiscard]] Result<Marker> parse_marker(std::string_view json);

/// Reads the marker in a root folder. A missing root or marker gives ErrorCode::not_found. A marker
/// that is not correct gives ErrorCode::parse.
[[nodiscard]] Result<Marker> read_marker(const std::filesystem::path& root);

/// Writes the marker of a storage to a root folder that exists. When the root already has the marker
/// of the same storage and the same volume, nothing changes; with a different volume, the marker is
/// written again. A marker of a different storage gives ErrorCode::conflict.
[[nodiscard]] Result<void> write_marker(const std::filesystem::path& root, std::string_view storage_uuid,
                                        std::string_view name, std::string_view volume_uuid = {});

}  // namespace dc::assets
