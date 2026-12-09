// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The schema migrations of the module "assets", one list for each back end. Internal to dc_assets.

#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>

#include <span>

namespace dc::assets::detail {

/// Gives the migration steps of the schema of a back end.
[[nodiscard]] std::span<const db::Migration> schema_of(db::Backend backend) noexcept;

}  // namespace dc::assets::detail
