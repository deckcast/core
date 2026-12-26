// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "tls.hpp"

namespace dc::net {

/// This build has no OpenSSL.
bool has_tls() noexcept {
    return false;
}

/// Refuses, so that the data does not go out as plain text.
Result<detail::TlsConnection> detail::start_tls(Socket /*socket*/, const std::string& /*host*/,
                                                const TlsOptions& /*options*/, u32 /*timeout_ms*/) {
    return Error{ErrorCode::unsupported, "This build has no encrypted connections."};
}

}  // namespace dc::net
