// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/password_sign_in.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <utility>
#include <variant>

#include "secrets.hpp"

namespace dc::server {

namespace {

using nlohmann::json;

/// The password tests that can run at the same time. Each uses 32 MiB and a processor, so a flood of wrong passwords
/// must not take all the workers.
constexpr int most_tests = 4;

/// The largest body of the routes.
constexpr u64 max_body = 8192;

/// Gives the reply for a caller that must wait.
HttpReply wait_reply(int status, const char* code, const char* message, std::chrono::seconds time) {
    HttpReply reply = HttpReply::error(status, code, message);
    reply.headers.emplace_back("Retry-After", std::to_string(time.count()));
    return reply;
}

/// Reads a text of a JSON object, or gives no value.
std::optional<std::string> text_of(const json& object, const char* name) {
    const auto found = object.is_object() ? object.find(name) : object.end();
    return found != object.end() && found->is_string() ? std::optional(found->get<std::string>()) : std::nullopt;
}

/// Tests a password against a fixed hash. An unknown login then takes the same time as a known one.
void test_nothing(std::string_view password) {
    static const PasswordHash nobody = PasswordHash::make("no person has this password").value();
    (void)nobody.accepts(password);
}

/// Subtracts 1 at the end of a test.
struct TestCount {
    std::atomic<int>& count;  ///< The number of tests.

    /// Ends the test.
    ~TestCount() { --count; }
};

}  // namespace

/// The wait starts at the try, and doubles for each try after the free ones.
std::optional<std::chrono::seconds> TryLimit::begin(const std::string& who, Clock::time_point now) {
    using std::chrono::seconds;
    constexpr seconds longest{300};
    const std::lock_guard lock(mutex_);
    if (tries_.size() >= most_callers && !tries_.contains(who)) {
        forget_old(now);
    }
    Tries& tries = tries_[who];
    if (tries.count > 0 && now < tries.next) {
        return std::chrono::ceil<seconds>(tries.next - now);
    }
    ++tries.count;
    tries.last = now;
    const int extra = tries.count - free_tries;
    tries.next = extra < 0 ? now : now + (std::min)(longest, seconds(1) * (1 << (std::min)(extra, 10)));
    return std::nullopt;
}

/// Removes the entry.
void TryLimit::succeeded(const std::string& who) {
    const std::lock_guard lock(mutex_);
    tries_.erase(who);
}

/// Removes the entries of the last hour's start, or the oldest one when all are new.
void TryLimit::forget_old(Clock::time_point now) {
    std::erase_if(tries_, [now](const auto& entry) { return now - entry.second.last > std::chrono::hours(1); });
    if (tries_.size() >= most_callers) {
        tries_.erase(std::ranges::min_element(tries_, {}, [](const auto& entry) { return entry.second.last; }));
    }
}

/// Makes both stores for the service.
PasswordSignIn::PasswordSignIn(const std::string& service, UseConnection use, Log log)
    : accounts_(service), sessions_(service), use_(std::move(use)), log_(std::move(log)) {}

/// Looks only at the texts that start as a session.
Result<std::optional<Caller>> PasswordSignIn::sign_in(const HttpRequest& request) {
    const std::string_view text = detail::bearer(request.header("authorization"));
    if (!text.starts_with(SessionStore::prefix)) {
        return std::optional<Caller>();
    }
    std::optional<Caller> caller;
    const auto used = use_([&](db::Connection& connection) -> Result<void> {
        auto found = sessions_.find(connection, text);
        if (!found) {
            return found.error();
        }
        caller = std::move(found).value();
        return {};
    });
    if (!used) {
        return used.error();
    }
    return caller;
}

/// The routes with a sign-in are for each person, also for one with no role yet.
void PasswordSignIn::add_routes(Router& router) {
    router
        .add({"POST", "/api/v1/session", "", [this](const Caller&, const HttpRequest& r) { return open_session(r); },
              Access::open, max_body})
        .add({"GET", "/api/v1/session", "",
              [](const Caller& caller, const HttpRequest&) {
                  json channels = json::array();
                  for (const ChannelRole& c : caller.channels) {
                      channels.push_back({{"channel", c.channel}, {"role", c.role}});
                  }
                  return HttpReply::json(
                      json{{"name", caller.name}, {"role", caller.role}, {"channels", channels}}.dump(
                          -1, ' ', false, json::error_handler_t::replace));
              },
              Access::any_role})
        .add({"DELETE", "/api/v1/session", "", [this](const Caller&, const HttpRequest& r) { return close_session(r); },
              Access::any_role})
        .add({"POST", "/api/v1/session/password", "",
              [this](const Caller& caller, const HttpRequest& r) { return change_password(caller, r); },
              Access::any_role, max_body});
}

/// Lends the connection only for the search, because the test of the password is slow.
std::variant<AccountSecret, HttpReply> PasswordSignIn::test_password(
    const std::string& login, const std::string& address, std::string_view password,
    const std::function<Result<AccountSecret>(db::Connection&)>& find) {
    // The address is a part of the key, so that a stranger cannot lock a person out from a different computer.
    const std::string who = address + " " + login;
    if (const auto wait = limit_.begin(who, TryLimit::Clock::now())) {
        write_log(login, address, SignInResult::limited);
        return wait_reply(429, "too_many_tries", "Too many wrong passwords. Wait before the next try.", *wait);
    }
    ++tests_;
    const TestCount count{tests_};
    if (tests_ > most_tests) {
        return wait_reply(503, "unavailable", "Too many people sign in at this moment.", std::chrono::seconds(1));
    }
    std::optional<AccountSecret> account;
    const auto used = use_([&](db::Connection& connection) -> Result<void> {
        auto found = find(connection);
        if (found) {
            account = std::move(found).value();
        } else if (found.error().code != ErrorCode::not_found) {
            return found.error();
        }
        return {};
    });
    if (!used) {
        return HttpReply::error(500, "internal", "The server cannot check the sign-in.");
    }
    if (!account) {
        test_nothing(password);
    }
    if (!account || !account->password.accepts(password) || !account->account.enabled) {
        write_log(login, address, SignInResult::refused);
        return HttpReply::error(401, "unauthorized", "The login or the password is not correct.");
    }
    limit_.succeeded(who);
    return std::move(*account);
}

/// Reads the login and the password from the body.
HttpReply PasswordSignIn::open_session(const HttpRequest& request) {
    const json body = json::parse(request.body, nullptr, false);
    const auto typed = text_of(body, "login");
    const auto password = text_of(body, "password");
    if (!typed || !password) {
        return HttpReply::error(400, "parse", "The body needs \"login\" and \"password\".");
    }
    // A login is compared with no difference between upper case and lower case, so the limit must do the same.
    std::string login = typed->substr(0, 100);
    std::ranges::transform(login, login.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    auto tested =
        test_password(login, request.address, *password, [&](db::Connection& c) { return accounts_.find(c, *typed); });
    if (auto* refused = std::get_if<HttpReply>(&tested)) {
        return std::move(*refused);
    }
    const auto& account = std::get<AccountSecret>(tested);
    std::string session;
    const auto used = use_([&](db::Connection& connection) -> Result<void> {
        auto opened = sessions_.open(connection, account);
        if (!opened) {
            return opened.error();
        }
        session = std::move(opened).value();
        return {};
    });
    if (!used) {
        return HttpReply::error(500, "internal", "The server cannot start the session.");
    }
    write_log(login, request.address, SignInResult::accepted);
    HttpReply reply = HttpReply::json(
        json{{"session", session}, {"name", account.account.name}}.dump(-1, ' ', false, json::error_handler_t::replace),
        201);
    reply.headers.emplace_back("Cache-Control", "no-store");
    return reply;
}

/// Asks for the old password, so that a person at an open program cannot take the account.
HttpReply PasswordSignIn::change_password(const Caller& caller, const HttpRequest& request) {
    if (caller.kind != CallerKind::account) {
        return HttpReply::error(403, "forbidden", "Only a person has a password.");
    }
    const json body = json::parse(request.body, nullptr, false);
    const auto old_password = text_of(body, "password");
    const auto new_password = text_of(body, "new_password");
    if (!old_password || !new_password) {
        return HttpReply::error(400, "parse", "The body needs \"password\" and \"new_password\".");
    }
    // The space makes a key that no login has.
    auto tested = test_password(" account " + std::to_string(caller.id), request.address, *old_password,
                                [&](db::Connection& c) { return accounts_.find(c, caller.id); });
    if (auto* refused = std::get_if<HttpReply>(&tested)) {
        // The session is correct, so 401 would tell the program to sign in again.
        refused->status = refused->status == 401 ? 403 : refused->status;
        return std::move(*refused);
    }
    const auto hash = PasswordHash::make(*new_password);
    if (!hash) {
        return HttpReply::error(hash.error());
    }
    const auto used =
        use_([&](db::Connection& connection) { return accounts_.set_password(connection, caller.id, hash.value()); });
    return used ? HttpReply::empty() : HttpReply::error(500, "internal", "The server cannot change the password.");
}

/// The sign-in read the same header.
HttpReply PasswordSignIn::close_session(const HttpRequest& request) {
    const auto used = use_([&](db::Connection& connection) {
        return sessions_.close(connection, detail::bearer(request.header("authorization")));
    });
    return used ? HttpReply::empty() : HttpReply::error(500, "internal", "The server cannot end the session.");
}

/// The log is optional.
void PasswordSignIn::write_log(const std::string& login, const std::string& address, SignInResult result) const {
    if (log_) {
        log_({login, address, result});
    }
}

}  // namespace dc::server
