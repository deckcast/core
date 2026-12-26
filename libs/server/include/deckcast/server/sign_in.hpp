// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The ways to sign in to a server.

#include <deckcast/base/result.hpp>
#include <deckcast/db/pool.hpp>
#include <deckcast/server/router.hpp>
#include <deckcast/server/tokens.hpp>

#include <functional>
#include <optional>

namespace dc::server {

/// One way to sign in, for example with a token. A server asks its methods in their order.
class SignInMethod {
public:
    /// Releases the method.
    virtual ~SignInMethod() = default;

    SignInMethod(const SignInMethod&) = delete;
    SignInMethod& operator=(const SignInMethod&) = delete;

    /// Reads who sent a request. More than one worker thread can call it at the same time.
    /// Gives no value when the request does not use this method, so that the server asks the next one.
    /// ErrorCode::not_found refuses the caller (status 401). A different error is a failure of the server.
    [[nodiscard]] virtual Result<std::optional<Caller>> sign_in(const HttpRequest& request) = 0;

protected:
    /// Makes the base part.
    SignInMethod() = default;
};

/// Lends a database connection for the time of a call.
using UseConnection = std::function<Result<void>(const std::function<Result<void>(db::Connection&)>&)>;

/// Lends the connections of a pool. The pool must live longer than the function.
[[nodiscard]] UseConnection connections_of(db::ConnectionPool& pool);

/// Reads the header "Authorization: Bearer <token>". A text that is not a token of the service is for the next method.
class TokenSignIn final : public SignInMethod {
public:
    /// Keeps the tokens and the source of the connections.
    TokenSignIn(TokenStore tokens, UseConnection use);

    /// Finds the token in the database.
    [[nodiscard]] Result<std::optional<Caller>> sign_in(const HttpRequest& request) override;

private:
    TokenStore tokens_;
    UseConnection use_;
};

}  // namespace dc::server
