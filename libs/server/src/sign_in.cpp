// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/sign_in.hpp>

#include <string_view>
#include <utility>

#include "secrets.hpp"

namespace dc::server {

/// Takes a lease for each call.
UseConnection connections_of(db::ConnectionPool& pool) {
    return [&pool](const std::function<Result<void>(db::Connection&)>& use) -> Result<void> {
        auto lease = pool.acquire();
        if (!lease) {
            return lease.error();
        }
        return use(*lease.value());
    };
}

/// Moves both.
TokenSignIn::TokenSignIn(TokenStore tokens, UseConnection use) : tokens_(std::move(tokens)), use_(std::move(use)) {}

/// Leaves other schemes, and the tokens of other services, to other methods.
Result<std::optional<Caller>> TokenSignIn::sign_in(const HttpRequest& request) {
    const std::string_view text = detail::bearer(request.header("authorization"));
    if (!text.starts_with(tokens_.prefix())) {
        return std::optional<Caller>();
    }
    std::optional<Caller> caller;
    const auto used = use_([&](db::Connection& connection) -> Result<void> {
        auto token = tokens_.find(connection, text);
        if (!token) {
            return token.error();
        }
        TokenInfo& t = token.value();
        caller = Caller{t.id, std::move(t.name), std::move(t.role), t.subject, CallerKind::token};
        return {};
    });
    if (!used) {
        return used.error();
    }
    return caller;
}

}  // namespace dc::server
