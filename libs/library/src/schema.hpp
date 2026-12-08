// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The schema migrations of the library, one list for each back end. Internal to dc_library.

#include <deckcast/db/migrate.hpp>

#include <span>

namespace dc::library::detail {

/// Gives the migration steps of the SQLite schema.
[[nodiscard]] std::span<const db::Migration> sqlite_schema() noexcept;

/// Gives the migration steps of the schema of a back end.
[[nodiscard]] std::span<const db::Migration> schema_of(db::Backend backend) noexcept;

}  // namespace dc::library::detail
