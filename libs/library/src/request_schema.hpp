// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The schema migrations of the module "song_requests". Internal to dc_library.

#include <deckcast/db/migrate.hpp>

#include <span>

namespace dc::library::detail {

/// Gives the migration steps of the song requests for a back end.
[[nodiscard]] std::span<const db::Migration> request_schema_of(db::Backend backend);

}  // namespace dc::library::detail
