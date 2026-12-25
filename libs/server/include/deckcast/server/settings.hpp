// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The settings that all the servers have.

#include <deckcast/base/result.hpp>
#include <deckcast/base/settings_map.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <string>
#include <string_view>

namespace dc::server {

/// The settings of a web server.
struct ServerSettings {
    std::string listen{"127.0.0.1"};  ///< The address to listen on: an IP address or "localhost".
    u16 port{0};                      ///< The TCP port. 0 selects a free port.
    std::filesystem::path tls_cert;   ///< The certificate file (PEM). Empty gives plain HTTP.
    std::filesystem::path tls_key;    ///< The private key file (PEM).
    /// Permits plain HTTP on an address that other computers can reach, for a server behind a TLS proxy.
    bool allow_plain_http{false};
    u32 io_threads{0};            ///< The threads that read and write the network. 0 gives one for each CPU.
    u32 workers{8};               ///< The threads that run the handlers.
    u32 max_waiting{1024};        ///< The most requests that wait for a worker. More requests get the status 503.
    u64 max_body_bytes{1 << 20};  ///< The largest body of a route that has no limit of its own.

    /// Binds the settings to the keys "listen", "port", "tls.cert", "tls.key", "allow_plain_http", "io_threads",
    /// "workers", "max_waiting" and "max_body_bytes". The prefix goes before each key, for example "server.".
    void bind(SettingsMap& map, const std::string& prefix = "");
};

/// Tells if only this computer can reach an address: 127.x.x.x, ::1 or localhost.
[[nodiscard]] bool is_loopback(std::string_view address) noexcept;

/// Checks the settings together. TLS needs both files. Plain HTTP needs a loopback address or allow_plain_http,
/// because the tokens cross the network as plain text.
[[nodiscard]] Result<void> check_settings(const ServerSettings& settings);

}  // namespace dc::server
