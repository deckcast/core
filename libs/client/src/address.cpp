// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "address.hpp"

#include <algorithm>
#include <charconv>
#include <string>

namespace dc::client {

/// Splits the text at the scheme, the end of the host and the port.
Result<net::WebSocketOptions> detail::websocket_options(std::string_view url) {
    const Error wrong{ErrorCode::invalid_argument, "The address \"" + std::string(url) + "\" is not correct."};
    net::WebSocketOptions options;
    if (url.starts_with("https://") || url.starts_with("wss://")) {
        options.tls.enabled = true;
    } else if (!url.starts_with("http://") && !url.starts_with("ws://")) {
        return wrong;
    }
    options.port = options.tls.enabled ? 443 : 80;
    url.remove_prefix(url.find("://") + 3);
    while (url.ends_with('/')) {
        url.remove_suffix(1);
    }
    const bool ipv6 = url.starts_with('[');
    const usize host_end = ipv6 ? url.find(']') : (std::min)(url.find(':'), url.size());
    if (host_end == std::string_view::npos) {
        return wrong;
    }
    options.host = std::string(ipv6 ? url.substr(1, host_end - 1) : url.substr(0, host_end));
    std::string_view port = url.substr(ipv6 ? host_end + 1 : host_end);
    if (options.host.empty() || options.host.find_first_of("/@?# \r\n") != std::string::npos) {
        return wrong;
    }
    if (!port.empty()) {
        const auto [end, error] = std::from_chars(port.data() + 1, port.data() + port.size(), options.port);
        if (port[0] != ':' || error != std::errc{} || end != port.data() + port.size() || options.port == 0) {
            return wrong;
        }
    }
    return options;
}

}  // namespace dc::client
