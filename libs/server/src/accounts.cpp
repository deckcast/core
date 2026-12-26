// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/client/slow_key.hpp>
#include <deckcast/db/read_rows.hpp>
#include <deckcast/server/accounts.hpp>
#include <deckcast/server/tokens.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <utility>

#include "secrets.hpp"

#include <deckcast/server/random.hpp>

namespace dc::server {

namespace {

using db::Statement;

constexpr std::string_view select_accounts =
    "SELECT id, login_name, display_name, disabled, created_ms, last_sign_in_ms, password_hash FROM server_account ";

constexpr const char* no_account = "The account does not exist.";
constexpr const char* no_session = "The session ended. Sign in again.";

constexpr usize max_login = 100;
constexpr usize max_name = 1000;

/// Reads one row of select_accounts.
AccountSecret read_account(const Statement& s) {
    return {
        {s.column_int(0), s.column_text(1), s.column_text(2), s.column_int(3) == 0, s.column_int(4), s.column_int(5)},
        PasswordHash::from_text(s.column_text(6))};
}

/// Reads a channel and its role.
ChannelRole read_role(const Statement& s) {
    return {s.column_int(0), s.column_text(1)};
}

/// A session and its account.
struct SessionRow {
    s64 id{0};
    s64 last_used_ms{0};
    s64 account{0};
    std::string name;
};

/// Reads one row of the query in SessionStore::find().
SessionRow read_session(const Statement& s) {
    return {s.column_int(0), s.column_int(1), s.column_int(2), s.column_text(3)};
}

/// Writes a login in lower-case letters, so that all the databases compare it in the same way.
std::string lower_login(std::string_view login) {
    std::string out(login);
    std::ranges::transform(out, out.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return out;
}

/// Tells if a text has a permitted length and no control characters. Spaces at the ends are hard to see.
bool is_name(std::string_view text, usize longest) {
    return !text.empty() && text.size() <= longest && text.front() != ' ' && text.back() != ' ' &&
           std::ranges::none_of(text, [](char c) { return static_cast<u8>(c) < 0x20 || c == 0x7f; });
}

/// Changes an account and ends its sessions in one transaction.
Result<void> change_and_sign_out(db::Connection& connection, std::string_view sql,
                                 std::initializer_list<db::Value> values, s64 id) {
    auto transaction = db::Transaction::begin(connection);
    if (!transaction) {
        return transaction.error();
    }
    if (auto changed = db::run_one(connection, sql, values, no_account); !changed) {
        return changed;
    }
    if (auto ended = connection.run("DELETE FROM server_session WHERE account_id = ?", {id}); !ended) {
        return ended.error();
    }
    return transaction.value().commit();
}

}  // namespace

/// Writes the cost too, so that a later version can use a larger cost for new passwords.
Result<PasswordHash> PasswordHash::make(std::string_view password) {
    if (password.size() < min_length || password.size() > max_length) {
        return fail(ErrorCode::invalid_argument,
                    "The password must have at least " + std::to_string(min_length) + " characters.");
    }
    auto salt = random_hex(16);
    if (!salt) {
        return salt.error();
    }
    const client::SlowKeyCost cost;
    const auto key = client::slow_key(password, salt.value(), cost);
    if (!key) {
        return key.error();
    }
    return PasswordHash("scrypt$" + std::to_string(cost.log_n) + "$" + std::to_string(cost.r) + "$" +
                        std::to_string(cost.p) + "$" + salt.value() + "$" + to_hex(key.value()));
}

/// Makes the key again with the cost and the salt of the text.
bool PasswordHash::accepts(std::string_view password) const {
    std::array<std::string_view, 6> parts;
    std::string_view rest = text_;
    for (usize i = 0; i < parts.size(); ++i) {
        const usize end = i + 1 == parts.size() ? rest.size() : (std::min)(rest.find('$'), rest.size());
        parts[i] = rest.substr(0, end);
        rest.remove_prefix((std::min)(end + 1, rest.size()));
    }
    std::array<u32, 3> cost{};
    for (usize i = 0; i < cost.size(); ++i) {
        const std::string_view number = parts[i + 1];
        const auto read = std::from_chars(number.data(), number.data() + number.size(), cost[i]);
        if (read.ec != std::errc() || read.ptr != number.data() + number.size()) {
            return false;
        }
    }
    if (parts[0] != "scrypt" || password.size() > max_length) {
        return false;
    }
    const auto key = client::slow_key(password, parts[4], {cost[0], cost[1], cost[2]});
    return key && client::same_secret(to_hex(key.value()), parts[5]);
}

/// Keeps the name.
AccountStore::AccountStore(std::string service) : service_(std::move(service)) {}

/// The database refuses a login that exists, also when two programs add it at the same time.
Result<s64> AccountStore::create(db::Connection& connection, std::string_view login, std::string_view name,
                                 const PasswordHash& password) const {
    if (!is_name(login, max_login) || !is_name(name, max_name)) {
        return fail(ErrorCode::invalid_argument, "The login or the name is empty, too long or has wrong characters.");
    }
    const std::string lower = lower_login(login);
    const auto ran = connection.run(
        "INSERT INTO server_account (login_name, display_name, password_hash, created_ms) VALUES (?, ?, ?, ?)",
        {lower, std::string(name), password.text(), detail::now_ms()});
    if (!ran) {
        if (ran.error().code == ErrorCode::conflict && find(connection, lower)) {
            return fail(ErrorCode::conflict, "An account with this login exists.");
        }
        return ran.error();
    }
    return connection.last_insert_id();
}

/// Reads one row.
Result<AccountSecret> AccountStore::find(db::Connection& connection, std::string_view login) const {
    return db::read_row<AccountSecret>(connection, select_accounts, "WHERE login_name = ?", {lower_login(login)},
                                       read_account, no_account);
}

/// Reads one row.
Result<AccountSecret> AccountStore::find(db::Connection& connection, s64 id) const {
    return db::read_row<AccountSecret>(connection, select_accounts, "WHERE id = ?", {id}, read_account, no_account);
}

/// Leaves the hashes out.
Result<std::vector<Account>> AccountStore::list(db::Connection& connection) const {
    auto rows = db::read_rows<AccountSecret>(connection, select_accounts, "ORDER BY login_name", {}, read_account);
    if (!rows) {
        return rows.error();
    }
    std::vector<Account> out;
    for (AccountSecret& row : rows.value()) {
        out.push_back(std::move(row.account));
    }
    return out;
}

/// A person who changes a password often thinks that a different person knows it, so all sessions end.
Result<void> AccountStore::set_password(db::Connection& connection, s64 id, const PasswordHash& password) const {
    return change_and_sign_out(connection, "UPDATE server_account SET password_hash = ? WHERE id = ?",
                               {password.text(), id}, id);
}

/// Changes the mark.
Result<void> AccountStore::set_enabled(db::Connection& connection, s64 id, bool enabled) const {
    return change_and_sign_out(connection, "UPDATE server_account SET disabled = ? WHERE id = ?",
                               {s64{enabled ? 0 : 1}, id}, id);
}

/// Removes the old role and adds the new one.
Result<void> AccountStore::set_role(db::Connection& connection, s64 id, s64 channel, std::string_view role) const {
    if (channel < 0) {
        return fail(ErrorCode::invalid_argument, "The channel is not correct.");
    }
    auto transaction = db::Transaction::begin(connection);
    if (!transaction) {
        return transaction.error();
    }
    if (const auto known = find(connection, id); !known) {
        return known.error();
    }
    if (const auto removed = connection.run(
            "DELETE FROM server_account_role WHERE account_id = ? AND service_name = ? AND channel_id = ?",
            {id, service_, channel});
        !removed) {
        return removed.error();
    }
    if (!role.empty()) {
        const auto added = connection.run(
            "INSERT INTO server_account_role (account_id, service_name, channel_id, role_name) VALUES (?, ?, ?, ?)",
            {id, service_, channel, std::string(role)});
        if (!added) {
            return added.error();
        }
    }
    return transaction.value().commit();
}

/// Reads the rows of this service.
Result<std::vector<ChannelRole>> AccountStore::roles(db::Connection& connection, s64 id) const {
    return db::read_rows<ChannelRole>(connection, "SELECT channel_id, role_name FROM server_account_role ",
                                      "WHERE account_id = ? AND service_name = ? ORDER BY channel_id", {id, service_},
                                      read_role);
}

/// Keeps the name.
SessionStore::SessionStore(std::string service) : service_(service), accounts_(std::move(service)) {}

/// The update has the old hash in its condition. Thus a session never starts with a password that was just changed.
Result<std::string> SessionStore::open(db::Connection& connection, const AccountSecret& account) const {
    auto random = random_hex(32);
    if (!random) {
        return random;
    }
    std::string session = std::string(prefix) + random.value();
    const s64 now = detail::now_ms();
    auto transaction = db::Transaction::begin(connection);
    if (!transaction) {
        return transaction.error();
    }
    if (auto used = db::run_one(
            connection,
            "UPDATE server_account SET last_sign_in_ms = ? WHERE id = ? AND password_hash = ? AND disabled = 0",
            {now, account.account.id, account.password.text()}, no_account);
        !used) {
        return used.error();
    }
    if (auto old = connection.run("DELETE FROM server_session WHERE last_used_ms < ?", {now - idle_ms}); !old) {
        return old.error();
    }
    if (auto added = connection.run("INSERT INTO server_session (account_id, service_name, session_hash, created_ms, "
                                    "last_used_ms) VALUES (?, ?, ?, ?, ?)",
                                    {account.account.id, service_, token_hash(session), now, now});
        !added) {
        return added.error();
    }
    if (auto done = transaction.value().commit(); !done) {
        return done.error();
    }
    return session;
}

/// Reads the session with its account, and then the roles.
Result<Caller> SessionStore::find(db::Connection& connection, std::string_view session) const {
    const s64 now = detail::now_ms();
    auto found = db::read_row<SessionRow>(
        connection,
        "SELECT s.id, s.last_used_ms, a.id, a.display_name FROM server_session s JOIN server_account a ON a.id = "
        "s.account_id ",
        "WHERE s.session_hash = ? AND s.service_name = ? AND s.last_used_ms >= ? AND a.disabled = 0",
        {token_hash(session), service_, now - idle_ms}, read_session, no_session);
    if (!found) {
        return found.error();
    }
    SessionRow& row = found.value();
    auto roles = accounts_.roles(connection, row.account);
    if (!roles) {
        return roles.error();
    }
    Caller caller{row.account, std::move(row.name), {}, 0, CallerKind::account, std::move(roles.value())};
    if (const auto all = std::ranges::find(caller.channels, all_channels, &ChannelRole::channel);
        all != caller.channels.end()) {
        caller.role = std::move(all->role);
        caller.channels.erase(all);
    }
    if (now - row.last_used_ms > detail::last_use_step_ms) {
        // A failure does not stop the request. The next request tries again.
        (void)connection.run("UPDATE server_session SET last_used_ms = ? WHERE id = ?", {now, row.id});
    }
    return caller;
}

/// Removes the row.
Result<void> SessionStore::close(db::Connection& connection, std::string_view session) const {
    const auto ran = connection.run("DELETE FROM server_session WHERE session_hash = ? AND service_name = ?",
                                    {token_hash(session), service_});
    if (!ran) {
        return ran.error();
    }
    return {};
}

}  // namespace dc::server
