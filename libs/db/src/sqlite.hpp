// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The SQLite back end. Internal to dc_db.

#include <deckcast/db/connection.hpp>

#include <memory>

namespace dc::db::detail {

/// Opens a SQLite connection with the settings.
[[nodiscard]] Result<std::unique_ptr<Connection>> open_sqlite(const Config& config);

}  // namespace dc::db::detail
