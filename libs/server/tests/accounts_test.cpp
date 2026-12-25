// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/accounts.hpp>
#include <deckcast/server/tokens.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "server_env.hpp"

namespace dc::server {
namespace {

using Roles = std::vector<ChannelRole>;

/// Makes the hash of a password one time, because it is slow.
const PasswordHash& hash() {
    static const PasswordHash made = PasswordHash::make("correct horse").value();
    return made;
}

/// Runs each test on each database that is available.
class Accounts : public db::test::BackendTest {
protected:
    /// Names the tables, the tables with foreign keys first.
    Accounts()
        : BackendTest(
              {"server_session", "server_account_role", "server_account", "server_token", "dc_module_version"}) {}

    /// Opens the database and adds an account.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto opened = db::Connection::open(config_);
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        db_ = std::move(opened).value();
        const auto installed = install_server_schema(*db_);
        ASSERT_TRUE(installed.ok()) << installed.error().message;
        const auto made = accounts_.create(*db_, "Anna", "Anna B", hash());
        ASSERT_TRUE(made.ok()) << made.error().message;
        anna_ = made.value();
    }

    /// Signs the account in.
    std::string sign_in() {
        const auto opened = sessions_.open(*db_, accounts_.find(*db_, anna_).value());
        EXPECT_TRUE(opened.ok()) << opened.error().message;
        return opened.value_or("");
    }

    std::unique_ptr<db::Connection> db_;  ///< The database.
    AccountStore accounts_{"backline"};   ///< The accounts.
    SessionStore sessions_{"backline"};   ///< The sessions of the same service.
    s64 anna_{0};                         ///< The account.
};

/// A login is there one time, with no difference between upper case and lower case.
TEST_P(Accounts, CreateAndFind) {
    EXPECT_EQ(accounts_.create(*db_, "ANNA", "Other", hash()).error().code, ErrorCode::conflict);
    for (const char* wrong : {"", " a", "a ", "a\nb"}) {
        EXPECT_EQ(accounts_.create(*db_, wrong, "x", hash()).error().code, ErrorCode::invalid_argument);
    }
    ASSERT_TRUE(accounts_.create(*db_, "aaron", "Aaron", hash()).ok());
    const auto found = accounts_.find(*db_, "aNNa");
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value().account.id, anna_);
    EXPECT_EQ(found.value().account.name, "Anna B");
    EXPECT_TRUE(found.value().account.enabled);
    EXPECT_EQ(found.value().password.text(), hash().text());
    EXPECT_EQ(accounts_.find(*db_, "nobody").error().code, ErrorCode::not_found);
    const auto list = accounts_.list(*db_).value();
    ASSERT_EQ(list.size(), 2U);
    EXPECT_EQ(list[0].login, "aaron");
}

/// Each service has its own roles. A new role replaces the old one on the same channel.
TEST_P(Accounts, ChannelRoles) {
    const AccountStore keep("keep");
    ASSERT_TRUE(accounts_.set_role(*db_, anna_, 3, "reader").ok());
    ASSERT_TRUE(accounts_.set_role(*db_, anna_, 3, "presenter").ok());
    ASSERT_TRUE(accounts_.set_role(*db_, anna_, all_channels, "reader").ok());
    ASSERT_TRUE(keep.set_role(*db_, anna_, all_channels, "admin").ok());
    EXPECT_EQ(accounts_.roles(*db_, anna_).value(), (Roles{{0, "reader"}, {3, "presenter"}}));
    const Caller caller = sessions_.find(*db_, sign_in()).value();
    EXPECT_EQ(caller.id, anna_);
    EXPECT_EQ(caller.kind, CallerKind::account);
    EXPECT_EQ(caller.role, "reader");
    EXPECT_EQ(caller.channels, (Roles{{3, "presenter"}}));

    ASSERT_TRUE(accounts_.set_role(*db_, anna_, all_channels, "").ok());
    EXPECT_EQ(accounts_.roles(*db_, anna_).value(), (Roles{{3, "presenter"}}));
    EXPECT_EQ(accounts_.set_role(*db_, anna_ + 100, 3, "x").error().code, ErrorCode::not_found);
    EXPECT_EQ(accounts_.set_role(*db_, anna_, -1, "x").error().code, ErrorCode::invalid_argument);
}

/// A session works for its service until the sign-out, and the database has only its hash.
TEST_P(Accounts, Sessions) {
    const std::string first = sign_in();
    const std::string second = sign_in();
    EXPECT_TRUE(first.starts_with("session_"));
    EXPECT_GT(accounts_.find(*db_, anna_).value().account.last_sign_in_ms, 0);
    EXPECT_EQ(SessionStore("keep").find(*db_, first).error().code, ErrorCode::not_found);
    ASSERT_TRUE(sessions_.close(*db_, first).ok());
    EXPECT_TRUE(sessions_.close(*db_, first).ok());
    EXPECT_EQ(sessions_.find(*db_, first).error().code, ErrorCode::not_found);
    EXPECT_TRUE(sessions_.find(*db_, second).ok());
    const auto kept = db_->query("SELECT session_hash FROM server_session").value();
    ASSERT_EQ(kept.rows.size(), 1U);
    EXPECT_EQ(std::get<std::string>(kept.rows[0][0]), token_hash(second));
}

/// A session with no use for a long time ends, and the next sign-in removes its row.
TEST_P(Accounts, OldSession) {
    const std::string old = sign_in();
    const s64 step = SessionStore::idle_ms + 1000;
    ASSERT_TRUE(db_->run("UPDATE server_session SET last_used_ms = last_used_ms - ?", {step}).ok());
    EXPECT_EQ(sessions_.find(*db_, old).error().code, ErrorCode::not_found);
    (void)sign_in();
    EXPECT_EQ(db_->query("SELECT id FROM server_session").value().rows.size(), 1U);
}

/// A new password, and an account that is off, end the sessions. An old test of the password starts no session.
TEST_P(Accounts, ChangesEndTheSessions) {
    const AccountSecret tested = accounts_.find(*db_, anna_).value();
    std::string session = sign_in();
    ASSERT_TRUE(accounts_.set_password(*db_, anna_, PasswordHash::make("a new password").value()).ok());
    EXPECT_FALSE(sessions_.find(*db_, session).ok());
    EXPECT_EQ(sessions_.open(*db_, tested).error().code, ErrorCode::not_found);

    session = sign_in();
    ASSERT_TRUE(accounts_.set_enabled(*db_, anna_, false).ok());
    EXPECT_FALSE(sessions_.find(*db_, session).ok());
    EXPECT_FALSE(sessions_.open(*db_, accounts_.find(*db_, anna_).value()).ok());
    ASSERT_TRUE(accounts_.set_enabled(*db_, anna_, true).ok());
    EXPECT_TRUE(sessions_.find(*db_, sign_in()).ok());
}

INSTANTIATE_TEST_SUITE_P(Backends, Accounts, db::test::all_backends(), db::test::backend_name);

/// Two hashes of one password are different, and a damaged hash accepts nothing.
TEST(Password, Hash) {
    EXPECT_TRUE(hash().accepts("correct horse"));
    EXPECT_FALSE(hash().accepts("correct horsE"));
    EXPECT_FALSE(hash().accepts(""));
    EXPECT_NE(PasswordHash::make("correct horse").value().text(), hash().text());
    EXPECT_FALSE(PasswordHash::make("short").ok());
    EXPECT_FALSE(PasswordHash::make(std::string(1001, 'x')).ok());
    const std::string text = hash().text();
    for (const std::string& damaged : {std::string(), std::string("$$$$$"), text.substr(0, text.size() - 1), "x" + text,
                                       std::string("scrypt$99$8$1$aa$bb"), std::string("scrypt$15$8$1$$")}) {
        EXPECT_FALSE(PasswordHash::from_text(damaged).accepts("correct horse")) << damaged;
    }
}

}  // namespace
}  // namespace dc::server
