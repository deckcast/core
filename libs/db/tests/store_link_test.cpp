// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/store_link.hpp>

#include "db_test_util.hpp"

#include <gtest/gtest.h>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::Result;
using dc::s64;
using dc::db::Change;
using dc::db::ChangeLog;
using dc::db::ChangeType;
using dc::db::Connection;

/// The smallest link: the view is the key of the selection. The link reads again after a change of the entity "lamp".
class LampLink final : public dc::db::StoreLink<Connection, s64, s64> {
public:
    /// Keeps the connection.
    LampLink(std::unique_ptr<Connection> connection, Post post, std::function<s64()> now)
        : StoreLink(std::move(connection), std::move(post), std::move(now), 60'000) {}
    /// Stops the worker thread before the virtual functions go.
    ~LampLink() { stop_worker(); }

protected:
    /// Gives the store, which is the connection.
    Connection& connection_of(Connection& store) override { return store; }
    /// Gives true for a lamp.
    [[nodiscard]] bool concerns(const Change& change) const override { return change.entity == "lamp"; }
    /// Moves the selection from 0 to 1, as a link does for a row that does not exist.
    Result<s64> read(Connection& /*store*/, s64& selection, s64 /*now_ms*/) override {
        selection = selection == 0 ? 1 : selection;
        return selection;
    }
};

/// A function that the link posts.
using Task = std::function<void()>;

/// A link and a second connection on the same database. The posted functions run in settle().
class StoreLinkTest : public testing::Test {
protected:
    /// Opens the database two times.
    StoreLinkTest() : other(std::move(dc::db::Connection::open(file_.config())).value()) {
        log = std::make_unique<ChangeLog>(std::move(ChangeLog::open(*other, "other")).value());
        link = std::make_unique<LampLink>(
            std::move(dc::db::Connection::open(file_.config())).value(),
            [this](Task task) { add_task(std::move(task)); }, [this] { return now; });
        link->on_view([this](const s64& view) { views.push_back(view); });
        link->on_error([this](const dc::Error& e) { errors.push_back(e.message); });
        link->on_connection([this](const std::string& text) { connection.push_back(!text.empty()); });
    }

    /// Waits for the link and runs the posted functions.
    void settle() {
        do {
            link->wait_for_worker();
            // A function can start the worker thread again, and then that thread posts.
            while (const auto task = next_task()) {
                task();
            }
        } while (link->busy());
    }

    /// Looks for changes and waits for the answer.
    void poll() {
        link->poll();
        settle();
    }

private:
    /// Runs on the worker thread.
    void add_task(Task task) {
        const std::lock_guard lock(mutex_);
        tasks_.push_back(std::move(task));
    }

    /// Takes the first posted function, or gives an empty function.
    Task next_task() {
        const std::lock_guard lock(mutex_);
        if (tasks_.empty()) {
            return {};
        }
        auto task = std::move(tasks_.front());
        tasks_.pop_front();
        return task;
    }

    dc::db::test::TempDatabase file_{"store_link"};
    std::mutex mutex_;
    std::deque<Task> tasks_;

protected:
    s64 now{0};
    std::unique_ptr<Connection> other;
    std::unique_ptr<ChangeLog> log;
    std::vector<s64> views;
    std::vector<std::string> errors;
    std::vector<bool> connection;
    std::unique_ptr<LampLink> link;
};

/// Checks that the view is read again only for a change that concerns it, or after the refresh time.
TEST_F(StoreLinkTest, ReadsAgainOnlyAfterAChange) {
    poll();
    poll();
    EXPECT_EQ(views.size(), 1U);
    ASSERT_TRUE(log->record("m", "chair", 5, ChangeType::update).ok());
    poll();
    EXPECT_EQ(views.size(), 1U);
    ASSERT_TRUE(log->record("m", "lamp", 5, ChangeType::update).ok());
    poll();
    EXPECT_EQ(views.size(), 2U);
    now = 60'000;
    poll();
    EXPECT_EQ(views.size(), 3U);
}

/// Checks the order of the edits, and that a failed edit does not change the selection.
TEST_F(StoreLinkTest, DoesTheEditsInOrder) {
    std::string own_error;
    link->edit([](Connection&, s64& selection) -> Result<void> {
        selection = 7;
        return {};
    });
    const auto fail = [](Connection&, s64& selection) -> Result<void> {
        selection = 9;
        return dc::fail(ErrorCode::conflict, "No.");
    };
    link->edit(fail);
    link->edit(fail, [&own_error](const dc::Error& e) { own_error = e.message; });
    settle();
    EXPECT_EQ(views, (std::vector<s64>{7, 7, 7}));
    EXPECT_EQ(errors, (std::vector<std::string>{"No."}));
    EXPECT_EQ(own_error, "No.");
}

/// Checks that a lost database shows one time, and that the link finds it again.
TEST_F(StoreLinkTest, TellsALostConnection) {
    poll();
    ASSERT_TRUE(other->execute("ALTER TABLE dc_change RENAME TO dc_away").ok());
    poll();
    poll();
    EXPECT_EQ(connection, (std::vector<bool>{true}));
    ASSERT_TRUE(other->execute("ALTER TABLE dc_away RENAME TO dc_change").ok());
    poll();
    EXPECT_EQ(connection, (std::vector<bool>{true, false}));
}

/// Checks that a posted answer does nothing after the link is destroyed.
TEST_F(StoreLinkTest, CanStopWithWork) {
    link->poll();
    link->wait_for_worker();
    auto keep = std::move(link);
    keep.reset();
    EXPECT_TRUE(views.empty());
}

}  // namespace
