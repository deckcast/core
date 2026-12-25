// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The accounts of people. All the programs of a shared database use the same accounts. Each program has its own roles.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/server/caller.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace dc::server {

/// The hash of a password. Making and testing it are slow (about 0.1 s), so do it with no database connection in use.
class PasswordHash {
public:
    /// The shortest and the longest password, in bytes.
    static constexpr usize min_length = 10;
    static constexpr usize max_length = 1000;

    /// Makes the hash of a new password, with a random salt. Gives ErrorCode::invalid_argument for a wrong length.
    [[nodiscard]] static Result<PasswordHash> make(std::string_view password);

    /// Takes the text from the database.
    [[nodiscard]] static PasswordHash from_text(std::string text) { return PasswordHash(std::move(text)); }

    /// Tells if a password is correct. A damaged hash accepts no password.
    [[nodiscard]] bool accepts(std::string_view password) const;

    /// Gives the text for the database: "scrypt$15$8$1$<salt>$<key>".
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

private:
    /// Keeps the text.
    explicit PasswordHash(std::string text) : text_(std::move(text)) {}

    std::string text_;
};

/// One account, for lists.
struct Account {
    s64 id{0};               ///< The row ID.
    std::string login;       ///< The name for the sign-in, in lower-case letters.
    std::string name;        ///< The name for people.
    bool enabled{true};      ///< An account that is off cannot sign in.
    s64 created_ms{0};       ///< When it was made, in ms since 1970.
    s64 last_sign_in_ms{0};  ///< The last sign-in with the password. 0 for none.
};

/// An account with its password hash, for the sign-in.
struct AccountSecret {
    Account account;        ///< The account.
    PasswordHash password;  ///< The hash.
};

/// Reads and changes the accounts, and their roles in one program.
class AccountStore {
public:
    /// Takes the name of the service, for example "backline". Roles of one service have no effect in a different one.
    explicit AccountStore(std::string service);

    /// Adds an account with no roles, and gives its ID. Upper-case and lower-case letters (A to Z) are the same in a
    /// login. Gives ErrorCode::conflict when the login exists.
    [[nodiscard]] Result<s64> create(db::Connection& connection, std::string_view login, std::string_view name,
                                     const PasswordHash& password) const;

    /// Finds an account by its login.
    [[nodiscard]] Result<AccountSecret> find(db::Connection& connection, std::string_view login) const;

    /// Finds an account by its ID.
    [[nodiscard]] Result<AccountSecret> find(db::Connection& connection, s64 id) const;

    /// Gives all the accounts, in the order of their logins.
    [[nodiscard]] Result<std::vector<Account>> list(db::Connection& connection) const;

    /// Changes the password. It ends all the sessions of the account, in all the programs.
    [[nodiscard]] Result<void> set_password(db::Connection& connection, s64 id, const PasswordHash& password) const;

    /// Turns an account on or off. Off ends all its sessions. The row stays, so that old entries keep their name.
    [[nodiscard]] Result<void> set_enabled(db::Connection& connection, s64 id, bool enabled) const;

    /// Sets the role on one channel, or on all_channels. An empty role removes it. A change is active with the next
    /// request. A live connection keeps its old roles, so close it with LiveHub::close().
    [[nodiscard]] Result<void> set_role(db::Connection& connection, s64 id, s64 channel, std::string_view role) const;

    /// Gives the roles of an account in this service, in the order of the channels.
    [[nodiscard]] Result<std::vector<ChannelRole>> roles(db::Connection& connection, s64 id) const;

private:
    std::string service_;
};

/// Keeps the sign-ins of people. A session is a random text, and the database has only its hash.
class SessionStore {
public:
    /// A session with no use for this time ends.
    static constexpr s64 idle_ms = s64{14} * 24 * 60 * 60 * 1000;

    /// The start of each session text. No service can have the name "session".
    static constexpr std::string_view prefix = "session_";

    /// Takes the name of the service. A session of one service does not work in a different one.
    explicit SessionStore(std::string service);

    /// Starts a session after a correct password. This is the only time that the text is available. password is the
    /// hash that was tested: ErrorCode::not_found when the account changed after the test.
    [[nodiscard]] Result<std::string> open(db::Connection& connection, const AccountSecret& account) const;

    /// Finds the person of a session, with the roles. Gives ErrorCode::not_found when the session ended.
    [[nodiscard]] Result<Caller> find(db::Connection& connection, std::string_view session) const;

    /// Ends a session. It is no error when it ended before.
    [[nodiscard]] Result<void> close(db::Connection& connection, std::string_view session) const;

private:
    std::string service_;
    AccountStore accounts_;
};

}  // namespace dc::server
