// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The day log of a channel in a database: the rundown that is planned, and the as-run log of what played. A playout
/// program keeps its own copy, so that it stays on air when the server or the network fails.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/as_run.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// The rundowns and the as-run logs of the channels in one database. For one thread at a time, and not for the audio
/// thread.
///
/// A change of a rundown records the entity "rundown", and new entries of the log record the entity "as_run", each with
/// the key of the channel.
class DayLog final : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<DayLog>> open(const db::Config& config, std::string_view origin = {});

    /// Uses a connection that is already open.
    [[nodiscard]] static Result<std::unique_ptr<DayLog>> open(std::unique_ptr<db::Connection> connection,
                                                              std::string_view origin = {});

    /// Replaces the items that start in the time of a rundown, in one transaction. The items get new keys. The problems
    /// are not saved.
    [[nodiscard]] Result<void> save(ChannelId channel, const Rundown& rundown);

    /// Gives the items of a channel that start in [from_ms, to_ms), in the order of the rundown.
    [[nodiscard]] Result<std::vector<RundownItem>> rundown(ChannelId channel, s64 from_ms, s64 to_ms);

    /// Adds entries to the as-run log, in one transaction. The log stays when a person removes the channel, because a
    /// station must keep its records.
    [[nodiscard]] Result<void> append(ChannelId channel, std::span<const AsRunEntry> entries);

    /// Gives the entries of a channel that start in [from_ms, to_ms), in the order of their start.
    [[nodiscard]] Result<std::vector<AsRunEntry>> as_run(ChannelId channel, s64 from_ms, s64 to_ms);

private:
    /// Takes the open connection and its change log. Use open().
    explicit DayLog(Opened opened);
};

}  // namespace dc::broadcast
