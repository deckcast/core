// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The cancel flag of long tasks. A task gets a pointer to an atomic flag, which can be null, and
/// stops when another thread sets the flag.

#include <atomic>

namespace dc {

/// Tells if a cancel flag is set. A null flag is never set.
[[nodiscard]] inline bool is_cancelled(const std::atomic<bool>* cancel) noexcept {
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

}  // namespace dc
