// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The sign-in of people with a name and a password.

#include <deckcast/base/result.hpp>
#include <deckcast/server/accounts.hpp>
#include <deckcast/server/router.hpp>
#include <deckcast/server/sign_in.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace dc::server {

/// Limits the tries of a password. After 5 wrong tries, each new try must wait: 1 s, 2 s, 4 s and so on, up to 5
/// minutes. A caller that must wait gets its answer at once, so it uses no worker.
class TryLimit {
public:
    using Clock = std::chrono::steady_clock;

    /// Counts a try before its test, so that many tries at the same time do not go around the limit. Gives the time to
    /// wait, or no value when the try can start.
    [[nodiscard]] std::optional<std::chrono::seconds> begin(const std::string& who, Clock::time_point now);

    /// Forgets the tries after a correct password.
    void succeeded(const std::string& who);

private:
    /// The tries of one caller.
    struct Tries {
        int count{0};
        Clock::time_point next;  ///< The earliest time of the next try.
        Clock::time_point last;  ///< The last try, to forget old entries.
    };

    static constexpr int free_tries = 5;
    static constexpr usize most_callers = 10000;

    /// Makes room for a new caller.
    void forget_old(Clock::time_point now);

    std::mutex mutex_;
    std::map<std::string, Tries> tries_;
};

/// The end of a try to sign in.
enum class SignInResult {
    accepted,  ///< The password is correct.
    refused,   ///< The login or the password is wrong, or the account is off.
    limited,   ///< The caller must wait.
};

/// One line of the sign-in log.
struct SignInEvent {
    std::string login;                           ///< The login that the caller typed. It can be a wrong text.
    std::string address;                         ///< The IP address of the caller.
    SignInResult result{SignInResult::refused};  ///< The end.
};

/// Signs people in. The routes give a session, and sign_in() finds its person in each later request.
class PasswordSignIn final : public SignInMethod {
public:
    /// Writes a line of the sign-in log. It runs on a worker thread.
    using Log = std::function<void(const SignInEvent&)>;

    /// Takes the name of the service and the source of the connections.
    PasswordSignIn(const std::string& service, UseConnection use, Log log = {});

    /// Reads "Authorization: Bearer session_...". It leaves other tokens to the next method.
    [[nodiscard]] Result<std::optional<Caller>> sign_in(const HttpRequest& request) override;

    /// Adds the routes:
    ///   POST   /api/v1/session            {"login", "password"} gives {"session", "name"}
    ///   GET    /api/v1/session            gives the name and the roles of the caller
    ///   DELETE /api/v1/session            signs out
    ///   POST   /api/v1/session/password   {"password", "new_password"} changes the password
    /// This object must live longer than the router.
    void add_routes(Router& router);

private:
    /// Tests a password with the limits. Gives the account, or the reply for the caller.
    [[nodiscard]] std::variant<AccountSecret, HttpReply> test_password(
        const std::string& login, const std::string& address, std::string_view password,
        const std::function<Result<AccountSecret>(db::Connection&)>& find);

    /// Starts a session.
    [[nodiscard]] HttpReply open_session(const HttpRequest& request);

    /// Changes the password of the caller.
    [[nodiscard]] HttpReply change_password(const Caller& caller, const HttpRequest& request);

    /// Ends the session of a request.
    [[nodiscard]] HttpReply close_session(const HttpRequest& request);

    /// Writes a line of the log.
    void write_log(const std::string& login, const std::string& address, SignInResult result) const;

    AccountStore accounts_;
    SessionStore sessions_;
    UseConnection use_;
    Log log_;
    TryLimit limit_;
    std::atomic<int> tests_{0};  ///< The password tests that run now.
};

}  // namespace dc::server
