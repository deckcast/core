// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A test helper that counts heap allocations on the current thread.
/// Use it to prove that real-time code does not allocate.
/// Link deckcast::testing only into test executables: it replaces the global operator new.

#include <cstddef>

namespace dc::testing {

/// Counts the heap allocations that the current thread makes while the guard exists.
class AllocGuard {
public:
    /// Starts to count allocations on this thread.
    AllocGuard() noexcept;

    /// Stops the count.
    ~AllocGuard();

    AllocGuard(const AllocGuard&) = delete;
    AllocGuard& operator=(const AllocGuard&) = delete;

    /// Gives the number of allocations since the guard started.
    [[nodiscard]] std::size_t count() const noexcept;

private:
    std::size_t start_;
    bool previous_;
};

}  // namespace dc::testing
