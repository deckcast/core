// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/settings.hpp>

namespace dc::server {

/// The defaults are the values of the members. The upper limits find a mistake in the unit.
void ServerSettings::bind(SettingsMap& map, const std::string& prefix) {
    map.bind(prefix + "listen", listen)
        .bind(prefix + "port", port, SettingRange<u16>{1, 65535})
        .bind(prefix + "tls.cert", tls_cert)
        .bind(prefix + "tls.key", tls_key)
        .bind(prefix + "allow_plain_http", allow_plain_http)
        .bind(prefix + "io_threads", io_threads, SettingRange<u32>{0, 256})
        .bind(prefix + "workers", workers, SettingRange<u32>{1, 256})
        .bind(prefix + "max_waiting", max_waiting, SettingRange<u32>{1, 1000000})
        .bind(prefix + "max_body_bytes", max_body_bytes, SettingRange<u64>{1024, u64{1} << 40U});
}

/// Compares the forms of the loopback addresses.
bool is_loopback(std::string_view address) noexcept {
    return address == "localhost" || address == "::1" || address.starts_with("127.");
}

/// Tells how to correct the settings.
Result<void> check_settings(const ServerSettings& settings) {
    if (settings.tls_cert.empty() != settings.tls_key.empty()) {
        return fail(ErrorCode::invalid_argument, "TLS needs both \"cert\" and \"key\".");
    }
    if (settings.tls_cert.empty() && !is_loopback(settings.listen) && !settings.allow_plain_http) {
        return fail(ErrorCode::invalid_argument,
                    "The server listens on " + settings.listen +
                        " without TLS. Tokens would cross the network as plain text. Set \"tls\", or set "
                        "\"allow_plain_http\" when a TLS proxy is in front of the server.");
    }
    return {};
}

}  // namespace dc::server
