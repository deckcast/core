// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Gets the AccurateRip database file of a disc.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/net/http.hpp>

#include <vector>

namespace dc::disc_jobs {

/// The AccurateRip data of a disc.
struct AccurateRipData {
    bool found{false};                          ///< True when the database has the disc.
    std::vector<cd::AccurateRipEntry> entries;  ///< The entries of the database file (one for each pressing).
};

/// Downloads and reads the database file of a disc. A disc that the database does not have
/// (HTTP 404) gives found == false and is not a failure. It fails with io when the server does not
/// answer or gives another error status, and with parse for a file that is not a database file.
[[nodiscard]] Result<AccurateRipData> fetch_accuraterip(net::HttpClient& http, const cd::AccurateRipId& id);

}  // namespace dc::disc_jobs
