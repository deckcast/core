// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The certificate that a program makes for itself, so that its screens have an encrypted connection with no setup.

#include <deckcast/base/result.hpp>
#include <deckcast/server/settings.hpp>

#include <filesystem>
#include <string>
#include <string_view>

namespace dc::server {

/// Uses the certificate in a folder, and makes it the first time. The settings get the files "server.crt" and
/// "server.key". Only the user of the program can read the key. An incorrect or incomplete certificate gives an error
/// and is not replaced, because the paired screens know its key.
[[nodiscard]] Result<void> use_own_certificate(ServerSettings& settings, const std::filesystem::path& folder,
                                               std::string_view name);

/// Checks that the certificate and the key of the settings can be read and belong together.
[[nodiscard]] Result<void> check_certificate(const ServerSettings& settings);

/// Gives the fingerprint of the key in a certificate file: the SHA-256 of the public key, as 64 hexadecimal digits. The
/// clients use it as net::TlsOptions::pinned_key.
[[nodiscard]] Result<std::string> key_fingerprint(const std::filesystem::path& certificate);

}  // namespace dc::server
