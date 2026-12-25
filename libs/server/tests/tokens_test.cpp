// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/tokens.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>

#include "server_env.hpp"

namespace dc::server {
namespace {

/// Runs each test on each database that is available.
class Tokens : public db::test::BackendTest {
protected:
    /// Names the tables.
    Tokens()
        : BackendTest(
              {"server_session", "server_account_role", "server_account", "server_token", "dc_module_version"}) {}

    /// Opens the database and makes the tables.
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
    }

    std::unique_ptr<db::Connection> db_;  ///< The database.
    TokenStore keep_{"keep"};             ///< The tokens of one service.
};

/// A second program can install the same tables.
TEST_P(Tokens, InstallTwice) {
    EXPECT_TRUE(install_server_schema(*db_).ok());
}

/// A token works, and the database has only its hash.
TEST_P(Tokens, CreateAndFind) {
    const auto token = keep_.create(*db_, "Studio 1", "editor", 7);
    ASSERT_TRUE(token.ok()) << token.error().message;
    EXPECT_TRUE(token.value().starts_with("keep_"));
    EXPECT_EQ(token.value().size(), 5U + 64U);

    const auto found = keep_.find(*db_, token.value());
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value().name, "Studio 1");
    EXPECT_EQ(found.value().role, "editor");
    EXPECT_EQ(found.value().subject, 7);
    EXPECT_GT(found.value().last_used_ms, 0);
    EXPECT_FALSE(found.value().revoked);

    const auto kept = db_->query("SELECT token_hash FROM server_token");
    ASSERT_TRUE(kept.ok());
    EXPECT_EQ(std::get<std::string>(kept.value().rows.front().front()), token_hash(token.value()));
}

/// An unknown token, a token of a different service and a revoked token do not work.
TEST_P(Tokens, Refused) {
    const TokenStore backline("backline");
    const auto token = keep_.create(*db_, "Old", "reader").value();
    const std::string other = backline.create(*db_, "Other", "reader").value();
    EXPECT_EQ(keep_.find(*db_, "").error().code, ErrorCode::not_found);
    EXPECT_EQ(keep_.find(*db_, "keep_00").error().code, ErrorCode::not_found);
    EXPECT_EQ(keep_.find(*db_, other).error().code, ErrorCode::not_found);

    const s64 id = keep_.find(*db_, token).value().id;
    EXPECT_EQ(backline.revoke(*db_, id).error().code, ErrorCode::not_found);
    ASSERT_TRUE(keep_.revoke(*db_, id).ok());
    EXPECT_EQ(keep_.find(*db_, token).error().message, "The token was revoked.");
    const auto list = keep_.list(*db_);
    ASSERT_EQ(list.value().size(), 1U);
    EXPECT_TRUE(list.value().front().revoked);
}

INSTANTIATE_TEST_SUITE_P(Backends, Tokens, db::test::all_backends(), db::test::backend_name);

}  // namespace
}  // namespace dc::server
