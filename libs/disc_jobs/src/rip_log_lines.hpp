// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The lines that a rip adds to the log of dc_cd. Only the sources of this library use it.

#include <deckcast/disc_jobs/disc.hpp>
#include <deckcast/disc_jobs/rip_session.hpp>

#include <filesystem>
#include <optional>
#include <string>

namespace dc::disc_jobs {

/// Gives the lines after the track list: the gaps, the format, the test reads, HDCD, CTDB, the cover and the failed
/// encodes.
/// @param report    The report of the rip.
/// @param disc      The disc.
/// @param settings  The settings of the rip.
/// @param ctdb      The CTDB lookup answer, or nothing when CTDB was not asked.
/// @param folder    The folder of the log. The file names in the log are relative to it.
[[nodiscard]] std::string rip_log_lines(const RipReport& report, const DiscInfo& disc, const RipSettings& settings,
                                        const std::optional<cd::CtdbData>& ctdb, const std::filesystem::path& folder);

}  // namespace dc::disc_jobs
