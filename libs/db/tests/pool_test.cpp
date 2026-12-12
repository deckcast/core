// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/pool.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "db_test_util.hpp"

using dc::s64;

namespace {

using dc::ErrorCode;
using dc::db::ConnectionPool;
using dc::db::test::TempDatabase;
using namespace std::chrono_literals;

/// Checks that the pool opens connections up to the maximum, and that a full pool times out.
TEST(Pool, Limits) {
    const TempDatabase file("pool_limits");
    auto pool = ConnectionPool::create(file.config(), 2);
    ASSERT_TRUE(pool.ok()) << pool.error().message;
    auto& p = *pool.value();
    EXPECT_EQ(p.open_connections(), 1u);
    {
        auto a = p.acquire();
        auto b = p.acquire();
        ASSERT_TRUE(a.ok() && b.ok());
        EXPECT_EQ(p.open_connections(), 2u);
        const auto c = p.acquire(20ms);
        ASSERT_FALSE(c.ok());
        EXPECT_EQ(c.error().code, ErrorCode::conflict);
    }
    auto again = p.acquire(0ms);
    EXPECT_TRUE(again.ok());
    EXPECT_EQ(p.open_connections(), 2u);
}

/// Checks that a database in memory has a maximum of 1, and that a bad configuration fails at create().
TEST(Pool, MemoryAndErrors) {
    auto memory = ConnectionPool::create(dc::db::Config{}, 8);
    ASSERT_TRUE(memory.ok());
    EXPECT_EQ(memory.value()->max_connections(), 1u);
    EXPECT_FALSE(ConnectionPool::create(dc::db::Config{}, 0).ok());

    const TempDatabase missing("pool_missing");
    auto config = missing.config();
    config.create = false;
    EXPECT_FALSE(ConnectionPool::create(config, 2).ok());
}

/// Checks that a lease rolls back a transaction that is still open when it gives the connection back.
TEST(Pool, LeaseRollsBack) {
    auto pool = ConnectionPool::create(dc::db::Config{}, 1);
    ASSERT_TRUE(pool.ok());
    {
        auto lease = pool.value()->acquire();
        ASSERT_TRUE(lease.ok());
        ASSERT_TRUE(lease.value()->execute("CREATE TABLE t (a INTEGER)").ok());
        ASSERT_TRUE(lease.value()->begin().ok());
        ASSERT_TRUE(lease.value()->run("INSERT INTO t VALUES (1)").ok());
    }
    auto lease = pool.value()->acquire();
    ASSERT_TRUE(lease.ok());
    EXPECT_FALSE(lease.value()->in_transaction());
    EXPECT_EQ(std::get<s64>(lease.value()->query("SELECT COUNT(*) FROM t").value().rows[0][0]), 0);
}

/// Checks that threads can write to one file through the pool. Each insert is a transaction, so
/// writers wait for the lock with the busy timeout.
TEST(Pool, ThreadsWrite) {
    const TempDatabase file("pool_threads");
    auto pool = ConnectionPool::create(file.config(), 4);
    ASSERT_TRUE(pool.ok());
    {
        auto lease = pool.value()->acquire();
        ASSERT_TRUE(lease.ok());
        ASSERT_TRUE(lease.value()->execute("CREATE TABLE t (thread INTEGER, n INTEGER)").ok());
    }
    constexpr int threads = 4;
    constexpr int inserts = 50;
    std::atomic<int> failures{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < threads; ++t) {
        workers.emplace_back([&, t] {
            for (int n = 0; n < inserts; ++n) {
                auto lease = pool.value()->acquire();
                if (!lease || !lease.value()->run("INSERT INTO t VALUES (?, ?)", {s64{t}, s64{n}})) {
                    ++failures;
                }
            }
        });
    }
    for (auto& w : workers) {
        w.join();
    }
    EXPECT_EQ(failures.load(), 0);
    auto lease = pool.value()->acquire();
    ASSERT_TRUE(lease.ok());
    EXPECT_EQ(std::get<s64>(lease.value()->query("SELECT COUNT(*) FROM t").value().rows[0][0]), threads * inserts);
}

}  // namespace
