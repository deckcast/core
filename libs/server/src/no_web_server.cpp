// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/server.hpp>

namespace dc::server {

/// This build has no web framework.
bool has_web_server() noexcept {
    return false;
}

/// Tells how to get one.
Result<std::unique_ptr<HttpServer>> make_web_server(Api /*api*/, ServerOptions /*options*/) {
    return fail(ErrorCode::unsupported, "This build has no web server. Build core with DC_WITH_SERVER=ON.");
}

}  // namespace dc::server
