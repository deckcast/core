// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The schema migrations of the module "broadcast". Internal to dc_broadcast.

#include <deckcast/db/migrate.hpp>

#include <span>

namespace dc::broadcast::detail {

/// Gives the migration steps of the schema of a back end.
[[nodiscard]] std::span<const db::Migration> schema_of(db::Backend backend);

}  // namespace dc::broadcast::detail
